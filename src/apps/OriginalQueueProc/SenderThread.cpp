#include "SenderThread.h"

#include "QueueProcContext.h"

#include <stdio.h>

/** @brief Pair with the Copy side, retrying until it succeeds (devices may already be queuing). */
static void PairWithCopy(QueueProcContext* context)
{
    bool reported = false;
    while (!context->copy.Pair(context->queueName))
    {
        if (!reported)
        {
            printf("[OriginalQueueProc %s] Copy side not reachable, retrying every %u ms\n",
                context->queueName, (unsigned int)PAIR_RETRY_DELAY_MS);
            reported = true;   // log once, not on every attempt
        }
        Sleep(PAIR_RETRY_DELAY_MS);
    }
}

/**
 * @brief Wait until the message with this ID is acknowledged (removed from the queue).
 * @return false if the Copy connection broke first.
 */
static bool WaitForAck(QueueProcContext* context, uint64_t messageId)
{
    while (context->pending.Contains(messageId))
    {
        if (context->copy.IsBroken())
        {
            return false;
        }
        // Woken by the ACK thread after every ACK; the timeout only re-checks the broken flag.
        (void)context->ackReceived.Wait(ACK_WAIT_POLL_MS);
    }
    return true;
}

DWORD WINAPI SenderThread::ThreadMain(LPVOID parameter)
{
    QueueProcContext* context = static_cast<QueueProcContext*>(parameter);
    PairWithCopy(context);

    for (;;)
    {
        DataBody message;
        if (!context->pending.WaitOldest(&message, INFINITE))
        {
            printf("[OriginalQueueProc %s] waiting for pending messages failed\n", context->queueName);
            break;
        }

        // The entry stays in the pending queue until its ACK arrives (key rule of the design).
        if (!context->copy.SendData(message) || !WaitForAck(context, message.messageId))
        {
            context->copy.MarkBroken();
            printf("[OriginalQueueProc %s] connection to Copy lost; %u message(s) stay pending "
                "(reconnect is Step 4)\n", context->queueName, (unsigned int)context->pending.Size());
            break;
        }
    }

    // Step 3: no reconnect. The thread stays alive (idle) so the thread count stays N + 3.
    for (;;)
    {
        Sleep(INFINITE);
    }
}

bool SenderThread::Start(QueueProcContext* context)
{
    return context != NULL && thread_.Start(ThreadMain, context);
}
