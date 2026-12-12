#pragma once

#include <stdint.h>

#include "Common/Protocol.h"
#include "Common/Sync.h"
#include "Net/TcpConnection.h"

/** @brief Environment variable with the CopyMaster host; default is the local machine. */
#define COPY_HOST_ENV "REPLICATION_COPY_HOST"
/** @brief CopyMaster host used when COPY_HOST_ENV is not set. */
#define DEFAULT_COPY_HOST "127.0.0.1"

/**
 * @brief Direct TCP connection from Original-QueueProc to its pair Copy-QueueProc.
 *
 * Pairing (contract section 4, steps 5-7): connect to CopyMaster (COPY_HOST_ENV, COPY_MASTER_PORT),
 * send PAIR_HELLO with the queue name, read PAIR_HELLO_REPLY with the Copy-QueueProc port, then open
 * and keep a direct connection to that port on the same host. CopyMaster is only used for pairing.
 *
 * Threading: only the sender thread calls Pair and SendData; only the ACK thread calls WaitConnected
 * and ReadFrame. A send and a receive on one socket from two threads is safe in Winsock.
 * Step 3 pairs once: after the connection breaks it stays broken (reconnect is Step 4).
 */
class CopyLink
{
public:
    /** @brief Construct an unpaired link. */
    CopyLink();
    CopyLink(const CopyLink&) = delete;
    CopyLink& operator=(const CopyLink&) = delete;

    /**
     * @brief Pair with the Copy side for queueName and open the direct connection.
     * On success wakes the thread blocked in WaitConnected. Sender thread only.
     * @return false if CopyMaster cannot be reached, answers ERROR_MSG or a bad reply,
     *         or Copy-QueueProc cannot be reached; the caller may try again later.
     */
    bool Pair(const char* queueName);

    /** @brief Send one DATA frame with a full DataBody. Sender thread only. @return false on a send error. */
    bool SendData(const DataBody& body);

    /** @brief Wait until Pair has succeeded. @return false on timeout. ACK thread only. */
    bool WaitConnected(DWORD timeoutMs);

    /**
     * @brief Read one frame from Copy-QueueProc into caller-owned storage. ACK thread only.
     * @return false on a broken connection or an invalid frame (the stream is then out of sync).
     */
    bool ReadFrame(FrameHeader* header, uint8_t* body, uint32_t capacity);

    /** @brief Mark the connection as broken; the sender stops sending (no reconnect in Step 3). */
    void MarkBroken();
    /** @brief Return true after MarkBroken. */
    bool IsBroken() const;

private:
    TcpConnection connection_;
    Event connected_;          // manual reset: set once Pair succeeded
    volatile LONG broken_;     // 0 or 1, changed with InterlockedExchange
};
