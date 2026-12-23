#!/usr/bin/env python3
"""Black-box tests for TCP framing, sessions, persistence and concurrency."""

import argparse
import concurrent.futures
import os
import selectors
import socket
import struct
import subprocess
import tempfile
import time
from pathlib import Path

MAGIC = b"TSK1"
VERSION = 1
REQUEST = 1
RESPONSE = 2
ERROR = 3
HELLO = 0x0001
AUTH = 0x0002
PING = 0x0003
QUIT = 0x0004
CREATE = 0x0101
GET = 0x0102
LIST = 0x0103
START_NEXT = 0x0104
COMPLETE = 0x0105
FAIL = 0x0106
CANCEL = 0x0107
STATS = 0x0108

ERROR_INVALID_FRAME = 1
ERROR_UNSUPPORTED_VERSION = 2
ERROR_UNKNOWN_COMMAND = 3
ERROR_UNAUTHORIZED = 4
ERROR_INVALID_TOKEN = 5
ERROR_NOT_FOUND = 6
ERROR_INVALID_TRANSITION = 7
ERROR_QUEUE_EMPTY = 8
ERROR_MESSAGE_TOO_LARGE = 9
ERROR_INVALID_UTF8 = 10
ERROR_INVALID_ARGUMENTS = 11


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def short_string(value):
    encoded = value.encode("utf-8") if isinstance(value, str) else value
    return struct.pack("!H", len(encoded)) + encoded


def long_string(value):
    encoded = value.encode("utf-8") if isinstance(value, str) else value
    return struct.pack("!I", len(encoded)) + encoded


def make_frame(command, payload=b"", request_id=1, message_type=REQUEST,
               version=VERSION):
    return struct.pack("!4sBBHQI", MAGIC, version, message_type, command,
                       request_id, len(payload)) + payload


def receive_exact(sock, count):
    result = bytearray()
    while len(result) < count:
        chunk = sock.recv(count - len(result))
        if not chunk:
            raise EOFError("peer closed in the middle of a frame")
        result.extend(chunk)
    return bytes(result)


def read_frame(sock):
    header = receive_exact(sock, 20)
    magic, version, message_type, command, request_id, length = struct.unpack(
        "!4sBBHQI", header
    )
    require(magic == MAGIC, "server sent the wrong frame magic")
    payload = receive_exact(sock, length) if length else b""
    return {
        "version": version,
        "type": message_type,
        "command": command,
        "request_id": request_id,
        "payload": payload,
    }


def decode_error(payload):
    require(len(payload) >= 4, "ERROR payload is shorter than 4 bytes")
    code, length = struct.unpack("!HH", payload[:4])
    require(len(payload) == 4 + length, "ERROR payload length is inconsistent")
    return code, payload[4:].decode("utf-8")


def decode_short(payload, offset=0):
    require(len(payload) >= offset + 2, "missing short-string length")
    length = struct.unpack("!H", payload[offset:offset + 2])[0]
    begin = offset + 2
    end = begin + length
    require(end <= len(payload), "short string extends past payload")
    return payload[begin:end].decode("utf-8"), end


def decode_task(payload, offset=0):
    task_id, offset = decode_short(payload, offset)
    task_type, offset = decode_short(payload, offset)
    require(len(payload) >= offset + 4, "missing long payload length")
    length = struct.unpack("!I", payload[offset:offset + 4])[0]
    offset += 4
    require(len(payload) >= offset + length + 18,
            "task record is truncated before fixed fields")
    task_payload = payload[offset:offset + length].decode("utf-8")
    offset += length
    priority = payload[offset]
    status = payload[offset + 1]
    created_at, updated_at = struct.unpack("!QQ", payload[offset + 2:offset + 18])
    offset += 18
    error, offset = decode_short(payload, offset)
    return {
        "id": task_id,
        "type": task_type,
        "payload": task_payload,
        "priority": priority,
        "status": status,
        "created_at": created_at,
        "updated_at": updated_at,
        "error": error,
    }, offset


class RawClient:
    def __init__(self, address):
        host, port = address.rsplit(":", 1)
        self.socket = socket.create_connection((host.strip("[]"), int(port)), timeout=4)
        self.socket.settimeout(4)
        self.next_id = 1

    def close(self):
        try:
            self.socket.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.socket.close()

    def request(self, command, payload=b""):
        request_id = self.next_id
        self.next_id += 1
        self.socket.sendall(make_frame(command, payload, request_id))
        frame = read_frame(self.socket)
        require(frame["request_id"] == request_id,
                "server did not echo request_id")
        require(frame["command"] == command, "server did not echo command")
        return frame

    def handshake(self, fragment=False):
        packet = make_frame(HELLO, b"\x01", self.next_id)
        request_id = self.next_id
        self.next_id += 1
        if fragment:
            for value in packet:
                self.socket.sendall(bytes([value]))
                time.sleep(0.0001)
        else:
            self.socket.sendall(packet)
        frame = read_frame(self.socket)
        require(frame["type"] == RESPONSE and frame["payload"] == b"\x01",
                "HELLO handshake failed")
        require(frame["request_id"] == request_id and frame["command"] == HELLO,
                "HELLO response did not match the request")


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


class ServerProcess:
    def __init__(self, binary, arguments):
        self.binary = str(binary)
        self.arguments = list(arguments)
        self.process = None
        self.log = ""
        self.address = None

    def start(self):
        self.process = subprocess.Popen(
            [self.binary] + self.arguments,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            bufsize=1,
        )
        selector = selectors.DefaultSelector()
        selector.register(self.process.stdout, selectors.EVENT_READ)
        deadline = time.monotonic() + 8
        try:
            while time.monotonic() < deadline:
                if self.process.poll() is not None:
                    self.log += self.process.stdout.read()
                    raise AssertionError("server exited during startup:\n" + self.log)
                events = selector.select(timeout=0.1)
                if not events:
                    continue
                line = self.process.stdout.readline()
                self.log += line
                if line.startswith("LISTENING "):
                    self.address = line.split(" ", 1)[1].strip()
                    return self
            raise AssertionError("server did not print LISTENING:\n" + self.log)
        finally:
            selector.close()

    def stop(self):
        if self.process is None:
            return
        if self.process.poll() is None:
            self.process.terminate()
        try:
            output, _ = self.process.communicate(timeout=6)
        except subprocess.TimeoutExpired:
            self.process.kill()
            output, _ = self.process.communicate(timeout=3)
            raise AssertionError("server did not stop gracefully")
        self.log += output or ""
        require(self.process.returncode == 0,
                "server exited abnormally:\n" + self.log)
        self.process = None


def send_fragmented(sock, packet):
    for value in packet:
        sock.sendall(bytes([value]))
        time.sleep(0.0001)


def create_payload(task_type, priority, payload):
    return short_string(task_type) + bytes([priority]) + long_string(payload)


def assert_response(frame, request_id=None, command=None):
    if request_id is not None:
        require(frame["request_id"] == request_id, "wrong request ID in response")
    if command is not None:
        require(frame["command"] == command, "wrong command in response")
    if frame["type"] == ERROR:
        code, message = decode_error(frame["payload"])
        raise AssertionError(f"unexpected server error {code}: {message}")
    require(frame["type"] == RESPONSE, "expected RESPONSE message")
    return frame["payload"]


def assert_error(frame, expected_code):
    require(frame["type"] == ERROR, "expected ERROR message")
    code, _ = decode_error(frame["payload"])
    require(code == expected_code,
            f"expected error code {expected_code}, received {code}")


def test_open_server(server_binary, client_binary, workdir):
    state = Path(workdir) / "open-state.db"
    port = free_port()
    server = ServerProcess(server_binary, [
        "--listen", f"127.0.0.1:{port}",
        "--state", str(state),
        "--mode", "open",
        "--max-payload", "4096",
        "--client-timeout-ms", "8000",
    ]).start()
    address = server.address

    client = RawClient(address)
    try:
        # Split the HELLO frame into individual writes. The header and payload
        # must be accumulated from a stream rather than assumed to be one read.
        client.handshake(fragment=True)

        # Two requests in one write exercise back-to-back frame extraction.
        first_id, second_id = client.next_id, client.next_id + 1
        client.next_id += 2
        client.socket.sendall(
            make_frame(PING, b"", first_id) + make_frame(PING, b"", second_id)
        )
        for expected_id in (first_id, second_id):
            frame = read_frame(client.socket)
            assert_response(frame, expected_id, PING)
            require(frame["payload"] == b"", "PING response should be empty")

        # A peer that stops halfway through a header occupies only its own
        # worker; another client must still receive a response promptly.
        slow = socket.create_connection(("127.0.0.1", port), timeout=4)
        slow.sendall(make_frame(PING, b"", 90)[:2])
        parallel_ping = subprocess.run(
            [client_binary, "--server", address, "ping"],
            check=False, capture_output=True, text=True, timeout=4,
        )
        slow.close()
        require(parallel_ping.returncode == 0 and "pong" in parallel_ping.stdout,
                "slow partial-frame client blocked other clients: code=" +
                str(parallel_ping.returncode) + " stdout=" + parallel_ping.stdout +
                " stderr=" + parallel_ping.stderr)

        # A normal request frame is fragmented across header and payload too.
        first_payload = "Привет, сеть!\nUTF-8: 🌍"
        packet = make_frame(CREATE, create_payload("email", 70, first_payload),
                            client.next_id)
        request_id = client.next_id
        client.next_id += 1
        send_fragmented(client.socket, packet)
        create_response = read_frame(client.socket)
        id_text, end = decode_short(assert_response(create_response, request_id, CREATE))
        require(end == len(create_response["payload"]), "extra CREATE response bytes")
        first_task_id = id_text

        get_response = client.request(GET, short_string(first_task_id))
        task, end = decode_task(assert_response(get_response, command=GET))
        require(end == len(get_response["payload"]), "extra GET response bytes")
        require(task["id"] == first_task_id and task["type"] == "email" and
                task["priority"] == 70 and task["status"] == 1 and
                task["payload"] == first_payload,
                "GET did not return the task created over TCP")
        require(task["created_at"] % 1000 == 0,
                "core timestamp should be represented as Unix milliseconds")

        list_response = client.request(LIST, b"\x01\x01")
        list_payload = assert_response(list_response, command=LIST)
        count = struct.unpack("!I", list_payload[:4])[0]
        listed, end = decode_task(list_payload, 4)
        require(count == 1 and listed["id"] == first_task_id and
                end == len(list_payload), "filtered LIST response is incorrect")

        start_response = client.request(START_NEXT)
        started, end = decode_task(assert_response(start_response, command=START_NEXT))
        require(started["id"] == first_task_id and started["status"] == 2 and
                end == len(start_response["payload"]),
                "START_NEXT did not atomically move the task to RUNNING")

        complete_response = client.request(COMPLETE, short_string(first_task_id))
        completed, _ = decode_task(assert_response(complete_response, command=COMPLETE))
        require(completed["status"] == 3, "COMPLETE did not update task state")
        assert_error(client.request(COMPLETE, short_string(first_task_id)),
                     ERROR_INVALID_TRANSITION)
        assert_error(client.request(GET, short_string("999999")), ERROR_NOT_FOUND)

        # Invalid UTF-8 is rejected before it reaches the practice-1 core.
        invalid_utf8 = b"\x00\x01\xff\x01\x00\x00\x00\x00"
        assert_error(client.request(CREATE, invalid_utf8), ERROR_INVALID_UTF8)
        assert_error(client.request(CREATE, create_payload("email", 101, "bad")),
                     ERROR_INVALID_ARGUMENTS)

        failed_id_response = client.request(
            CREATE, create_payload("worker", 100, "will fail")
        )
        failed_id, _ = decode_short(assert_response(failed_id_response, command=CREATE))
        started = client.request(START_NEXT)
        started_task, _ = decode_task(assert_response(started, command=START_NEXT))
        require(started_task["id"] == failed_id, "highest-priority task was not selected")
        failed = client.request(FAIL, short_string(failed_id) + short_string("ошибка"))
        failed_task, _ = decode_task(assert_response(failed, command=FAIL))
        require(failed_task["status"] == 4 and failed_task["error"] == "ошибка",
                "FAIL response did not preserve the UTF-8 error message")

        cancelled_response = client.request(
            CREATE, create_payload("cleanup", 50, "cancel me")
        )
        cancelled_id, _ = decode_short(
            assert_response(cancelled_response, command=CREATE)
        )
        cancelled = client.request(CANCEL, short_string(cancelled_id))
        cancelled_task, _ = decode_task(assert_response(cancelled, command=CANCEL))
        require(cancelled_task["status"] == 5,
                "CANCEL did not move a queued task to CANCELLED")
        cancelled_list = client.request(LIST, b"\x01\x05")
        cancelled_payload = assert_response(cancelled_list, command=LIST)
        cancelled_count = struct.unpack("!I", cancelled_payload[:4])[0]
        listed_cancelled, end = decode_task(cancelled_payload, 4)
        require(cancelled_count == 1 and listed_cancelled["id"] == cancelled_id and
                listed_cancelled["status"] == 5 and end == len(cancelled_payload),
                "LIST status filter did not return the cancelled task")

        # Create a batch and race independent START_NEXT requests. The core lock
        # protects the complete pop + QUEUED->RUNNING operation.
        concurrent_ids = set()
        for number in range(10):
            response = client.request(
                CREATE, create_payload("parallel", 20, f"job-{number}")
            )
            task_id, _ = decode_short(assert_response(response, command=CREATE))
            concurrent_ids.add(task_id)

        client.close()
        client = None

        def start_one(_):
            connection = RawClient(address)
            try:
                connection.handshake()
                response = connection.request(START_NEXT)
                payload = assert_response(response, command=START_NEXT)
                task, end = decode_task(payload)
                require(end == len(payload), "extra START_NEXT response bytes")
                return task["id"]
            finally:
                connection.close()

        with concurrent.futures.ThreadPoolExecutor(max_workers=10) as executor:
            started_ids = list(executor.map(start_one, range(10)))
        require(len(set(started_ids)) == 10,
                "two concurrent clients received the same task")
        require(set(started_ids) == concurrent_ids,
                "concurrent START_NEXT did not return every queued task once")

        stats_client = RawClient(address)
        try:
            stats_client.handshake()
            stats_frame = stats_client.request(STATS)
            stats_payload = assert_response(stats_frame, command=STATS)
            counts = struct.unpack("!QQQQQQB", stats_payload[:49])
            require(counts == (13, 0, 10, 1, 1, 1, 0),
                    f"unexpected STATS values: {counts}")
            require(len(stats_payload) == 49,
                    "STATS without queued tasks must omit max_priority")
            assert_error(stats_client.request(START_NEXT), ERROR_QUEUE_EMPTY)
            quit_response = stats_client.request(QUIT)
            require(quit_response["type"] == RESPONSE and
                    quit_response["payload"] == b"",
                    "QUIT should return an empty successful response")
        finally:
            stats_client.close()

        # The server answers a parseable oversized header without allocating the
        # announced payload, then closes that connection.
        oversized = socket.create_connection(("127.0.0.1", port), timeout=4)
        oversized.settimeout(4)
        oversized.sendall(struct.pack("!4sBBHQI", MAGIC, VERSION, REQUEST,
                                      PING, 777, 4097))
        oversized_response = read_frame(oversized)
        assert_error(oversized_response, ERROR_MESSAGE_TOO_LARGE)
        require(oversized.recv(1) == b"", "oversized-frame connection stayed open")
        oversized.close()

        # Header errors and unknown versions must not terminate the server.
        bad_version = RawClient(address)
        try:
            bad_version.socket.sendall(make_frame(PING, b"", 71, version=2))
            assert_error(read_frame(bad_version.socket), ERROR_UNSUPPORTED_VERSION)
        finally:
            bad_version.close()

        bad_type = socket.create_connection(("127.0.0.1", port), timeout=4)
        bad_type.settimeout(4)
        bad_type.sendall(make_frame(PING, b"", 72, message_type=9))
        assert_error(read_frame(bad_type), ERROR_INVALID_FRAME)
        bad_type.close()

        # Exercise the shipping CLI: both one-shot and interactive modes use TCP.
        ping = subprocess.run(
            [client_binary, "--server", address, "ping"],
            check=False, capture_output=True, text=True, timeout=8,
        )
        require(ping.returncode == 0 and "pong" in ping.stdout,
                "CLI ping failed:\n" + ping.stderr)
        shell = subprocess.run(
            [client_binary, "--server", address, "shell"],
            input='ping\ncreate --type "shell task" --priority 5 --payload "hello there"\nquit\n',
            check=False, capture_output=True, text=True, timeout=10,
        )
        require(shell.returncode == 0 and "pong" in shell.stdout and
                "Создано задание" in shell.stdout,
                "interactive CLI shell failed:\n" + shell.stdout + shell.stderr)
    finally:
        if client is not None:
            client.close()
        server.stop()

    # A fresh server process must reload the state file and keep ID allocation.
    server = ServerProcess(server_binary, [
        "--listen", f"127.0.0.1:{port}",
        "--state", str(state),
        "--mode", "open",
        "--max-payload", "4096",
        "--client-timeout-ms", "8000",
    ]).start()
    try:
        restored = RawClient(server.address)
        try:
            restored.handshake()
            frame = restored.request(GET, short_string(first_task_id))
            task, end = decode_task(assert_response(frame, command=GET))
            require(end == len(frame["payload"]) and task["status"] == 3,
                    "server restart did not restore persisted task state")
            response = restored.request(CREATE,
                                       create_payload("restart", 1, "new id"))
            next_id, _ = decode_short(assert_response(response, command=CREATE))
            require(int(next_id) > int(first_task_id),
                    "next task ID did not survive the restart")
        finally:
            restored.close()
    finally:
        server.stop()


def test_protected_server(server_binary, client_binary, workdir):
    state = Path(workdir) / "protected-state.db"
    token_path = Path(workdir) / "allowed-tokens.txt"
    secret = "correct horse battery staple"
    token_path.write_text("# service credentials\n\n" + secret + "\nbackup-token\n",
                          encoding="utf-8")
    empty_token_path = Path(workdir) / "empty-tokens.txt"
    empty_token_path.write_text("# only a comment\n\n", encoding="utf-8")
    invalid_tokens = subprocess.run(
        [server_binary, "--mode", "protected", "--token-file",
         str(empty_token_path)],
        check=False, capture_output=True, text=True, timeout=4,
    )
    require(invalid_tokens.returncode != 0 and "LISTENING" not in invalid_tokens.stdout,
            "protected server accepted an empty token set")
    port = free_port()
    server = ServerProcess(server_binary, [
        "--listen", f"127.0.0.1:{port}",
        "--state", str(state),
        "--mode", "protected",
        "--token-file", str(token_path),
        "--client-timeout-ms", "8000",
    ]).start()

    try:
        unauthenticated = RawClient(server.address)
        unauthenticated.handshake()
        assert_error(unauthenticated.request(CREATE,
                                             create_payload("email", 1, "blocked")),
                     ERROR_UNAUTHORIZED)
        require(unauthenticated.request(PING)["type"] == RESPONSE,
                "protected mode should allow PING before AUTH")
        unauthenticated.close()

        rejected = RawClient(server.address)
        rejected.handshake()
        for attempt in range(3):
            response = rejected.request(AUTH, short_string("wrong token"))
            assert_error(response, 5)
        require(rejected.socket.recv(1) == b"",
                "server did not close after three failed AUTH attempts")
        rejected.close()

        authenticated = RawClient(server.address)
        authenticated.handshake()
        auth_response = authenticated.request(AUTH, short_string(secret))
        require(auth_response["type"] == RESPONSE and
                auth_response["payload"] == b"",
                "valid token was not accepted")
        assert_error(authenticated.request(HELLO, b"\x01"),
                     ERROR_INVALID_ARGUMENTS)
        assert_error(authenticated.request(AUTH, short_string(secret)),
                     ERROR_INVALID_ARGUMENTS)
        created = authenticated.request(
            CREATE, create_payload("secure", 30, "authorized")
        )
        assert_response(created, command=CREATE)
        authenticated.close()

        protected_ping = subprocess.run(
            [client_binary, "--server", server.address,
             "--token-file", str(token_path), "--debug", "ping"],
            check=False, capture_output=True, text=True, timeout=8,
        )
        require(protected_ping.returncode == 0 and "pong" in protected_ping.stdout,
                "CLI did not authenticate using the token file:\n" +
                protected_ping.stderr)
        require(secret not in protected_ping.stdout + protected_ping.stderr,
                "debug CLI output exposed the configured token")

        environment = os.environ.copy()
        environment["TASKCTL_SERVER"] = server.address
        environment["TASKCTL_TOKEN"] = secret
        environment_ping = subprocess.run(
            [client_binary, "ping"], env=environment,
            check=False, capture_output=True, text=True, timeout=8,
        )
        require(environment_ping.returncode == 0 and "pong" in environment_ping.stdout,
                "CLI did not use TASKCTL_SERVER/TASKCTL_TOKEN environment values")
    finally:
        server.stop()

    require(secret not in server.log,
            "server wrote an authorization token to its logs")


def test_idle_client_timeout(server_binary, workdir):
    state = Path(workdir) / "timeout-state.db"
    port = free_port()
    server = ServerProcess(server_binary, [
        "--listen", f"127.0.0.1:{port}",
        "--state", str(state),
        "--mode", "open",
        "--client-timeout-ms", "500",
    ]).start()
    try:
        slow = socket.create_connection(("127.0.0.1", port), timeout=3)
        slow.settimeout(3)
        slow.sendall(b"TS")
        time.sleep(1.0)
        require(slow.recv(1) == b"",
                "server did not close an idle partial-frame connection")
        slow.close()
    finally:
        server.stop()


def test_invalid_configuration(server_binary):
    invalid_options = [
        ["--mode", "protected"],
        ["--log-level", "verbose"],
        ["--max-payload", "3"],
    ]
    for options in invalid_options:
        result = subprocess.run(
            [server_binary] + options,
            check=False, capture_output=True, text=True, timeout=4,
        )
        require(result.returncode != 0 and "LISTENING" not in result.stdout,
                f"invalid server configuration was not rejected before listen: {options}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--server", required=True)
    parser.add_argument("--client", required=True)
    args = parser.parse_args()
    server_binary = os.path.abspath(args.server)
    client_binary = os.path.abspath(args.client)

    test_invalid_configuration(server_binary)
    with tempfile.TemporaryDirectory(prefix="taskctl-network-test-") as workdir:
        test_open_server(server_binary, client_binary, workdir)
        test_protected_server(server_binary, client_binary, workdir)
        test_idle_client_timeout(server_binary, workdir)
    print("Network integration tests passed.")


if __name__ == "__main__":
    main()
