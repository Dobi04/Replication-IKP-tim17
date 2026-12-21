#include "../TestFramework.h"
#include "../AllocationCounter.h"

#include "DataStructures/Queue.h"

static void* Value(uintptr_t number)
{
    return reinterpret_cast<void*>(number);
}

TEST(QueueEmpty)
{
    Queue queue;
    ASSERT_EQ(queue.Size(), 0u);
    ASSERT_TRUE(queue.IsEmpty());
    ASSERT_TRUE(queue.Pop() == nullptr);
    ASSERT_TRUE(queue.Peek() == nullptr);
    return true;
}

TEST(QueueOneElement)
{
    Queue queue;
    ASSERT_TRUE(queue.Push(Value(3)));
    ASSERT_EQ(queue.Size(), 1u);
    ASSERT_TRUE(queue.Peek() == Value(3));
    ASSERT_TRUE(queue.Pop() == Value(3));
    ASSERT_TRUE(queue.IsEmpty());
    ASSERT_TRUE(queue.Pop() == nullptr);
    return true;
}

TEST(QueueFifo10000)
{
    Queue queue;
    for (uintptr_t i = 1; i <= 10000; ++i)
    {
        ASSERT_TRUE(queue.Push(Value(i)));
    }
    ASSERT_EQ(queue.Size(), 10000u);
    for (uintptr_t i = 1; i <= 10000; ++i)
    {
        ASSERT_TRUE(queue.Pop() == Value(i));
    }
    ASSERT_TRUE(queue.IsEmpty());
    return true;
}

TEST(QueueUsableAfterEmptyingAndClear)
{
    Queue queue;
    ASSERT_TRUE(queue.Push(Value(1)));
    queue.Pop();
    ASSERT_TRUE(queue.Push(Value(2)));
    ASSERT_TRUE(queue.Push(Value(3)));
    ASSERT_TRUE(queue.Pop() == Value(2));
    queue.Clear();
    ASSERT_TRUE(queue.IsEmpty());
    ASSERT_TRUE(queue.Push(Value(4)));
    ASSERT_TRUE(queue.Peek() == Value(4));
    return true;
}

TEST(QueueFreesEverything)
{
    const long before = liveAllocationCount;
    {
        Queue queue;
        for (uintptr_t i = 1; i <= 10000; ++i)
        {
            ASSERT_TRUE(queue.Push(Value(i)));
        }
        for (int i = 0; i < 100; ++i)
        {
            queue.Pop();
        }
    }
    ASSERT_EQ(liveAllocationCount, before);
    return true;
}
