#pragma once

#include <stdint.h>

#include "Common/Protocol.h"
#include "Common/Sync.h"
#include "Net/TcpConnection.h"

/** @brief Environment variable with the CopyMaster host; default is the local machine. */
#define COPY_HOST_ENV "REPLICATION_COPY_HOST"
/** @brief CopyMaster host used when COPY_HOST_ENV is not set. */
#define DEFAULT_COPY_HOST "127.0.0.1"
/** @brief Longest time for one TCP connect to CopyMaster or Copy-QueueProc. */
#define COPY_CONNECT_TIMEOUT_MS 5000
/**
 * @brief Longest time for PAIR_HELLO and its reply. CopyMaster may first start Copy-QueueProc, so this must
 * stay above QUEUE_PROC_READY_TIMEOUT_MS.
 */
#define PAIR_REPLY_TIMEOUT_MS 8000

/**
 * @brief Direct TCP connection from Original-QueueProc to its pair Copy-QueueProc, one session at a time.
 *
 * Pairing (contract section 4, steps 5-7): connect to CopyMaster (COPY_HOST_ENV, COPY_MASTER_PORT),
 * send PAIR_HELLO with the queue name, read PAIR_HELLO_REPLY with the Copy-QueueProc port, then open
 * and keep a direct connection to that port on the same host. CopyMaster is only used for pairing.
 *
 * A session is one direct connection. Its life, with the two threads that use it:
 *   sender: Pair -> (sessionStarted) -> SendData / SendGetMessages... ->
 *           Disconnect: MarkBroken, Shutdown,
 *           wait for readerStopped, Close
 *   ACK:    WaitSessionStarted -> ReadFrame... until it fails -> ReaderStopped
 * Only the sender writes and only the ACK thread reads (a send and a receive on one socket from two
 * threads is safe in Winsock). The socket is shut down first, which ends a blocked ReadFrame but keeps
 * the handle valid, and it is closed only after the ACK thread has said it stopped reading, so the ACK
 * thread never uses a closed handle. The two auto-reset events are set exactly once per session.
 * The stop event (SetStopEvent) ends every blocked connect, send and receive of both threads. The ACK thread
 * must keep serving sessions until the sender has ended, because Disconnect waits for readerStopped.
 * An established connection has no receive timeout: it may be idle for a long time.
 */
class CopyLink
{
public:
    /** @brief Construct an unpaired link. */
    CopyLink();
    CopyLink(const CopyLink&) = delete;
    CopyLink& operator=(const CopyLink&) = delete;

    /**
     * @brief Let stopEvent (manual reset, not owned) end all blocking calls. Call before the threads start.
     * @return false if the connection cannot be prepared.
     */
    bool SetStopEvent(HANDLE stopEvent);

    /**
     * @brief Pair with the Copy side for queueName and open the direct connection (a new session).
     * On success clears the broken flag and wakes the ACK thread. Sender thread only, and only while
     * no session is open (at start or after Disconnect).
     * @return false if CopyMaster cannot be reached, answers ERROR_MSG or a bad reply, Copy-QueueProc
     *         cannot be reached, a time limit passes or the stop event is set; the caller may try again later.
     */
    bool Pair(const char* queueName);

    /** @brief Send one DATA frame with a full DataBody. Sender thread only. @return false on a send error. */
    bool SendData(const DataBody& body);

    /** @brief Send one GET_MESSAGES frame (empty body). Sender thread only. @return false on a send error. */
    bool SendGetMessages();

    /**
     * @brief End the session: mark it broken, shut the socket down, wait until the ACK thread has
     * stopped reading, then close the socket. Sender thread only, once per successful Pair.
     */
    void Disconnect();

    /**
     * @brief Wait until a new session has started. ACK thread only.
     * @return false if stopEvent was set first (or the wait failed).
     */
    bool WaitSessionStarted(HANDLE stopEvent);

    /**
     * @brief Read one frame from Copy-QueueProc into caller-owned storage. ACK thread only.
     * @return false on a broken connection or an invalid frame (the stream is then out of sync).
     */
    bool ReadFrame(FrameHeader* header, uint8_t* body, uint32_t capacity);

    /** @brief Tell the sender that the ACK thread no longer reads this session. ACK thread only. */
    void ReaderStopped();

    /** @brief Mark the current session as broken; the sender ends it and pairs again. Any thread. */
    void MarkBroken();
    /** @brief Return true after MarkBroken, until the next successful Pair. Any thread. */
    bool IsBroken() const;

private:
    TcpConnection connection_;
    HANDLE stopEvent_;         // not owned, may be NULL
    Event sessionStarted_;     // auto reset: set by Pair, consumed by the ACK thread
    Event readerStopped_;      // auto reset: set by the ACK thread, consumed by Disconnect
    volatile LONG broken_;     // 0 or 1, changed with InterlockedExchange
};
