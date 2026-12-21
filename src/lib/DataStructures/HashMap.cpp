#include "HashMap.h"
#include <new>
#include <string.h>

static const uint32_t INITIAL_BUCKET_COUNT = 16;

// ==================== HASH MAP ====================

struct HashNode
{
    uint64_t key;
    void* value;
    HashNode* next;
};

struct HashMapImpl
{
    HashNode** buckets;
    uint32_t capacity;
    uint32_t size;
};

static uint32_t HashInteger(uint64_t key, uint32_t capacity)
{
    return static_cast<uint32_t>(key % capacity);
}

static HashNode* FindNode(const HashMapImpl* impl, uint64_t key)
{
    HashNode* current = impl->buckets[HashInteger(key, impl->capacity)];

    while (current != nullptr && current->key != key)
        current = current->next;

    return current;
}

// Doubles the bucket array and moves every node. If the allocation fails the map keeps
// its current buckets: it still works, only with longer chains.
static void Grow(HashMapImpl* impl)
{
    uint32_t newCapacity = impl->capacity * 2;
    HashNode** newBuckets = new (std::nothrow) HashNode*[newCapacity]();

    if (newBuckets == nullptr)
        return;

    for (uint32_t i = 0; i < impl->capacity; i++)
    {
        HashNode* current = impl->buckets[i];

        while (current != nullptr)
        {
            HashNode* next = current->next;
            uint32_t index = HashInteger(current->key, newCapacity);

            current->next = newBuckets[index];
            newBuckets[index] = current;

            current = next;
        }
    }

    delete[] impl->buckets;

    impl->buckets = newBuckets;
    impl->capacity = newCapacity;
}

HashMap::HashMap()
{
    HashMapImpl* impl = new HashMapImpl;

    impl->capacity = INITIAL_BUCKET_COUNT;
    impl->size = 0;
    impl->buckets = new HashNode*[impl->capacity]();

    implementation = impl;
}

HashMap::~HashMap()
{
    HashMapImpl* impl = static_cast<HashMapImpl*>(implementation);

    for (uint32_t i = 0; i < impl->capacity; i++)
    {
        HashNode* current = impl->buckets[i];

        while (current != nullptr)
        {
            HashNode* next = current->next;
            delete current;
            current = next;
        }
    }

    delete[] impl->buckets;
    delete impl;
}

bool HashMap::Put(uint64_t key, void* value)
{
    HashMapImpl* impl = static_cast<HashMapImpl*>(implementation);

    HashNode* existing = FindNode(impl, key);

    if (existing != nullptr)
    {
        existing->value = value;
        return true;
    }

    HashNode* newNode = new (std::nothrow) HashNode;

    if (newNode == nullptr)
        return false;

    if (impl->size >= impl->capacity)
        Grow(impl);

    uint32_t index = HashInteger(key, impl->capacity);

    newNode->key = key;
    newNode->value = value;
    newNode->next = impl->buckets[index];

    impl->buckets[index] = newNode;
    impl->size++;

    return true;
}

void* HashMap::Get(uint64_t key) const
{
    HashNode* node = FindNode(static_cast<HashMapImpl*>(implementation), key);

    return node != nullptr ? node->value : nullptr;
}

bool HashMap::Contains(uint64_t key) const
{
    return FindNode(static_cast<HashMapImpl*>(implementation), key) != nullptr;
}

bool HashMap::Remove(uint64_t key)
{
    HashMapImpl* impl = static_cast<HashMapImpl*>(implementation);

    uint32_t index = HashInteger(key, impl->capacity);

    HashNode* current = impl->buckets[index];
    HashNode* previous = nullptr;

    while (current != nullptr)
    {
        if (current->key == key)
        {
            if (previous == nullptr)
                impl->buckets[index] = current->next;
            else
                previous->next = current->next;

            delete current;
            impl->size--;

            return true;
        }

        previous = current;
        current = current->next;
    }

    return false;
}

uint32_t HashMap::Size() const
{
    return static_cast<HashMapImpl*>(implementation)->size;
}

// ==================== STRING HASH MAP ====================

struct StringHashNode
{
    char* key;
    void* value;
    StringHashNode* next;
};

struct StringHashMapImpl
{
    StringHashNode** buckets;
    uint32_t capacity;
    uint32_t size;
};

// djb2
static uint32_t HashString(const char* key, uint32_t capacity)
{
    uint32_t hash = 5381;

    while (*key != '\0')
    {
        hash = hash * 33 + static_cast<uint8_t>(*key);
        key++;
    }

    return hash % capacity;
}

static StringHashNode* FindStringNode(const StringHashMapImpl* impl, const char* key)
{
    StringHashNode* current = impl->buckets[HashString(key, impl->capacity)];

    while (current != nullptr && strcmp(current->key, key) != 0)
        current = current->next;

    return current;
}

// Same as Grow above, for string keys.
static void GrowStrings(StringHashMapImpl* impl)
{
    uint32_t newCapacity = impl->capacity * 2;
    StringHashNode** newBuckets = new (std::nothrow) StringHashNode*[newCapacity]();

    if (newBuckets == nullptr)
        return;

    for (uint32_t i = 0; i < impl->capacity; i++)
    {
        StringHashNode* current = impl->buckets[i];

        while (current != nullptr)
        {
            StringHashNode* next = current->next;
            uint32_t index = HashString(current->key, newCapacity);

            current->next = newBuckets[index];
            newBuckets[index] = current;

            current = next;
        }
    }

    delete[] impl->buckets;

    impl->buckets = newBuckets;
    impl->capacity = newCapacity;
}

StringHashMap::StringHashMap()
{
    StringHashMapImpl* impl = new StringHashMapImpl;

    impl->capacity = INITIAL_BUCKET_COUNT;
    impl->size = 0;
    impl->buckets = new StringHashNode*[impl->capacity]();

    implementation = impl;
}

StringHashMap::~StringHashMap()
{
    StringHashMapImpl* impl = static_cast<StringHashMapImpl*>(implementation);

    for (uint32_t i = 0; i < impl->capacity; i++)
    {
        StringHashNode* current = impl->buckets[i];

        while (current != nullptr)
        {
            StringHashNode* next = current->next;

            delete[] current->key;
            delete current;

            current = next;
        }
    }

    delete[] impl->buckets;
    delete impl;
}

bool StringHashMap::Put(const char* key, void* value)
{
    if (key == nullptr)
        return false;

    StringHashMapImpl* impl = static_cast<StringHashMapImpl*>(implementation);

    StringHashNode* existing = FindStringNode(impl, key);

    if (existing != nullptr)
    {
        existing->value = value;
        return true;
    }

    size_t length = strlen(key);
    char* keyCopy = new (std::nothrow) char[length + 1];

    if (keyCopy == nullptr)
        return false;

    memcpy(keyCopy, key, length + 1);

    StringHashNode* newNode = new (std::nothrow) StringHashNode;

    if (newNode == nullptr)
    {
        delete[] keyCopy;
        return false;
    }

    if (impl->size >= impl->capacity)
        GrowStrings(impl);

    uint32_t index = HashString(keyCopy, impl->capacity);

    newNode->key = keyCopy;
    newNode->value = value;
    newNode->next = impl->buckets[index];

    impl->buckets[index] = newNode;
    impl->size++;

    return true;
}

void* StringHashMap::Get(const char* key) const
{
    if (key == nullptr)
        return nullptr;

    StringHashNode* node = FindStringNode(static_cast<StringHashMapImpl*>(implementation), key);

    return node != nullptr ? node->value : nullptr;
}

bool StringHashMap::Contains(const char* key) const
{
    if (key == nullptr)
        return false;

    return FindStringNode(static_cast<StringHashMapImpl*>(implementation), key) != nullptr;
}

bool StringHashMap::Remove(const char* key)
{
    if (key == nullptr)
        return false;

    StringHashMapImpl* impl = static_cast<StringHashMapImpl*>(implementation);

    uint32_t index = HashString(key, impl->capacity);

    StringHashNode* current = impl->buckets[index];
    StringHashNode* previous = nullptr;

    while (current != nullptr)
    {
        if (strcmp(current->key, key) == 0)
        {
            if (previous == nullptr)
                impl->buckets[index] = current->next;
            else
                previous->next = current->next;

            delete[] current->key;
            delete current;

            impl->size--;

            return true;
        }

        previous = current;
        current = current->next;
    }

    return false;
}

uint32_t StringHashMap::Size() const
{
    return static_cast<StringHashMapImpl*>(implementation)->size;
}
