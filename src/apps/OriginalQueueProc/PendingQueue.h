#pragma once

#include <stdint.h>

#include "Common/Protocol.h"
#include "Common/Sync.h"

class LocalLog;

/**
 * @brief Number of slots in the pending queue. Bounded on purpose (no unbounded memory buffer):
 * when it is full, device workers wait until the Copy acknowledges older messages.
 */
#define PENDING_QUEUE_CAPACITY 1024

/**
 * @brief Thread-safe queue of messages that are waiting for an ACK from the Copy, in messageId order.
 *
 * Each entry is a full copy of the DataBody (by value), so a message can always be sent again.
 * An entry is either UNSENT (must still be sent on the current connection) or IN_FLIGHT (sent,
 * waiting for its ACK). The sender takes the oldest UNSENT entry while fewer than the window size
 * are IN_FLIGHT; an ACK removes exactly its entry, in any order; after a broken connection every
 * IN_FLIGHT entry becomes UNSENT again, so all unacknowledged messages are resent in ID order.
 *
 * Layout: a fixed ring. The entries from the head are in ascending messageId order; an
 * acknowledged entry stays as a hole until the head passes it. All entries in front of the send
 * cursor are IN_FLIGHT or holes, all entries from the cursor on are UNSENT or holes, so the next
 * message to send is found without searching the whole ring.
 *
 * messageId lookup (Remove, Contains) is a linear scan from the head that stops at the first larger
 * ID. ACKs are for IN_FLIGHT messages, which are always the oldest ones, so the scan normally ends
 * within the window (64) plus the holes in front of it, and never touches more than the 1024 slots.
 * A computed index (ID - head ID) would not work after a restart, because the recovered pending IDs
 * can have gaps (acknowledged messages between them).
 *
 * Enqueue assigns the messageId and, if a LocalLog is attached, writes the durable DATA record
 * before the message becomes visible to the sender. Producers are serialized by their own lock,
 * so IDs, log records and queue order always agree, while the flush does not block the sender or
 * the ACK thread (they only take the short queue lock).
 */
class PendingQueue
{
public:
    /** @brief Construct an empty queue; the first assigned messageId is 1. */
    PendingQueue();
    PendingQueue(const PendingQueue&) = delete;
    PendingQueue& operator=(const PendingQueue&) = delete;

    /**
     * @brief Attach the durable log that Enqueue writes to (call before any Enqueue). NULL: no log
     * (unit tests). The log is not owned and must outlive the queue.
     */
    void AttachLog(LocalLog* log);

    /**
     * @brief Put recovered pending messages back (after a restart), with their original IDs, as UNSENT.
     * Only allowed on a queue that has never been used. No log records are written (they exist).
     * @param bodies Messages in strictly increasing messageId order; copied.
     * @param nextMessageId The ID the next Enqueue assigns; must be larger than every restored ID.
     * @return false if the queue was used, count exceeds the capacity, the IDs are not increasing
     *         or nextMessageId is too small; nothing is changed then.
     */
    bool Restore(const DataBody* bodies, uint32_t count, uint64_t nextMessageId);

    /**
     * @brief Make the next Enqueue assign at least nextMessageId (after the integrity update).
     * The next ID never goes down: a smaller value changes nothing.
     * @return the messageId the next Enqueue assigns.
     */
    uint64_t RaiseNextMessageId(uint64_t nextMessageId);

    /**
     * @brief Copy body into the queue as UNSENT and assign it the next messageId (the incoming ID is ignored).
     * Waits while the queue is full (backpressure). With a log attached, the DATA record is appended and
     * flushed before the message is queued.
     * @param body Measurement to store; copied, the caller keeps ownership.
     * @param timeoutMs Maximum wait for a free slot (INFINITE to wait without limit). It does not bound
     *        the wait for another producer that is writing its log record.
     * @param assignedId Receives the assigned messageId (may be NULL).
     * @return false if no slot became free in time or before StopProducers, or the log append failed;
     *         nothing is queued then and the ID is not used.
     */
    bool Enqueue(const DataBody& body, DWORD timeoutMs, uint64_t* assignedId);

    /**
     * @brief Shutdown: from now on Enqueue does not wait for a free slot, and waiting calls return false.
     * An Enqueue that finds a free slot still stores its message.
     * @return false if the event cannot be set.
     */
    bool StopProducers();

    /**
     * @brief Take the oldest UNSENT message for sending, if fewer than maxInFlight are IN_FLIGHT.
     * The entry becomes IN_FLIGHT (with the current tick as its send time) and stays in the queue.
     * @return false if nothing is UNSENT, the window is full, or outBody is NULL. Does not wait.
     */
    bool TakeNextUnsent(DataBody* outBody, uint32_t maxInFlight);

    /**
     * @brief Report the oldest IN_FLIGHT message (lowest ID) and when it was taken for sending.
     * @return false if no message is IN_FLIGHT.
     */
    bool OldestInFlight(uint64_t* messageId, ULONGLONG* sentTick) const;

    /**
     * @brief Make every IN_FLIGHT message UNSENT again (the connection broke before their ACKs).
     * @return the number of messages that will be resent.
     */
    uint32_t ResetInFlight();

    /**
     * @brief Remove the message with this ID after its ACK (UNSENT or IN_FLIGHT).
     * @return true if it was pending; false for an unknown or already removed ID.
     */
    bool Remove(uint64_t messageId);

    /** @brief Return true if a message with this ID is still waiting for its ACK. */
    bool Contains(uint64_t messageId) const;

    /** @brief Return the number of messages waiting for an ACK (UNSENT + IN_FLIGHT). */
    uint32_t Size() const;
    /** @brief Return the number of IN_FLIGHT messages. */
    uint32_t InFlightCount() const;
    /** @brief Return the messageId the next Enqueue assigns. */
    uint64_t NextMessageId() const;

private:
    /** @brief State of one ring slot. */
    enum EntryState : uint8_t
    {
        ENTRY_HOLE,        // acknowledged (or never used); freed once the head passes it
        ENTRY_UNSENT,
        ENTRY_IN_FLIGHT
    };

    /** @brief One ring slot. */
    struct PendingEntry
    {
        DataBody body;
        ULONGLONG sentTick;   // GetTickCount64 when it became IN_FLIGHT
        EntryState state;
    };

    /** @brief Return the ring index of a pending messageId, or -1. Caller holds lock_. */
    int32_t IndexOf(uint64_t messageId) const;
    /** @brief Update notFull_ to match the current state. Caller holds lock_. */
    void UpdateEvents();

    PendingEntry entries_[PENDING_QUEUE_CAPACITY];
    uint32_t head_;            // ring index of the oldest used slot (never a hole while usedSlots_ > 0)
    uint32_t usedSlots_;       // slots from head_ on, including holes left by removed messages
    uint32_t cursor_;          // slots from head_ before the send cursor (IN_FLIGHT or holes)
    uint32_t pendingCount_;    // UNSENT + IN_FLIGHT
    uint32_t inFlightCount_;
    uint64_t nextMessageId_;   // written only under producerLock_ and lock_
    LocalLog* log_;
    mutable CriticalSection lock_;     // protects all fields above; held only briefly
    CriticalSection producerLock_;     // serializes Enqueue: ID, log record and queue order agree
    Event notFull_;            // manual reset: set while usedSlots_ < PENDING_QUEUE_CAPACITY
    Event producersStopped_;   // manual reset: set by StopProducers, never reset
};
