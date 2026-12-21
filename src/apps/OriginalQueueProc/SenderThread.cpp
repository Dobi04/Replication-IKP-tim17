#include "SenderThread.h"

#include "Common/Constants.h"
#include "QueueProcContext.h"

#include <stdio.h>

/** @brief Reason a session ends with when the process is shutting down; it is not logged. */
#define REASON_STOPPING "shutting down"

/** @brief Return true once the sender must stop. */
static bool IsStopping(QueueProcContext* context)
{
    return context->senderStop.Wait(0) == WAIT_OBJECT_0;
}

/**
 * @brief Pair with the Copy side, retrying every PAIR_RETRY_DELAY_MS until it succeeds.
 * @return false if the sender must stop.
 */
static bool PairWithCopy(QueueProcContext* context)
{
    bool reported = false;
    while (!context->copy.Pair(context->queueName))
    {
        if (IsStopping(context))
        {
            return false;
        }
        if (!reported)
        {
            printf("[OriginalQueueProc %s] Copy side not reachable, retrying every %u ms\n",
                context->queueName, (unsigned int)PAIR_RETRY_DELAY_MS);
            reported = true;   // log once per event, not on every attempt
        }
        if (context->senderStop.Wait(PAIR_RETRY_DELAY_MS) == WAIT_OBJECT_0)
        {
            return false;
        }
    }
    return true;
}

/**
 * @brief Run the integrity update on a fresh session (contract section 7) and mark the queue synchronized.
 * @return NULL when the queue is synchronized, otherwise why the session must end.
 */
static const char* RunIntegrityUpdate(QueueProcContext* context)
{
    // Begin first: the ACK thread must be able to route the first RESPONSE.
    if (!context->integrity.Begin())
    {
        return "cannot start the integrity update";
    }
    if (!context->copy.SendGetMessages())
    {
        return "sending GET_MESSAGES failed";
    }

    IntegrityResult result;
    while (!context->integrity.IsComplete(&result))
    {
        if (IsStopping(context))
        {
            return REASON_STOPPING;
        }
        if (context->copy.IsBroken())
        {
            return "connection broke during the integrity update";
        }
        if (GetTickCount64() - context->integrity.LastActivityTick() >= RESPONSE_TIMEOUT_MS)
        {
            return "no RESPONSE during the integrity update";
        }
        (void)context->senderWake.Wait(SENDER_POLL_MS);
    }

    ULONGLONG completed = GetTickCount64();
    while (!context->copy.IsBroken() && !IsStopping(context) &&
           GetTickCount64() - completed < INTEGRITY_SETTLE_MS)
    {
        (void)context->senderWake.Wait(INTEGRITY_SETTLE_MS / 10);
    }
    if (IsStopping(context))
    {
        return REASON_STOPPING;
    }
    if (context->copy.IsBroken())
    {
        return "connection broke right after the integrity update";
    }

    // nextId = max(maxIdCopy, maxIdLocal) + 1 (contract section 9): the queue already holds maxIdLocal + 1.
    uint64_t nextMessageId = context->pending.RaiseNextMessageId(result.maxIdCopy + 1);
    context->integrity.MarkSynchronized();   // only now devices get CONNECT_REPLY
    printf("[OriginalQueueProc %s] integrity update done: %llu record(s) in %u packet(s), %u ms; "
        "maxIdCopy %llu, next messageId %llu\n", context->queueName, (unsigned long long)result.records,
        (unsigned int)result.packets, (unsigned int)result.durationMs, (unsigned long long)result.maxIdCopy,
        (unsigned long long)nextMessageId);
    return NULL;
}

/**
 * @brief Send messages within the window until the session must end.
 * @return why the session ended (for the log line).
 */
static const char* RunSession(QueueProcContext* context)
{
    for (;;)
    {
        if (IsStopping(context))
        {
            return REASON_STOPPING;
        }
        if (context->copy.IsBroken())
        {
            return "connection closed by Copy, invalid frame or ERROR_MSG";
        }

        // Fill the window with the oldest UNSENT messages, in messageId order.
        DataBody message;
        while (context->pending.TakeNextUnsent(&message, SEND_WINDOW_SIZE))
        {
            // The entry stays in the pending queue until its ACK arrives (key rule of the design).
            if (!context->copy.SendData(message))
            {
                return "sending DATA failed";
            }
        }

        if (context->relay.TakeRequest() && !context->copy.SendGetMessages())
        {
            return "sending GET_MESSAGES failed";
        }
        ULONGLONG relayTick = 0;
        bool relayActive = context->relay.IsActive(&relayTick);
        if (relayActive && GetTickCount64() - relayTick >= RESPONSE_TIMEOUT_MS)
        {
            return "no RESPONSE to GET_MESSAGES";
        }

        // ACKs may be queued behind RESPONSE packets: the ACK timeout is not checked during a transfer
        // and counts again from the end of the last one.
        uint64_t oldestId = 0;
        ULONGLONG sentTick = 0;
        if (!relayActive && context->pending.OldestInFlight(&oldestId, &sentTick) &&
            GetTickCount64() - (sentTick > relayTick ? sentTick : relayTick) >= ACK_TIMEOUT_MS)
        {
            printf("[OriginalQueueProc %s] no ACK for messageId %llu within %u ms\n", context->queueName,
                (unsigned long long)oldestId, (unsigned int)ACK_TIMEOUT_MS);
            return "ACK timeout";
        }

        // Woken by device workers and the ACK thread; the timeout re-checks the ACK timeout.
        (void)context->senderWake.Wait(SENDER_POLL_MS);
    }
}

DWORD WINAPI SenderThread::ThreadMain(LPVOID parameter)
{
    QueueProcContext* context = static_cast<QueueProcContext*>(parameter);
    for (;;)
    {
        if (!PairWithCopy(context))
        {
            return 0;
        }
        const char* reason = NULL;
        if (!context->integrity.IsSynchronized())
        {
            reason = RunIntegrityUpdate(context);   // once per process start; no DATA before it is done
        }
        if (reason == NULL)
        {
            context->relay.LinkUp();
            reason = RunSession(context);
        }

        // Close without racing the ACK thread, then resend everything that has no ACK yet.
        context->copy.Disconnect();
        context->relay.LinkDown();    // a device waiting for RESPONSE gets ERR_PEER_UNAVAILABLE
        context->integrity.Abort();   // an unfinished update starts again from the beginning
        uint32_t resend = context->pending.ResetInFlight();
        if (IsStopping(context))
        {
            return 0;   // main logs how many messages stay in the LocalLog
        }
        printf("[OriginalQueueProc %s] connection to Copy lost (%s); %u message(s) pending, %u to resend; "
            "pairing again\n", context->queueName, reason, (unsigned int)context->pending.Size(),
            (unsigned int)resend);

        // A pause before the first new PAIR_HELLO: a Copy that fails on every message (e.g. a full
        // disk) must not make the two processes reconnect in a tight loop.
        if (context->senderStop.Wait(PAIR_RETRY_DELAY_MS) == WAIT_OBJECT_0)
        {
            return 0;
        }
    }
}

bool SenderThread::Start(QueueProcContext* context)
{
    return context != NULL && thread_.Start(ThreadMain, context);
}

void SenderThread::Join()
{
    (void)thread_.Join();
}
