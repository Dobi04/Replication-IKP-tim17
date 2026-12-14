#include "../TestFramework.h"
#include "../AllocationCounter.h"

#include "DataStructures/HashMap.h"

#include <stdio.h>
#include <string.h>

static void* Value(uintptr_t number)
{
    return reinterpret_cast<void*>(number);
}

TEST(HashMapEmpty)
{
    HashMap map;
    ASSERT_EQ(map.Size(), 0u);
    ASSERT_TRUE(map.Get(1) == nullptr);
    ASSERT_TRUE(!map.Contains(1));
    ASSERT_TRUE(!map.Remove(1));
    return true;
}

TEST(HashMapOneElementAndOverwrite)
{
    HashMap map;
    ASSERT_TRUE(map.Put(42, Value(1)));
    ASSERT_TRUE(map.Contains(42));
    ASSERT_TRUE(map.Get(42) == Value(1));
    ASSERT_TRUE(map.Put(42, Value(2)));
    ASSERT_EQ(map.Size(), 1u);
    ASSERT_TRUE(map.Get(42) == Value(2));
    ASSERT_TRUE(map.Remove(42));
    ASSERT_TRUE(!map.Contains(42));
    ASSERT_EQ(map.Size(), 0u);
    return true;
}

TEST(HashMapCollisionsInOneBucket)
{
    // The map starts with 16 buckets, so 1, 17 and 33 share a bucket.
    HashMap map;
    ASSERT_TRUE(map.Put(1, Value(1)));
    ASSERT_TRUE(map.Put(17, Value(17)));
    ASSERT_TRUE(map.Put(33, Value(33)));
    ASSERT_TRUE(map.Get(1) == Value(1));
    ASSERT_TRUE(map.Get(17) == Value(17));
    ASSERT_TRUE(map.Get(33) == Value(33));
    ASSERT_TRUE(map.Remove(17));
    ASSERT_TRUE(!map.Contains(17));
    ASSERT_TRUE(map.Get(1) == Value(1));
    ASSERT_TRUE(map.Get(33) == Value(33));
    ASSERT_TRUE(map.Remove(33));
    ASSERT_TRUE(map.Remove(1));
    ASSERT_EQ(map.Size(), 0u);
    return true;
}

TEST(HashMap10000GrowAndRemove)
{
    HashMap map;
    for (uint64_t key = 1; key <= 10000; ++key)
    {
        ASSERT_TRUE(map.Put(key, Value(static_cast<uintptr_t>(key))));
    }
    ASSERT_EQ(map.Size(), 10000u);
    for (uint64_t key = 1; key <= 10000; ++key)
    {
        ASSERT_TRUE(map.Get(key) == Value(static_cast<uintptr_t>(key)));
    }
    for (uint64_t key = 2; key <= 10000; key += 2)
    {
        ASSERT_TRUE(map.Remove(key));
    }
    ASSERT_EQ(map.Size(), 5000u);
    for (uint64_t key = 1; key <= 10000; ++key)
    {
        ASSERT_EQ(map.Contains(key), key % 2 == 1);
    }
    ASSERT_TRUE(!map.Contains(0));
    ASSERT_TRUE(!map.Contains(10001));
    return true;
}

TEST(HashMapFreesEverything)
{
    const long before = liveAllocationCount;
    {
        HashMap map;
        for (uint64_t key = 1; key <= 10000; ++key)
        {
            ASSERT_TRUE(map.Put(key, nullptr));
        }
        ASSERT_TRUE(map.Remove(5));
    }
    ASSERT_EQ(liveAllocationCount, before);
    return true;
}

TEST(StringHashMapEmptyAndNullKey)
{
    StringHashMap map;
    ASSERT_EQ(map.Size(), 0u);
    ASSERT_TRUE(map.Get("red1") == nullptr);
    ASSERT_TRUE(!map.Contains("red1"));
    ASSERT_TRUE(!map.Remove("red1"));
    ASSERT_TRUE(!map.Put(nullptr, Value(1)));
    ASSERT_TRUE(map.Get(nullptr) == nullptr);
    ASSERT_TRUE(!map.Contains(nullptr));
    ASSERT_TRUE(!map.Remove(nullptr));
    return true;
}

TEST(StringHashMapCopiesKey)
{
    StringHashMap map;
    char key[16];
    strcpy_s(key, "red1");
    ASSERT_TRUE(map.Put(key, Value(1)));
    strcpy_s(key, "xxxx");
    ASSERT_TRUE(map.Get("red1") == Value(1));
    ASSERT_TRUE(!map.Contains("xxxx"));
    return true;
}

TEST(StringHashMapOverwriteAndRemove)
{
    StringHashMap map;
    ASSERT_TRUE(map.Put("red1", Value(1)));
    ASSERT_TRUE(map.Put("red2", Value(2)));
    ASSERT_TRUE(map.Put("red1", Value(3)));
    ASSERT_EQ(map.Size(), 2u);
    ASSERT_TRUE(map.Get("red1") == Value(3));
    ASSERT_TRUE(map.Remove("red1"));
    ASSERT_TRUE(!map.Contains("red1"));
    ASSERT_TRUE(map.Get("red2") == Value(2));
    ASSERT_TRUE(map.Put("", Value(4)));
    ASSERT_TRUE(map.Get("") == Value(4));
    return true;
}

TEST(StringHashMap10000GrowAndRemove)
{
    StringHashMap map;
    char key[32];
    for (uintptr_t i = 1; i <= 10000; ++i)
    {
        snprintf(key, sizeof(key), "queue-%u", static_cast<unsigned int>(i));
        ASSERT_TRUE(map.Put(key, Value(i)));
    }
    ASSERT_EQ(map.Size(), 10000u);
    for (uintptr_t i = 1; i <= 10000; ++i)
    {
        snprintf(key, sizeof(key), "queue-%u", static_cast<unsigned int>(i));
        ASSERT_TRUE(map.Get(key) == Value(i));
        if (i % 2 == 0)
        {
            ASSERT_TRUE(map.Remove(key));
        }
    }
    ASSERT_EQ(map.Size(), 5000u);
    ASSERT_TRUE(map.Contains("queue-9999"));
    ASSERT_TRUE(!map.Contains("queue-10000"));
    return true;
}

TEST(StringHashMapFreesKeysAndNodes)
{
    const long before = liveAllocationCount;
    {
        StringHashMap map;
        char key[32];
        for (unsigned int i = 1; i <= 10000; ++i)
        {
            snprintf(key, sizeof(key), "queue-%u", i);
            ASSERT_TRUE(map.Put(key, nullptr));
        }
        ASSERT_TRUE(map.Remove("queue-1"));
    }
    ASSERT_EQ(liveAllocationCount, before);
    return true;
}
