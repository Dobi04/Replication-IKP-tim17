#include "RingBuffer.h"
#include <new>

struct RingBufferImpl
{
    void** data;
    uint32_t capacity;
    uint32_t size;
    uint32_t head;
    uint32_t tail;
};

RingBuffer::RingBuffer(uint32_t capacity)
{
    RingBufferImpl* impl = new RingBufferImpl;

    impl->data = nullptr;
    impl->capacity = capacity;
    impl->size = 0;
    impl->head = 0;
    impl->tail = 0;

    if (capacity > 0)
    {
        impl->data = new (std::nothrow) void*[capacity];

        if (impl->data == nullptr)
            impl->capacity = 0;
    }

    implementation = impl;
}

RingBuffer::~RingBuffer()
{
    RingBufferImpl* impl =
        static_cast<RingBufferImpl*>(implementation);

    delete[] impl->data;
    delete impl;
}

bool RingBuffer::Push(void* value)
{
    RingBufferImpl* impl =
        static_cast<RingBufferImpl*>(implementation);

    if (impl->size == impl->capacity)
        return false;

    impl->data[impl->tail] = value;
    impl->tail = (impl->tail + 1) % impl->capacity;
    impl->size++;

    return true;
}

void* RingBuffer::Pop()
{
    RingBufferImpl* impl =
        static_cast<RingBufferImpl*>(implementation);

    if (impl->size == 0)
        return nullptr;

    void* value = impl->data[impl->head];

    impl->head = (impl->head + 1) % impl->capacity;
    impl->size--;

    return value;
}

void* RingBuffer::Peek() const
{
    RingBufferImpl* impl =
        static_cast<RingBufferImpl*>(implementation);

    if (impl->size == 0)
        return nullptr;

    return impl->data[impl->head];
}

uint32_t RingBuffer::Size() const
{
    RingBufferImpl* impl =
        static_cast<RingBufferImpl*>(implementation);

    return impl->size;
}

bool RingBuffer::IsEmpty() const
{
    RingBufferImpl* impl =
        static_cast<RingBufferImpl*>(implementation);

    return impl->size == 0;
}

void RingBuffer::Clear()
{
    RingBufferImpl* impl =
        static_cast<RingBufferImpl*>(implementation);

    impl->head = 0;
    impl->tail = 0;
    impl->size = 0;
}