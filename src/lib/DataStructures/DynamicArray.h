#pragma once

#include <stdint.h>

/**
 * @brief Growable array of pointer values.
 *
 * Owns: its internal pointer array, freed by the destructor.
 * Does not own: the values. The caller frees whatever the stored pointers point to.
 * Not thread-safe; the caller synchronizes access.
 */
class DynamicArray
{
public:
    /** @brief Construct an empty dynamic array. No allocation until the first Push. */
    DynamicArray();
    /** @brief Free the internal array. Stored values are not freed. */
    ~DynamicArray();
    DynamicArray(const DynamicArray&) = delete;
    DynamicArray& operator=(const DynamicArray&) = delete;
    /** @brief Append a value; doubles the capacity when full. Returns false if the allocation fails. */
    bool Push(void* value);
    /** @brief Remove and return the last value; nullptr when empty. */
    void* Pop();
    /** @brief Return the value at an index; nullptr when the index is out of range. */
    void* At(uint32_t index) const;
    /** @brief Replace the value at an index; false when the index is out of range. */
    bool Set(uint32_t index, void* value);
    /** @brief Return the number of values. */
    uint32_t Size() const;
    /** @brief Return true when the array is empty. */
    bool IsEmpty() const;
    /** @brief Remove all values and keep the capacity. Stored values are not freed. */
    void Clear();
private:
    void* implementation;
};
