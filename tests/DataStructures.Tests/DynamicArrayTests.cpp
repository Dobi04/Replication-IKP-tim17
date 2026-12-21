#include "../TestFramework.h"
#include "../AllocationCounter.h"

#include "DataStructures/DynamicArray.h"

static void* Value(uintptr_t number)
{
    return reinterpret_cast<void*>(number);
}

TEST(DynamicArrayEmpty)
{
    DynamicArray array;
    ASSERT_EQ(array.Size(), 0u);
    ASSERT_TRUE(array.IsEmpty());
    ASSERT_TRUE(array.Pop() == nullptr);
    ASSERT_TRUE(array.At(0) == nullptr);
    ASSERT_TRUE(!array.Set(0, Value(1)));
    return true;
}

TEST(DynamicArrayOneElement)
{
    DynamicArray array;
    ASSERT_TRUE(array.Push(Value(7)));
    ASSERT_EQ(array.Size(), 1u);
    ASSERT_TRUE(!array.IsEmpty());
    ASSERT_TRUE(array.At(0) == Value(7));
    ASSERT_TRUE(array.At(1) == nullptr);
    ASSERT_TRUE(array.Set(0, Value(8)));
    ASSERT_TRUE(array.Pop() == Value(8));
    ASSERT_TRUE(array.IsEmpty());
    return true;
}

TEST(DynamicArrayGrowsTo10000AndKeepsOrder)
{
    DynamicArray array;
    for (uintptr_t i = 1; i <= 10000; ++i)
    {
        ASSERT_TRUE(array.Push(Value(i)));
    }
    ASSERT_EQ(array.Size(), 10000u);
    for (uint32_t i = 0; i < 10000; ++i)
    {
        ASSERT_TRUE(array.At(i) == Value(i + 1));
    }
    ASSERT_TRUE(array.Pop() == Value(10000));
    ASSERT_EQ(array.Size(), 9999u);
    return true;
}

TEST(DynamicArrayClearKeepsArrayUsable)
{
    DynamicArray array;
    ASSERT_TRUE(array.Push(Value(1)));
    ASSERT_TRUE(array.Push(Value(2)));
    array.Clear();
    ASSERT_TRUE(array.IsEmpty());
    ASSERT_TRUE(array.At(0) == nullptr);
    ASSERT_TRUE(array.Push(Value(3)));
    ASSERT_TRUE(array.At(0) == Value(3));
    return true;
}

TEST(DynamicArrayFreesEverything)
{
    const long before = liveAllocationCount;
    {
        DynamicArray array;
        for (uintptr_t i = 1; i <= 10000; ++i)
        {
            ASSERT_TRUE(array.Push(Value(i)));
        }
        ASSERT_TRUE(liveAllocationCount > before);
    }
    ASSERT_EQ(liveAllocationCount, before);
    return true;
}
