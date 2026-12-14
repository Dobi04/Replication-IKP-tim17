#include "Queue.h"
#include <new>

struct QueueNode
{
    void* data;
    QueueNode* next;
};

struct QueueImpl
{
    QueueNode* head;
    QueueNode* tail;
    uint32_t size;
};

Queue::Queue()
{
    QueueImpl* impl = new QueueImpl;

    impl->head = nullptr;
    impl->tail = nullptr;
    impl->size = 0;

    implementation = impl;
}

Queue::~Queue()
{
    Clear();

    delete static_cast<QueueImpl*>(implementation);
}

bool Queue::Push(void* value)
{
    QueueImpl* impl = static_cast<QueueImpl*>(implementation);

    QueueNode* newNode = new (std::nothrow) QueueNode;

    if (newNode == nullptr)
        return false;

    newNode->data = value;
    newNode->next = nullptr;

    if (impl->head == nullptr)
    {
        impl->head = newNode;
        impl->tail = newNode;
    }
    else
    {
        impl->tail->next = newNode;
        impl->tail = newNode;
    }

    impl->size++;
    return true;
}

void* Queue::Pop()
{
    QueueImpl* impl = static_cast<QueueImpl*>(implementation);

    if (impl->head == nullptr)
        return nullptr;

    QueueNode* current = impl->head;
    void* data = current->data;

    impl->head = current->next;

    if (impl->head == nullptr)
        impl->tail = nullptr;

    delete current;
    impl->size--;

    return data;
}

void* Queue::Peek() const
{
    QueueImpl* impl = static_cast<QueueImpl*>(implementation);

    if (impl->head == nullptr)
        return nullptr;

    return impl->head->data;
}

uint32_t Queue::Size() const
{
    QueueImpl* impl = static_cast<QueueImpl*>(implementation);

    return impl->size;
}

bool Queue::IsEmpty() const
{
    QueueImpl* impl = static_cast<QueueImpl*>(implementation);

    return impl->size == 0;
}

void Queue::Clear()
{
    QueueImpl* impl = static_cast<QueueImpl*>(implementation);

    while (impl->head != nullptr)
    {
        QueueNode* current = impl->head;
        impl->head = current->next;
        delete current;
    }

    impl->tail = nullptr;
    impl->size = 0;
}