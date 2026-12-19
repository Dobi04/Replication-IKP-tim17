#pragma once

#include <stdint.h>

#include "Common/Protocol.h"
#include "Common/Sync.h"

/** @brief Extension of the staging file: "<data folder>\<queue>.integrity", next to the LocalLog. */
#define STAGING_FILE_EXTENSION L".integrity"
/** @brief Capacity (in wide characters) of the staging file path. */
#define STAGING_PATH_CAPACITY 1024
/** @brief Largest valid RESPONSE body: the header and a full packet of records. */
#define RESPONSE_BODY_MAX (RESPONSE_HEADER_SIZE + INTEGRITY_PACKET_MAX_RECORDS * DATA_BODY_SIZE)

/**
 * @brief Validate a RESPONSE body (contract section 7): count <= INTEGRITY_PACKET_MAX_RECORDS, isLast 0 or 1,
 * and a length of exactly RESPONSE_HEADER_SIZE + count * DATA_BODY_SIZE.
 * @param header Receives the packet header on success.
 * @return false if the packet is invalid; the connection must then be treated as broken.
 */
bool ParseResponsePacket(const uint8_t* body, uint32_t length, ResponseHeader* header);

/** @brief Result of a finished integrity update. */
struct IntegrityResult
{
    uint64_t maxIdCopy;    // highest messageId stored by the Copy, 0 if it is empty
    uint32_t packets;
    uint64_t records;
    uint32_t durationMs;   // from Begin until the last packet was written to the staging file
};

/**
 * @brief Integrity update at the start of Original-QueueProc (contract section 7).
 *
 * One attempt: the sender calls Begin and sends GET_MESSAGES; the ACK thread passes every RESPONSE to
 * ProcessPacket, strictly in the order received; after the packet with isLast the sender reads the result,
 * raises the next messageId and calls MarkSynchronized. If the link breaks first, the sender calls Abort
 * and starts again with Begin on the next connection.
 *
 * Staging file: the 24 B DataBody records exactly as received (big-endian, no header, no CRC), in arrival
 * order. Each Begin truncates it, and it is written packet by packet, so memory use does not depend on the
 * number of stored messages. It is NOT a source of truth: it is not flushed and never read back by
 * Original-QueueProc; the Copy's log and the LocalLog are the sources of truth.
 *
 * Thread-safe: one internal lock; the synchronized flag is read without it.
 */
class IntegrityUpdate
{
public:
    /** @brief Construct an unsynchronized update without a staging path. */
    IntegrityUpdate();
    /** @brief Close the staging file if it is open. */
    ~IntegrityUpdate();
    IntegrityUpdate(const IntegrityUpdate&) = delete;
    IntegrityUpdate& operator=(const IntegrityUpdate&) = delete;

    /** @brief Set the staging file path (copied). Call once, before Begin. @return false if it does not fit. */
    bool SetStagingPath(const wchar_t* path);

    /**
     * @brief Start an attempt from the beginning: truncate the staging file and reset the counters.
     * @return false if an attempt was not ended by Abort, the queue is already synchronized, or the file
     *         cannot be created.
     */
    bool Begin();
    /** @brief Return true between Begin and the last packet (or Abort): RESPONSE belongs to this update. */
    bool IsRunning() const;
    /**
     * @brief Process one RESPONSE body: validate it, append its records to the staging file, update maxIdCopy.
     * The packet with isLast ends the attempt.
     * @return false if no attempt is running, the packet is invalid, a messageId is 0 or the maximum value
     *         (no next ID would exist), or the file cannot be written; the link must then be broken.
     */
    bool ProcessPacket(const uint8_t* body, uint32_t length);
    /** @brief Return true once the last packet was processed; copies the result (may be NULL). */
    bool IsComplete(IntegrityResult* result) const;
    /** @brief Tick (GetTickCount64) of Begin or of the last processed packet, for the RESPONSE timeout. */
    ULONGLONG LastActivityTick() const;
    /** @brief Drop an attempt that did not lead to MarkSynchronized. No effect once synchronized. */
    void Abort();

    /** @brief Mark the queue synchronized, after the next messageId was raised. Never undone. */
    void MarkSynchronized();
    /** @brief Return true if devices may be served (CONNECT_REPLY instead of BUSY). Any thread. */
    bool IsSynchronized() const;

private:
    enum AttemptState { ATTEMPT_NONE, ATTEMPT_RUNNING, ATTEMPT_COMPLETE };

    /** @brief Close the staging file. Caller holds lock_. @return false if CloseHandle fails. */
    bool CloseFileLocked();

    wchar_t path_[STAGING_PATH_CAPACITY];
    HANDLE file_;
    AttemptState state_;
    IntegrityResult result_;
    LONGLONG startCounter_;        // QueryPerformanceCounter at Begin
    ULONGLONG lastActivity_;
    volatile LONG synchronized_;   // 0 or 1, changed with InterlockedExchange
    mutable CriticalSection lock_; // protects everything above except synchronized_
};
