#pragma once

#include <stdint.h>

/** @brief Node in a linked list. Allocated and freed by LinkedList only. */
struct LinkedListNode
{
    void* data;
    LinkedListNode* next;
};

/**
 * @brief Singly linked list of pointer values.
 *
 * Owns: its nodes, freed by Remove, PopFront, Clear and the destructor.
 * Does not own: the values. The caller frees whatever the stored pointers point to.
 * Not thread-safe; the caller synchronizes access.
 */
class LinkedList
{
public:
    /** @brief Construct an empty list. */
    LinkedList();
    /** @brief Free all nodes. Stored values are not freed. */
    ~LinkedList();
    LinkedList(const LinkedList&) = delete;
    LinkedList& operator=(const LinkedList&) = delete;
    /** @brief Append data to the end of the list. Returns false if the node allocation fails. */
    bool Append(void* data);
    /** @brief Remove the first node holding data. Returns false when no node holds it. */
    bool Remove(void* data);
    /** @brief Remove the first node and return its value; nullptr when empty. */
    void* PopFront();
    /** @brief Return the first value without removing it; nullptr when empty. */
    void* PeekFront() const;
    /** @brief Return the number of nodes. */
    uint32_t Size() const;
    /** @brief Return true when the list has no nodes. */
    bool IsEmpty() const;
    /** @brief Free all nodes. Stored values are not freed. */
    void Clear();
private:
    LinkedListNode* head;
    LinkedListNode* tail;
    uint32_t size;
};
