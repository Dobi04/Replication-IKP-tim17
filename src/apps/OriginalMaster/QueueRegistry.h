#pragma once

#include <stdint.h>
#include "Common/Constants.h"

/** @brief Maximum number of queues one master tracks (fixed table, no STL). */
#define MAX_REGISTERED_QUEUES 64

/** @brief Entry linking a queue name to its running queue process. */
struct QueueRegistryEntry
{
    char name[QUEUE_NAME_MAX];
    uint16_t port;
    uint32_t processId;
};

/**
 * @brief Registry of named queues and their processes.
 * Not thread-safe: OriginalMaster serializes every access with its own lock.
 * The registry owns its entries; pointers returned by Find stay valid until Clear().
 */
class QueueRegistry
{
public:
    /** @brief Construct an empty registry. */
    QueueRegistry();
    QueueRegistry(const QueueRegistry&) = delete;
    QueueRegistry& operator=(const QueueRegistry&) = delete;

    /**
     * @brief Add a queue, or update port and processId if the name is already registered.
     * @return false for an invalid name, port 0, or a full registry (when the name is new).
     */
    bool Register(const char* name, uint16_t port, uint32_t processId);
    /** @brief Find a queue by name; returns NULL if it is not registered or name is NULL. */
    const QueueRegistryEntry* Find(const char* name) const;
    /** @brief Return the number of registered queues. */
    uint32_t Size() const;
    /** @brief Remove all entries. */
    void Clear();

private:
    /** @brief Return the index of name, or -1 if it is not registered. */
    int32_t IndexOf(const char* name) const;

    QueueRegistryEntry entries[MAX_REGISTERED_QUEUES];
    uint32_t count;
};
