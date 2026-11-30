#pragma once

#include "../../lib/Common/Protocol.h"

// Temporary implementation for Step 0.
// In Step 3, replace it with a FIFO queue and messageId map protected through Sync.h.
// Step 4 must exceed the 64-entry capacity to restore unacknowledged messages from LocalLog after restart.

/** @brief Queue of messages awaiting acknowledgement. */
class PendingQueue
{
public:
    PendingQueue();
    PendingQueue(const PendingQueue&) = delete;
    PendingQueue& operator=(const PendingQueue&) = delete;

    /** @brief Add a copied DataBody to the pending queue. */
    bool Add(const DataBody& body);
    /** @brief Get a pending entry by index. */
    bool Get(uint32_t index, DataBody* outBody) const;
    /** @brief Remove a message ID after acknowledgement. */
    bool Remove(uint64_t messageId);
    /** @brief Return the number of pending messages. */
    uint32_t Size() const;

private:
    /**
     * Fixed-capacity storage owned by PendingQueue.
     * DataBody is copied by value; no void* ownership is introduced.
     */
    struct PendingEntry
    {
        DataBody body;
        bool occupied;
    };

    PendingEntry entries_[64];
    uint32_t count_;

};