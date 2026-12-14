#pragma once

#include <stdlib.h>
#include <new>

/**
 * @brief Heap blocks allocated through operator new and not yet freed, in this test executable.
 * A test reads it before and after a scope; a difference means a leak.
 *
 * Exactly one .cpp per test executable (main.cpp) defines ALLOCATION_COUNTER_IMPLEMENTATION
 * before including this header; that file replaces the global operator new and delete.
 * The counter is not synchronized: tests that use it run on one thread.
 */
inline long liveAllocationCount = 0;

#ifdef ALLOCATION_COUNTER_IMPLEMENTATION

void* operator new(size_t size)
{
    void* block = malloc(size == 0 ? 1 : size);

    if (block == nullptr)
        throw std::bad_alloc();

    ++liveAllocationCount;
    return block;
}

void* operator new[](size_t size)
{
    return operator new(size);
}

void* operator new(size_t size, const std::nothrow_t&) noexcept
{
    void* block = malloc(size == 0 ? 1 : size);

    if (block != nullptr)
        ++liveAllocationCount;

    return block;
}

void* operator new[](size_t size, const std::nothrow_t& tag) noexcept
{
    return operator new(size, tag);
}

void operator delete(void* block) noexcept
{
    if (block == nullptr)
        return;

    --liveAllocationCount;
    free(block);
}

void operator delete[](void* block) noexcept
{
    operator delete(block);
}

void operator delete(void* block, size_t) noexcept
{
    operator delete(block);
}

void operator delete[](void* block, size_t) noexcept
{
    operator delete(block);
}

#endif
