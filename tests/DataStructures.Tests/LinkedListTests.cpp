#include "../TestFramework.h"
#include "../AllocationCounter.h"

#include "DataStructures/LinkedList.h"

static void* Value(uintptr_t number)
{
    return reinterpret_cast<void*>(number);
}

TEST(LinkedListEmpty)
{
    LinkedList list;
    ASSERT_EQ(list.Size(), 0u);
    ASSERT_TRUE(list.IsEmpty());
    ASSERT_TRUE(list.PopFront() == nullptr);
    ASSERT_TRUE(list.PeekFront() == nullptr);
    ASSERT_TRUE(!list.Remove(Value(1)));
    return true;
}

TEST(LinkedListOneElement)
{
    LinkedList list;
    ASSERT_TRUE(list.Append(Value(5)));
    ASSERT_EQ(list.Size(), 1u);
    ASSERT_TRUE(list.PeekFront() == Value(5));
    ASSERT_TRUE(list.PopFront() == Value(5));
    ASSERT_TRUE(list.IsEmpty());
    ASSERT_TRUE(list.Append(Value(6)));
    ASSERT_TRUE(list.PeekFront() == Value(6));
    return true;
}

TEST(LinkedListRemoveHeadMiddleTail)
{
    LinkedList list;
    for (uintptr_t i = 1; i <= 5; ++i)
    {
        ASSERT_TRUE(list.Append(Value(i)));
    }
    ASSERT_TRUE(list.Remove(Value(1)));
    ASSERT_TRUE(list.Remove(Value(3)));
    ASSERT_TRUE(list.Remove(Value(5)));
    ASSERT_TRUE(!list.Remove(Value(5)));
    ASSERT_EQ(list.Size(), 2u);

    // Appending after removing the tail must link after the new tail.
    ASSERT_TRUE(list.Append(Value(6)));
    ASSERT_TRUE(list.PopFront() == Value(2));
    ASSERT_TRUE(list.PopFront() == Value(4));
    ASSERT_TRUE(list.PopFront() == Value(6));
    ASSERT_TRUE(list.IsEmpty());
    return true;
}

TEST(LinkedListRemoveOnlyElement)
{
    LinkedList list;
    ASSERT_TRUE(list.Append(Value(1)));
    ASSERT_TRUE(list.Remove(Value(1)));
    ASSERT_TRUE(list.IsEmpty());
    ASSERT_TRUE(list.Append(Value(2)));
    ASSERT_TRUE(list.PeekFront() == Value(2));
    ASSERT_EQ(list.Size(), 1u);
    return true;
}

TEST(LinkedList10000InOrder)
{
    LinkedList list;
    for (uintptr_t i = 1; i <= 10000; ++i)
    {
        ASSERT_TRUE(list.Append(Value(i)));
    }
    ASSERT_EQ(list.Size(), 10000u);
    for (uintptr_t i = 1; i <= 10000; ++i)
    {
        ASSERT_TRUE(list.PopFront() == Value(i));
    }
    ASSERT_TRUE(list.IsEmpty());
    return true;
}

TEST(LinkedListFreesEverything)
{
    const long before = liveAllocationCount;
    {
        LinkedList list;
        for (uintptr_t i = 1; i <= 10000; ++i)
        {
            ASSERT_TRUE(list.Append(Value(i)));
        }
        ASSERT_TRUE(list.Remove(Value(500)));
        list.PopFront();
        ASSERT_EQ(liveAllocationCount, before + 9998);
        list.Clear();
        ASSERT_EQ(liveAllocationCount, before);
        ASSERT_TRUE(list.Append(Value(1)));
    }
    ASSERT_EQ(liveAllocationCount, before);
    return true;
}
