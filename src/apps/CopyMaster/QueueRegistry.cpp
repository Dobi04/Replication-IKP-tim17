#include "QueueRegistry.h"

#include "Common/QueueName.h"

#include <string.h>

QueueRegistry::QueueRegistry() : count(0)
{
    memset(entries, 0, sizeof(entries));
}

int32_t QueueRegistry::IndexOf(const char* name) const
{
    if (name == NULL)
    {
        return -1;
    }

    // Linear search: at most MAX_REGISTERED_QUEUES entries.
    for (uint32_t i = 0; i < count; ++i)
    {
        if (strcmp(entries[i].name, name) == 0)
        {
            return (int32_t)i;
        }
    }
    return -1;
}

bool QueueRegistry::Register(const char* name, uint16_t port, uint32_t processId)
{
    if (!IsValidQueueName(name) || port == 0)
    {
        return false;
    }

    int32_t index = IndexOf(name);
    if (index >= 0)
    {
        // Known queue (e.g. its process was restarted): update in place, never add a duplicate.
        entries[index].port = port;
        entries[index].processId = processId;
        return true;
    }
    if (count >= MAX_REGISTERED_QUEUES)
    {
        return false;
    }

    QueueRegistryEntry* entry = &entries[count];
    strcpy_s(entry->name, sizeof(entry->name), name);   // the registry keeps its own copy of the name
    entry->port = port;
    entry->processId = processId;
    ++count;
    return true;
}

const QueueRegistryEntry* QueueRegistry::Find(const char* name) const
{
    int32_t index = IndexOf(name);
    return index >= 0 ? &entries[index] : NULL;
}

uint32_t QueueRegistry::Size() const
{
    return count;
}

void QueueRegistry::Clear()
{
    memset(entries, 0, sizeof(entries));
    count = 0;
}
