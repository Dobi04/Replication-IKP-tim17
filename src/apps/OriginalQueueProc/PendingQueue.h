#pragma once

#include <stdint.h>

#include "Common/Protocol.h"
#include "Common/Sync.h"

/**
 * @brief Number of slots in the pending queue. Bounded on purpose (no unbounded memory buffer):
 * when it is full, device workers wait until the Copy acknowledges older messages.
 */
#define PENDING_QUEUE_CAPACITY 1024

/**
 * @brief Thread-safe FIFO of messages that are waiting for an ACK from the Copy.
 *
 * Each entry is a full copy of the DataBody (by value), so a message can always be sent again.
 * Enqueue assigns the messageId under the same lock that orders the queue, so IDs increase in
 * queue order. A message leaves the queue only through Remove, i.e. when its ACK arrives.
 * All methods may be called from any thread.
 *
 * Step 3 keeps entries in a fixed ring and finds a messageId by a linear scan; with a send window
 * of 64 (Step 4) the lookup can move to a hash map.
 */
class PendingQueue
{
public:
    /** @brief Construct an empty queue; the first assigned messageId is 1. */
    PendingQueue();
    PendingQueue(const PendingQueue&) = delete;
    PendingQueue& operator=(const PendingQueue&) = delete;

    /**
     * @brief Copy body into the queue and assign it the next messageId (the incoming ID is ignored).
     * Waits while the queue is full (backpressure).
     * @param body Measurement to store; copied, the caller keeps ownership.
     * @param timeoutMs Maximum wait for a free slot (INFINITE to wait without limit).
     * @param assignedId Receives the assigned messageId (may be NULL).
     * @return false if no slot became free in time; nothing is stored and no ID is used then.
     */
    bool Enqueue(const DataBody& body, DWORD timeoutMs, uint64_t* assignedId);

    /**
     * @brief Copy the oldest unacknowledged message into outBody without removing it.
     * Waits while the queue is empty.
     * @return false on timeout or if outBody is NULL.
     */
    bool WaitOldest(DataBody* outBody, DWORD timeoutMs);

    /**
     * @brief Remove the message with this ID after its ACK.
     * @return true if it was pending; false for an unknown or already removed ID.
     */
    bool Remove(uint64_t messageId);

    /** @brief Return true if a message with this ID is still waiting for its ACK. */
    bool Contains(uint64_t messageId) const;

    /** @brief Return the number of messages waiting for an ACK. */
    uint32_t Size() const;

private:
    /** @brief One ring slot; a removed message stays as a hole until the head passes it. */
    struct PendingEntry
    {
        DataBody body;
        bool pending;
    };

    /** @brief Return the ring index of a pending messageId, or -1. Caller holds lock_. */
    int32_t IndexOf(uint64_t messageId) const;
    /** @brief Update notEmpty_/notFull_ to match the current state. Caller holds lock_. */
    void UpdateEvents();

    PendingEntry entries_[PENDING_QUEUE_CAPACITY];
    uint32_t head_;            // ring index of the oldest used slot
    uint32_t usedSlots_;       // slots from head_ on, including holes left by removed messages
    uint32_t pendingCount_;    // messages still waiting for an ACK
    uint64_t nextMessageId_;
    mutable CriticalSection lock_;
    Event notEmpty_;           // manual reset: set while pendingCount_ > 0
    Event notFull_;            // manual reset: set while usedSlots_ < PENDING_QUEUE_CAPACITY
};
