#pragma once
#include <stdexcept>
#include "array.h"

template <typename K, typename V>
class HashTable {
private:
    struct Node { K key; V value; };
    
    Array<Node>* buckets = nullptr;
    size_t sz = 0;
    size_t cp = 0;
    const double MAX_LOAD_FACTOR = 0.75;

    size_t rehashCount = 0;
    double maxLoadFactor = 0.0;

    size_t hash(const K& key) const {
        size_t h = static_cast<size_t>(key);
        h ^= (h >> 16);
        h *= 0x85ebca6b;
        h ^= (h >> 13);
        return h;
    }

    size_t getIndex(const K& key, size_t capacity) const {
        return hash(key) % capacity;
    }

    void reHash(size_t newCapacity) {
        Array<Node>* newBuckets = new Array<Node>[newCapacity];
        for (size_t i = 0; i < cp; ++i) {
            for (size_t j = 0; j < buckets[i].size(); ++j) {
                Node item = buckets[i].get(j);
                size_t newIdx = getIndex(item.key, newCapacity);
                newBuckets[newIdx].push_back(item);
            }
        }
        delete[] buckets;
        buckets = newBuckets;
        cp = newCapacity;
    }

public:
    explicit HashTable(size_t capacity = 16) : sz(0), cp(capacity > 0 ? capacity : 16) {
        buckets = new Array<Node>[cp];
    }

    HashTable(const HashTable& other)
        : sz(other.sz), cp(other.cp), rehashCount(other.rehashCount),
        maxLoadFactor(other.maxLoadFactor) {
        buckets = new Array<Node>[cp];
        for (size_t i = 0; i < cp; ++i)
            for (size_t j = 0; j < other.buckets[i].size(); ++j)
                buckets[i].push_back(other.buckets[i].get(j));
    }

    HashTable& operator=(const HashTable& other) {
        if (this == &other) return *this;
        HashTable tmp(other);
        swap(tmp);
        return *this;
    }

    ~HashTable() {
        delete[] buckets;
    }

    void insert(const K& key, const V& value) {
        size_t idx = getIndex(key, cp);
        for (size_t i = 0; i < buckets[idx].size(); ++i) {
            if (buckets[idx].get(i).key == key) {
                buckets[idx].set(i, {key, value});
                return;
            }
        }
        double currentLF = static_cast<double>(sz + 1) / cp;
        if (currentLF > maxLoadFactor) maxLoadFactor = currentLF;

        if (currentLF >= MAX_LOAD_FACTOR) {
            rehashCount++;
            reHash(cp * 2);
            idx = getIndex(key, cp);
        }

        buckets[idx].push_back({key, value});
        sz++;
    }

    const V& get(const K& key) const {
        size_t idx = getIndex(key, cp);
        for (size_t i = 0; i < buckets[idx].size(); ++i) {
            if (buckets[idx].get(i).key == key) return buckets[idx].get(i).value;
        }
        throw std::out_of_range("Ключ не найден");
    }

    bool contains(const K& key) const {
        size_t idx = getIndex(key, cp);
        for (size_t i = 0; i < buckets[idx].size(); ++i) {
            if (buckets[idx].get(i).key == key) return true;
        }
        return false;
    }

    bool erase(const K& key) {
        size_t idx = getIndex(key, cp);
        for (size_t i = 0; i < buckets[idx].size(); ++i) {
            if (buckets[idx].get(i).key == key) {
                buckets[idx].deleteByIndex(i);
                --sz;
                return true;
            }
        }
        return false;
    }

    size_t getRehashCount() const { return rehashCount; }
    double getMaxLoadFactor() const { return maxLoadFactor; }
};