#include "PendingQueue.h"

#include <string.h>

PendingQueue::PendingQueue()
    : head_(0),
      usedSlots_(0),
      pendingCount_(0),
      nextMessageId_(1),   // Step 3: IDs start at 1 per process start; Step 5 restores max(copy, local) + 1
      notEmpty_(true, false),
      notFull_(true, true)
{
    memset(entries_, 0, sizeof(entries_));
}

void PendingQueue::UpdateEvents()
{
    // Both events are manual-reset and only changed under lock_, so a waiter that wakes up
    // always re-checks the real state under the lock.
    if (pendingCount_ > 0)
    {
        notEmpty_.Set();
    }
    else
    {
        notEmpty_.Reset();
    }

    if (usedSlots_ < PENDING_QUEUE_CAPACITY)
    {
        notFull_.Set();
    }
    else
    {
        notFull_.Reset();
    }
}

bool PendingQueue::Enqueue(const DataBody& body, DWORD timeoutMs, uint64_t* assignedId)
{
    for (;;)
    {
        {
            ScopedLock<CriticalSection> guard(lock_);
            if (usedSlots_ < PENDING_QUEUE_CAPACITY)
            {
                uint32_t index = (head_ + usedSlots_) % PENDING_QUEUE_CAPACITY;
                entries_[index].body = body;
                entries_[index].body.messageId = nextMessageId_;   // the device's ID is never trusted
                entries_[index].pending = true;
                if (assignedId != NULL)
                {
                    *assignedId = nextMessageId_;
                }
                ++nextMessageId_;
                ++usedSlots_;
                ++pendingCount_;
                UpdateEvents();
                return true;
            }
        }

        // Full: wait outside the lock until the ACK thread frees a slot.
        if (notFull_.Wait(timeoutMs) != WAIT_OBJECT_0)
        {
            return false;   // timeout (or a failed wait)
        }
    }
}

bool PendingQueue::WaitOldest(DataBody* outBody, DWORD timeoutMs)
{
    if (outBody == NULL)
    {
        return false;
    }

    for (;;)
    {
        {
            ScopedLock<CriticalSection> guard(lock_);
            if (pendingCount_ > 0)
            {
                // Remove() always moves head_ past removed entries, so head_ is the oldest pending one.
                *outBody = entries_[head_].body;
                return true;
            }
        }

        if (notEmpty_.Wait(timeoutMs) != WAIT_OBJECT_0)
        {
            return false;
        }
    }
}

int32_t PendingQueue::IndexOf(uint64_t messageId) const
{
    for (uint32_t i = 0; i < usedSlots_; ++i)
    {
        uint32_t index = (head_ + i) % PENDING_QUEUE_CAPACITY;
        if (entries_[index].pending && entries_[index].body.messageId == messageId)
        {
            return (int32_t)index;
        }
    }
    return -1;
}

bool PendingQueue::Remove(uint64_t messageId)
{
    ScopedLock<CriticalSection> guard(lock_);
    int32_t index = IndexOf(messageId);
    if (index < 0)
    {
        return false;   // unknown ID or a second ACK for the same message
    }

    entries_[index].pending = false;
    --pendingCount_;

    // Free the slots at the front; a hole in the middle is freed once the head reaches it.
    while (usedSlots_ > 0 && !entries_[head_].pending)
    {
        head_ = (head_ + 1) % PENDING_QUEUE_CAPACITY;
        --usedSlots_;
    }
    UpdateEvents();
    return true;
}

bool PendingQueue::Contains(uint64_t messageId) const
{
    ScopedLock<CriticalSection> guard(lock_);
    return IndexOf(messageId) >= 0;
}

uint32_t PendingQueue::Size() const
{
    ScopedLock<CriticalSection> guard(lock_);
    return pendingCount_;
}
