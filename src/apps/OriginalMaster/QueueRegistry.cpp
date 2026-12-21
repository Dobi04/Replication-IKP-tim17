#include "QueueRegistry.h"

#include "Common/QueueName.h"

#include <stdio.h>
#include <string.h>

QueueRegistry::QueueRegistry() : count(0)
{
    memset(entries, 0, sizeof(entries));
}

QueueRegistry::~QueueRegistry()
{
    Clear();
}

void QueueRegistry::CloseHandles(LaunchedProcess* process)
{
    if ((process->process != NULL && !CloseHandle(process->process)) ||
        (process->stopEvent != NULL && !CloseHandle(process->stopEvent)))
    {
        printf("[QueueRegistry] CloseHandle failed: %lu\n", GetLastError());
    }
    process->process = NULL;
    process->stopEvent = NULL;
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

bool QueueRegistry::Register(const char* name, const LaunchedProcess& process)
{
    if (!IsValidQueueName(name) || process.port == 0 || process.process == NULL)
    {
        return false;
    }

    int32_t index = IndexOf(name);
    if (index >= 0)
    {
        // Known queue (e.g. its process was restarted): update in place, never add a duplicate.
        CloseHandles(&entries[index].process);
        entries[index].process = process;
        return true;
    }
    if (count >= MAX_REGISTERED_QUEUES)
    {
        return false;
    }

    QueueRegistryEntry* entry = &entries[count];
    strcpy_s(entry->name, sizeof(entry->name), name);   // the registry keeps its own copy of the name
    entry->process = process;
    ++count;
    return true;
}

const QueueRegistryEntry* QueueRegistry::Find(const char* name) const
{
    int32_t index = IndexOf(name);
    return index >= 0 ? &entries[index] : NULL;
}

const QueueRegistryEntry* QueueRegistry::At(uint32_t index) const
{
    return index < count ? &entries[index] : NULL;
}

bool QueueRegistry::IsAlive(const QueueRegistryEntry* entry)
{
    // A process handle is signaled once the process has exited.
    return entry != NULL && WaitForSingleObject(entry->process.process, 0) == WAIT_TIMEOUT;
}

uint32_t QueueRegistry::Size() const
{
    return count;
}

void QueueRegistry::Clear()
{
    for (uint32_t i = 0; i < count; ++i)
    {
        CloseHandles(&entries[i].process);
    }
    memset(entries, 0, sizeof(entries));
    count = 0;
}
