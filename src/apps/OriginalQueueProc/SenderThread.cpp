#include "SenderThread.h"

#include "Common/Constants.h"
#include "QueueProcContext.h"

#include <stdio.h>

/** @brief Pair with the Copy side, retrying every PAIR_RETRY_DELAY_MS until it succeeds. */
static void PairWithCopy(QueueProcContext* context)
{
    bool reported = false;
    while (!context->copy.Pair(context->queueName))
    {
        if (!reported)
        {
            printf("[OriginalQueueProc %s] Copy side not reachable, retrying every %u ms\n",
                context->queueName, (unsigned int)PAIR_RETRY_DELAY_MS);
            reported = true;   // log once per event, not on every attempt
        }
        Sleep(PAIR_RETRY_DELAY_MS);
    }
}

/**
 * @brief Send messages within the window until the session must end.
 * @return why the session ended (for the log line).
 */
static const char* RunSession(QueueProcContext* context)
{
    for (;;)
    {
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

        uint64_t oldestId = 0;
        ULONGLONG sentTick = 0;
        if (context->pending.OldestInFlight(&oldestId, &sentTick) &&
            GetTickCount64() - sentTick >= ACK_TIMEOUT_MS)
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
        PairWithCopy(context);
        const char* reason = RunSession(context);

        // Close without racing the ACK thread, then resend everything that has no ACK yet.
        context->copy.Disconnect();
        uint32_t resend = context->pending.ResetInFlight();
        printf("[OriginalQueueProc %s] connection to Copy lost (%s); %u message(s) pending, %u to resend; "
            "pairing again\n", context->queueName, reason, (unsigned int)context->pending.Size(),
            (unsigned int)resend);

        // A pause before the first new PAIR_HELLO: a Copy that fails on every message (e.g. a full
        // disk) must not make the two processes reconnect in a tight loop.
        Sleep(PAIR_RETRY_DELAY_MS);
    }
}

bool SenderThread::Start(QueueProcContext* context)
{
    return context != NULL && thread_.Start(ThreadMain, context);
}
