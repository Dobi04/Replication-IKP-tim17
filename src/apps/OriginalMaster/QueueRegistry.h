#pragma once

#include <stdint.h>
#include "Common/Constants.h"
#include "ProcessLauncher.h"

/** @brief Maximum number of queues one master tracks (fixed table, no STL). */
#define MAX_REGISTERED_QUEUES 64

/** @brief Entry linking a queue name to its running queue process. */
struct QueueRegistryEntry
{
    char name[QUEUE_NAME_MAX];
    LaunchedProcess process;   // both handles are owned by the registry
};

/**
 * @brief Registry of named queues and their processes.
 * Not thread-safe: OriginalMaster serializes every access with its own lock.
 * The registry owns its entries; pointers returned by Find and At stay valid until Clear().
 *
 * Handle ownership: a successful Register takes over both handles of the process. They are closed when the entry
 * is replaced by another process of the same queue, by Clear and by the destructor. If Register fails, the
 * caller still owns them.
 */
class QueueRegistry
{
public:
    /** @brief Construct an empty registry. */
    QueueRegistry();
    /** @brief Close all handles (Clear). */
    ~QueueRegistry();
    QueueRegistry(const QueueRegistry&) = delete;
    QueueRegistry& operator=(const QueueRegistry&) = delete;

    /**
     * @brief Add a queue, or replace its process if the name is already registered (the old process has exited).
     * @return false for an invalid name, port 0, a missing process handle, or a full registry (new name).
     */
    bool Register(const char* name, const LaunchedProcess& process);
    /** @brief Find a queue by name; returns NULL if it is not registered or name is NULL. */
    const QueueRegistryEntry* Find(const char* name) const;
    /** @brief Return the entry at index (0 to Size() - 1), or NULL. */
    const QueueRegistryEntry* At(uint32_t index) const;
    /** @brief Return true if the entry's process is still running. Does not wait. */
    static bool IsAlive(const QueueRegistryEntry* entry);
    /** @brief Return the number of registered queues. */
    uint32_t Size() const;
    /** @brief Remove all entries and close their handles. Does not stop the processes. */
    void Clear();

private:
    /** @brief Return the index of name, or -1 if it is not registered. */
    int32_t IndexOf(const char* name) const;
    /** @brief Close both handles of a process. */
    static void CloseHandles(LaunchedProcess* process);

    QueueRegistryEntry entries[MAX_REGISTERED_QUEUES];
    uint32_t count;
};
