#pragma once

#include <stdint.h>

/**
 * @brief Hash map with uint64_t keys and pointer values (separate chaining).
 *
 * Owns: its bucket array and nodes; the bucket array doubles when the map holds as many
 * entries as it has buckets.
 * Does not own: the values. The caller frees whatever the stored pointers point to.
 * Not thread-safe; the caller synchronizes access.
 */
class HashMap
{
public:
    /** @brief Construct an empty hash map with 16 buckets. */
    HashMap();
    /** @brief Free all buckets and nodes. Stored values are not freed. */
    ~HashMap();
    HashMap(const HashMap&) = delete;
    HashMap& operator=(const HashMap&) = delete;
    /** @brief Store a value under a key, replacing an existing value. Returns false if the allocation fails. */
    bool Put(uint64_t key, void* value);
    /** @brief Return the value stored under a key; nullptr when the key is missing. */
    void* Get(uint64_t key) const;
    /** @brief Remove a key. Returns false when the key is missing. The value is not freed. */
    bool Remove(uint64_t key);
    /** @brief Return true if the key exists. */
    bool Contains(uint64_t key) const;
    /** @brief Return the number of entries. */
    uint32_t Size() const;
private:
    void* implementation;
};

/**
 * @brief Hash map with null-terminated string keys and pointer values (separate chaining).
 *
 * Owns: its bucket array, nodes and a private copy of every key; the caller's key buffer
 * may be freed or changed right after Put.
 * Does not own: the values. The caller frees whatever the stored pointers point to.
 * Not thread-safe; the caller synchronizes access.
 */
class StringHashMap
{
public:
    /** @brief Construct an empty string-keyed hash map with 16 buckets. */
    StringHashMap();
    /** @brief Free all buckets, nodes and key copies. Stored values are not freed. */
    ~StringHashMap();
    StringHashMap(const StringHashMap&) = delete;
    StringHashMap& operator=(const StringHashMap&) = delete;
    /** @brief Store a value under a copy of the key. Returns false for a null key or if an allocation fails. */
    bool Put(const char* key, void* value);
    /** @brief Return the value stored under a key; nullptr when the key is missing or null. */
    void* Get(const char* key) const;
    /** @brief Remove a key and free its copy. Returns false when the key is missing or null. */
    bool Remove(const char* key);
    /** @brief Return true if the key exists. */
    bool Contains(const char* key) const;
    /** @brief Return the number of entries. */
    uint32_t Size() const;
private:
    void* implementation;
};
