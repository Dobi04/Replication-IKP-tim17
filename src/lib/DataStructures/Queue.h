#pragma once

#include <stdint.h>

/**
 * @brief FIFO queue of pointer values.
 *
 * Owns: its nodes, freed by Pop, Clear and the destructor.
 * Does not own: the values. The caller frees whatever the stored pointers point to.
 * Not thread-safe; the caller synchronizes access.
 */
class Queue
{
public:
    /** @brief Construct an empty queue. */
    Queue();
    /** @brief Free all nodes. Stored values are not freed. */
    ~Queue();
    Queue(const Queue&) = delete;
    Queue& operator=(const Queue&) = delete;
    /** @brief Add a value to the back. Returns false if the node allocation fails. */
    bool Push(void* value);
    /** @brief Remove and return the front value; nullptr when empty. */
    void* Pop();
    /** @brief Return the front value without removing it; nullptr when empty. */
    void* Peek() const;
    /** @brief Return the number of queued values. */
    uint32_t Size() const;
    /** @brief Return true when the queue is empty. */
    bool IsEmpty() const;
    /** @brief Free all nodes. Stored values are not freed. */
    void Clear();
private:
    void* implementation;
};
