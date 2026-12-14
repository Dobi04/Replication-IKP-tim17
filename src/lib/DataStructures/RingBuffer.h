#pragma once

#include <stdint.h>

/**
 * @brief Fixed-capacity FIFO ring buffer of pointer values.
 *
 * Owns: its internal array, allocated once in the constructor and freed by the destructor.
 * Does not own: the values. The caller frees whatever the stored pointers point to.
 * Not thread-safe; the caller synchronizes access.
 */
class RingBuffer
{
public:
    /** @brief Construct a ring buffer. If the allocation fails, the capacity is 0 and every Push fails. */
    RingBuffer(uint32_t capacity);
    /** @brief Free the internal array. Stored values are not freed. */
    ~RingBuffer();
    RingBuffer(const RingBuffer&) = delete;
    RingBuffer& operator=(const RingBuffer&) = delete;
    /** @brief Add a value; returns false when the buffer is full. */
    bool Push(void* value);
    /** @brief Remove and return the oldest value; nullptr when empty. */
    void* Pop();
    /** @brief Return the oldest value without removing it; nullptr when empty. */
    void* Peek() const;
    /** @brief Return the current number of values. */
    uint32_t Size() const;
    /** @brief Return true when the buffer is empty. */
    bool IsEmpty() const;
    /** @brief Remove all values. Stored values are not freed. */
    void Clear();
private:
    void* implementation;
};
