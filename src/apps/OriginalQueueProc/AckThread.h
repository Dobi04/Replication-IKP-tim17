#pragma once

#include "Common/Sync.h"

struct QueueProcContext;

/**
 * @brief ACK thread: reads frames from Copy-QueueProc and removes acknowledged messages.
 *
 * For every session (see CopyLink) it waits until the sender has paired, then reads frames.
 * An ACK for a pending message first appends the ACKED record to the LocalLog, then removes exactly
 * that message from the pending queue and wakes the sender (ACKs may come in any order). Writing
 * ACKED before the removal keeps the log's pending set no larger than the queue's (LocalLog::Recover).
 * An ACK for an unknown or already removed ID (e.g. a late ACK for a resent message) is logged and
 * ignored. An ERROR_MSG, a closed connection or an invalid frame ends the session: the link is marked
 * broken, the sender is woken, and the thread reports that it stopped reading, then waits for the
 * next session. The same thread serves every session, so the thread count stays N + 3.
 */
class AckThread
{
public:
    /**
     * @brief Start the thread. The context must outlive the thread (it is never stopped before Step 6).
     * @return false if context is NULL or the thread cannot be created.
     */
    bool Start(QueueProcContext* context);

private:
    static DWORD WINAPI ThreadMain(LPVOID parameter);

    Thread thread_;
};
