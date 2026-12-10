#pragma once
#include <stdexcept>
#include "array.h"
#include "task.h"

template <typename T = Task>
class PriorityQueue {
private:
    Array<T> heap;

    bool hasPriority(const Task& lhs, const Task& rhs) const {
        if (lhs.getPriority() != rhs.getPriority())
            return lhs.getPriority() > rhs.getPriority();
        return lhs.getId() < rhs.getId(); 
    }

    void swapNodes(size_t i, size_t j) {
        T temp = heap.get(i);
        heap.set(i, heap.get(j));
        heap.set(j, temp);
    }

    void siftUp(size_t index) {
        while (index > 0) {
            size_t parent = (index - 1) / 2;
            if (hasPriority(heap.get(index), heap.get(parent))) {
                swapNodes(index, parent);
                index = parent;
            } else break;
        }
    }

    void siftDown(size_t index) {
        size_t sz = heap.size();
        while (true) {
            size_t left = 2 * index + 1;
            size_t right = 2 * index + 2;
            size_t best = index;
            if (left < sz && hasPriority(heap.get(left), heap.get(best))) best = left;
            if (right < sz && hasPriority(heap.get(right), heap.get(best))) best = right;
            if (best == index) break;
            swapNodes(index, best);
            index = best;
        }
    }

public:
    PriorityQueue() = default;

    void push(const T& val) {
        heap.push_back(val);
        siftUp(heap.size() - 1);
    }

    const T& nextTask() const {
        if (heap.size() == 0) throw std::out_of_range("Очередь пуста");
        return heap.get(0);
    }

    T pop() {
        if (heap.size() == 0) throw std::out_of_range("Очередь пуста");
        T top = heap.get(0);
        size_t last = heap.size() - 1;
        swapNodes(0, last);
        heap.deleteByIndex(last);
        if (heap.size() > 0) siftDown(0);
        return top;
    }

    bool removeById(size_t id) {
        for (size_t index = 0; index < heap.size(); ++index) {
            if (heap.get(index).getId() != id) continue;

            const size_t last = heap.size() - 1;
            if (index != last) swapNodes(index, last);
            heap.deleteByIndex(last);
            if (index < heap.size()) {
                if (index > 0 && hasPriority(heap.get(index), heap.get((index - 1) / 2)))
                    siftUp(index);
                else
                    siftDown(index);
            }
            return true;
        }
        return false;
    }

    bool empty() const { return heap.size() == 0; }
};