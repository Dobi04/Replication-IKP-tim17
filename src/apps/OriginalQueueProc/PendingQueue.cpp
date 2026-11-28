#include "PendingQueue.h"

#include <string.h>

PendingQueue::PendingQueue()
    : count_(0)
{
    for (uint32_t i = 0; i < 64; ++i)
    {
        entries_[i].occupied = false;
        memset(&entries_[i].body, 0, sizeof(entries_[i].body));
    }
}

bool PendingQueue::Add(const DataBody& body)
{
    if (count_ >= 64)
    {
        return false;
    }

    for (uint32_t i = 0; i < 64; ++i)
    {
        if (entries_[i].occupied)
        {
            if (entries_[i].body.messageId == body.messageId)
            {
                return false;
            }
        }
    }

    for (uint32_t i = 0; i < 64; ++i)
    {
        if (!entries_[i].occupied)
        {
            entries_[i].body = body;
            entries_[i].occupied = true;
            ++count_;
            return true;
        }
    }

    return false;
}

bool PendingQueue::Get(uint32_t index, DataBody* outBody) const
{
    if (outBody == NULL)
    {
        return false;
    }

    uint32_t currentIndex = 0;
    for (uint32_t i = 0; i < 64; ++i)
    {
        if (entries_[i].occupied)
        {
            if (currentIndex == index)
            {
                *outBody = entries_[i].body;
                return true;
            }
            ++currentIndex;
        }
    }

    return false;
}

bool PendingQueue::Remove(uint64_t messageId)
{
    for (uint32_t i = 0; i < 64; ++i)
    {
        if (entries_[i].occupied && entries_[i].body.messageId == messageId)
        {
            entries_[i].occupied = false;
            memset(&entries_[i].body, 0, sizeof(entries_[i].body));
            --count_;
            return true;
        }
    }

    return false;
}

uint32_t PendingQueue::Size() const
{
    return count_;
}