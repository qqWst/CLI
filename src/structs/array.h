#pragma once
#include <iostream>
#include <stdexcept>

template <typename T>
class Array {
private:
    T* data = nullptr;
    size_t sz = 0;
    size_t cp = 0;

    void expandCapacity(size_t newCapacity) {
        if (newCapacity <= cp) return;
        T* newData = new T[newCapacity];
        for (size_t i = 0; i < sz; ++i) newData[i] = data[i];
        delete[] data;
        data = newData;
        cp = newCapacity;
    }

public:
    Array() : data(nullptr), sz(0), cp(0) {}
    explicit Array(size_t size) : data(size > 0 ? new T[size] : nullptr), sz(size), cp(size) {}
    
    Array(const Array<T>& arr) : Array(arr.sz) {
        for (size_t i = 0; i < sz; ++i) data[i] = arr.data[i];
    }

    Array<T>& operator=(const Array<T>& arr) {
        if (this == &arr) return *this;
        T* newData = arr.sz > 0 ? new T[arr.sz] : nullptr;
        for (size_t i = 0; i < arr.sz; ++i) newData[i] = arr.data[i];
        delete[] data;
        data = newData;
        sz = cp = arr.sz;
        return *this;
    }

    ~Array() {
        delete[] data;
    }

    size_t size() const { return sz; }

    void push_back(const T& value) {
        if (sz == cp) expandCapacity(cp == 0 ? 4 : cp * 2);
        data[sz++] = value;
    }

    const T& get(size_t index) const {
        if (index >= sz) throw std::out_of_range("Индекс вне массива");
        return data[index];
    }

    void set(size_t index, const T& value) {
        if (index >= sz) throw std::out_of_range("Индекс вне массива");
        data[index] = value;
    }

    void deleteByIndex(size_t index) {
        if (index >= sz) throw std::out_of_range("Индекс вне массива");
        for (size_t i = index; i < sz - 1; ++i) data[i] = data[i + 1];
        --sz;
    }
};