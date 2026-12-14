#include "DynamicArray.h"
#include <new>

struct DynamicArrayImpl
{
    void** data;
    uint32_t size;
    uint32_t capacity;
};

DynamicArray::DynamicArray()
{
    DynamicArrayImpl* impl = new DynamicArrayImpl;

    impl->data = nullptr;
    impl->size = 0;
    impl->capacity = 0;

    implementation = impl;
}

DynamicArray::~DynamicArray()
{
    DynamicArrayImpl* impl =
        static_cast<DynamicArrayImpl*>(implementation);

    delete[] impl->data;
    delete impl;
}

bool DynamicArray::Push(void* value)
{
    DynamicArrayImpl* impl =
        static_cast<DynamicArrayImpl*>(implementation);

    if (impl->size == impl->capacity)
    {
        uint32_t newCapacity = (impl->capacity == 0)
            ? 4
            : impl->capacity * 2;

        void** newData = new (std::nothrow) void*[newCapacity];

        if (newData == nullptr)
            return false;

        for (uint32_t i = 0; i < impl->size; i++)
        {
            newData[i] = impl->data[i];
        }

        delete[] impl->data;

        impl->data = newData;
        impl->capacity = newCapacity;
    }

    impl->data[impl->size] = value;
    impl->size++;

    return true;
}

void* DynamicArray::Pop()
{
    DynamicArrayImpl* impl =
        static_cast<DynamicArrayImpl*>(implementation);

    if (impl->size == 0)
        return nullptr;

    impl->size--;

    return impl->data[impl->size];
}

void* DynamicArray::At(uint32_t index) const
{
    DynamicArrayImpl* impl =
        static_cast<DynamicArrayImpl*>(implementation);

    if (index >= impl->size)
        return nullptr;

    return impl->data[index];
}

bool DynamicArray::Set(uint32_t index, void* value)
{
    DynamicArrayImpl* impl =
        static_cast<DynamicArrayImpl*>(implementation);

    if (index >= impl->size)
        return false;

    impl->data[index] = value;

    return true;
}

uint32_t DynamicArray::Size() const
{
    DynamicArrayImpl* impl =
        static_cast<DynamicArrayImpl*>(implementation);

    return impl->size;
}

bool DynamicArray::IsEmpty() const
{
    DynamicArrayImpl* impl =
        static_cast<DynamicArrayImpl*>(implementation);

    return impl->size == 0;
}

void DynamicArray::Clear()
{
    DynamicArrayImpl* impl =
        static_cast<DynamicArrayImpl*>(implementation);

    impl->size = 0;
}
