#include "../TestFramework.h"
#include "../AllocationCounter.h"

#include "DataStructures/RingBuffer.h"

static void* Value(uintptr_t number)
{
    return reinterpret_cast<void*>(number);
}

TEST(RingBufferEmpty)
{
    RingBuffer buffer(4);
    ASSERT_EQ(buffer.Size(), 0u);
    ASSERT_TRUE(buffer.IsEmpty());
    ASSERT_TRUE(buffer.Pop() == nullptr);
    ASSERT_TRUE(buffer.Peek() == nullptr);
    return true;
}

TEST(RingBufferZeroCapacityRejectsPush)
{
    RingBuffer buffer(0);
    ASSERT_TRUE(!buffer.Push(Value(1)));
    ASSERT_TRUE(buffer.Pop() == nullptr);
    return true;
}

TEST(RingBufferOneElement)
{
    RingBuffer buffer(1);
    ASSERT_TRUE(buffer.Push(Value(9)));
    ASSERT_TRUE(!buffer.Push(Value(10)));
    ASSERT_TRUE(buffer.Peek() == Value(9));
    ASSERT_TRUE(buffer.Pop() == Value(9));
    ASSERT_TRUE(buffer.IsEmpty());
    return true;
}

TEST(RingBufferFullAndWrapAround)
{
    RingBuffer buffer(3);
    ASSERT_TRUE(buffer.Push(Value(1)));
    ASSERT_TRUE(buffer.Push(Value(2)));
    ASSERT_TRUE(buffer.Push(Value(3)));
    ASSERT_TRUE(!buffer.Push(Value(4)));
    ASSERT_TRUE(buffer.Pop() == Value(1));
    ASSERT_TRUE(buffer.Push(Value(4)));
    ASSERT_TRUE(buffer.Pop() == Value(2));
    ASSERT_TRUE(buffer.Pop() == Value(3));
    ASSERT_TRUE(buffer.Pop() == Value(4));
    ASSERT_TRUE(buffer.IsEmpty());
    return true;
}

TEST(RingBuffer10000ThroughSmallBuffer)
{
    RingBuffer buffer(64);
    uintptr_t next = 1;
    for (uintptr_t i = 1; i <= 10000; ++i)
    {
        if (!buffer.Push(Value(i)))
        {
            ASSERT_TRUE(buffer.Pop() == Value(next++));
            ASSERT_TRUE(buffer.Push(Value(i)));
        }
    }
    ASSERT_EQ(buffer.Size(), 64u);
    while (!buffer.IsEmpty())
    {
        ASSERT_TRUE(buffer.Pop() == Value(next++));
    }
    ASSERT_EQ(next, static_cast<uintptr_t>(10001));
    return true;
}

TEST(RingBufferClear)
{
    RingBuffer buffer(2);
    ASSERT_TRUE(buffer.Push(Value(1)));
    ASSERT_TRUE(buffer.Push(Value(2)));
    buffer.Clear();
    ASSERT_TRUE(buffer.IsEmpty());
    ASSERT_TRUE(buffer.Push(Value(3)));
    ASSERT_TRUE(buffer.Push(Value(4)));
    ASSERT_TRUE(buffer.Pop() == Value(3));
    return true;
}

TEST(RingBufferFreesEverything)
{
    const long before = liveAllocationCount;
    {
        RingBuffer buffer(1000);
        ASSERT_TRUE(buffer.Push(Value(1)));
    }
    ASSERT_EQ(liveAllocationCount, before);
    return true;
}
