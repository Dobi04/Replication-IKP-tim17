#include "PendingQueue.h"

#include "LocalLog.h"

#include <string.h>

PendingQueue::PendingQueue()
    : head_(0),
      usedSlots_(0),
      cursor_(0),
      pendingCount_(0),
      inFlightCount_(0),
      nextMessageId_(1),   // raised by Restore (LocalLog) and RaiseNextMessageId (Copy)
      log_(NULL),
      notFull_(true, true),
      producersStopped_(true, false)
{
    memset(entries_, 0, sizeof(entries_));
}

void PendingQueue::AttachLog(LocalLog* log)
{
    ScopedLock<CriticalSection> guard(lock_);
    log_ = log;
}

void PendingQueue::UpdateEvents()
{
    // Manual-reset and only changed under lock_, so a waiter that wakes up re-checks under the lock.
    if (usedSlots_ < PENDING_QUEUE_CAPACITY)
    {
        notFull_.Set();
    }
    else
    {
        notFull_.Reset();
    }
}

bool PendingQueue::Restore(const DataBody* bodies, uint32_t count, uint64_t nextMessageId)
{
    if (count > PENDING_QUEUE_CAPACITY || (count > 0 && bodies == NULL))
    {
        return false;
    }
    uint64_t previous = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        if (bodies[i].messageId <= previous)
        {
            return false;   // not strictly increasing (0 is never a valid ID)
        }
        previous = bodies[i].messageId;
    }
    if (nextMessageId <= previous)
    {
        return false;
    }

    ScopedLock<CriticalSection> producers(producerLock_);
    ScopedLock<CriticalSection> guard(lock_);
    if (usedSlots_ != 0 || nextMessageId_ != 1)
    {
        return false;   // only on a fresh queue
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        entries_[i].body = bodies[i];
        entries_[i].sentTick = 0;
        entries_[i].state = ENTRY_UNSENT;
    }
    head_ = 0;
    usedSlots_ = count;
    cursor_ = 0;
    pendingCount_ = count;
    inFlightCount_ = 0;
    nextMessageId_ = nextMessageId;
    UpdateEvents();
    return true;
}

uint64_t PendingQueue::RaiseNextMessageId(uint64_t nextMessageId)
{
    ScopedLock<CriticalSection> producers(producerLock_);
    ScopedLock<CriticalSection> guard(lock_);
    if (nextMessageId > nextMessageId_)
    {
        nextMessageId_ = nextMessageId;
    }
    return nextMessageId_;
}

bool PendingQueue::Enqueue(const DataBody& body, DWORD timeoutMs, uint64_t* assignedId)
{
    // One producer at a time: it reserves a slot, writes its log record and queues the message,
    // so the log holds DATA records in ID order and a logged message always has a slot.
    ScopedLock<CriticalSection> producers(producerLock_);

    DataBody stored = body;
    LocalLog* log = NULL;
    for (;;)
    {
        {
            ScopedLock<CriticalSection> guard(lock_);
            if (usedSlots_ < PENDING_QUEUE_CAPACITY)
            {
                stored.messageId = nextMessageId_;   // the device's ID is never trusted
                log = log_;
                break;
            }
        }
        // Full: wait outside lock_ until the ACK thread frees a slot. Only the producer holding
        // producerLock_ adds entries, so a slot freed now stays free.
        // notFull_ comes first: at shutdown a message that still fits is stored.
        HANDLE handles[2] = { notFull_.Handle(), producersStopped_.Handle() };
        if (WaitForMultipleObjects(2, handles, FALSE, timeoutMs) != WAIT_OBJECT_0)
        {
            return false;   // timeout, shutdown (or a failed wait)
        }
    }

    // The durable DATA record comes before the message is visible to the sender (contract 8).
    // The flush runs outside lock_, so the sender and the ACK thread are not blocked by it.
    if (log != NULL && !log->AppendData(stored))
    {
        return false;   // not queued; the ID is not used
    }

    ScopedLock<CriticalSection> guard(lock_);
    uint32_t index = (head_ + usedSlots_) % PENDING_QUEUE_CAPACITY;
    entries_[index].body = stored;
    entries_[index].sentTick = 0;
    entries_[index].state = ENTRY_UNSENT;
    ++usedSlots_;
    ++pendingCount_;
    ++nextMessageId_;
    UpdateEvents();
    if (assignedId != NULL)
    {
        *assignedId = stored.messageId;
    }
    return true;
}

bool PendingQueue::StopProducers()
{
    return producersStopped_.Set();
}

bool PendingQueue::TakeNextUnsent(DataBody* outBody, uint32_t maxInFlight)
{
    if (outBody == NULL)
    {
        return false;
    }

    ScopedLock<CriticalSection> guard(lock_);
    if (inFlightCount_ >= maxInFlight)
    {
        return false;   // window full
    }
    // Entries from the cursor on are UNSENT or holes; skip the holes.
    while (cursor_ < usedSlots_)
    {
        PendingEntry& entry = entries_[(head_ + cursor_) % PENDING_QUEUE_CAPACITY];
        ++cursor_;
        if (entry.state == ENTRY_UNSENT)
        {
            entry.state = ENTRY_IN_FLIGHT;
            entry.sentTick = GetTickCount64();
            ++inFlightCount_;
            *outBody = entry.body;
            return true;
        }
    }
    return false;   // nothing left to send
}

bool PendingQueue::OldestInFlight(uint64_t* messageId, ULONGLONG* sentTick) const
{
    ScopedLock<CriticalSection> guard(lock_);
    if (inFlightCount_ == 0)
    {
        return false;
    }
    // The head is never a hole; IN_FLIGHT entries are in front of all UNSENT ones, so the head is the
    // oldest IN_FLIGHT message whenever one exists.
    const PendingEntry& entry = entries_[head_];
    if (messageId != NULL)
    {
        *messageId = entry.body.messageId;
    }
    if (sentTick != NULL)
    {
        *sentTick = entry.sentTick;
    }
    return true;
}

uint32_t PendingQueue::ResetInFlight()
{
    ScopedLock<CriticalSection> guard(lock_);
    uint32_t reset = 0;
    for (uint32_t i = 0; i < cursor_; ++i)
    {
        PendingEntry& entry = entries_[(head_ + i) % PENDING_QUEUE_CAPACITY];
        if (entry.state == ENTRY_IN_FLIGHT)
        {
            entry.state = ENTRY_UNSENT;
            ++reset;
        }
    }
    cursor_ = 0;
    inFlightCount_ = 0;
    return reset;
}

int32_t PendingQueue::IndexOf(uint64_t messageId) const
{
    for (uint32_t i = 0; i < usedSlots_; ++i)
    {
        uint32_t index = (head_ + i) % PENDING_QUEUE_CAPACITY;
        const PendingEntry& entry = entries_[index];
        if (entry.state == ENTRY_HOLE)
        {
            continue;
        }
        if (entry.body.messageId == messageId)
        {
            return (int32_t)index;
        }
        if (entry.body.messageId > messageId)
        {
            return -1;   // IDs ascend from the head: it is not in the queue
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

    if (entries_[index].state == ENTRY_IN_FLIGHT)
    {
        --inFlightCount_;
    }
    entries_[index].state = ENTRY_HOLE;
    --pendingCount_;

    // Free the holes at the front; a hole in the middle is freed once the head reaches it.
    while (usedSlots_ > 0 && entries_[head_].state == ENTRY_HOLE)
    {
        head_ = (head_ + 1) % PENDING_QUEUE_CAPACITY;
        --usedSlots_;
        if (cursor_ > 0)
        {
            --cursor_;   // a freed slot in front of the cursor
        }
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

uint32_t PendingQueue::InFlightCount() const
{
    ScopedLock<CriticalSection> guard(lock_);
    return inFlightCount_;
}

uint64_t PendingQueue::NextMessageId() const
{
    ScopedLock<CriticalSection> guard(lock_);
    return nextMessageId_;
}
