#pragma once

#include "Common/Sync.h"

struct QueueProcContext;

/**
 * @brief ACK thread: the only reader of the Copy link. Removes acknowledged messages and routes RESPONSE.
 *
 * For every session (see CopyLink) it waits until the sender has paired, then reads frames.
 * An ACK for a pending message first appends the ACKED record to the LocalLog, then removes exactly
 * that message from the pending queue and wakes the sender (ACKs may come in any order). Writing
 * ACKED before the removal keeps the log's pending set no larger than the queue's (LocalLog::Recover).
 * ACK and RESPONSE frames may come in any mix. A RESPONSE belongs to the integrity update while that is
 * running, otherwise to the device transfer active in GetMessagesRelay; an invalid RESPONSE, or one nobody
 * asked for, ends the session.
 * An ACK for an unknown or already removed ID (e.g. a late ACK for a resent message) is logged and
 * ignored. An ERROR_MSG, a closed connection or an invalid frame ends the session: the link is marked
 * broken, the sender is woken, and the thread reports that it stopped reading, then waits for the
 * next session. The same thread serves every session, so the thread count stays N + 3.
 * It returns once ackStop is set and no session is open.
 */
class AckThread
{
public:
    /**
     * @brief Start the thread. The context must outlive the thread (see Join).
     * @return false if context is NULL or the thread cannot be created.
     */
    bool Start(QueueProcContext* context);
    /** @brief Wait until the thread has ended; set ackStop first. Returns at once if it was never started. */
    void Join();

private:
    static DWORD WINAPI ThreadMain(LPVOID parameter);

    Thread thread_;
};
