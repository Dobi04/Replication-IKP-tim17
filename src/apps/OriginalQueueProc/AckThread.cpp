#include "AckThread.h"

#include "Common/MessageTypes.h"
#include "QueueProcContext.h"

#include <stdio.h>

/** @brief Pause after a failed wait for a session (only if the event handle is broken). */
#define SESSION_WAIT_RETRY_MS 100

/** @brief Handle one ACK: ACKED record, removal, wake the sender; unknown IDs are ignored. */
static void HandleAck(QueueProcContext* context, uint64_t messageId)
{
    // Only this thread removes messages, so the message cannot disappear between the two calls.
    if (!context->pending.Contains(messageId))
    {
        printf("[OriginalQueueProc %s] ignoring ACK for unknown messageId %llu\n",
            context->queueName, (unsigned long long)messageId);
        return;
    }

    // ACKED without a flush (see LocalLog::AppendAcked). If it fails, the message is still removed:
    // the Copy has stored it, and after a restart it is only sent once more and deduplicated.
    if (!context->log.AppendAcked(messageId))
    {
        printf("[OriginalQueueProc %s] cannot write the ACKED record for messageId %llu\n",
            context->queueName, (unsigned long long)messageId);
    }
    (void)context->pending.Remove(messageId);
    (void)context->senderWake.Set();   // a window slot is free; the sender also polls
}

/** @brief Read frames until the session must end (closed, invalid frame or ERROR_MSG). */
static void ReadAcks(QueueProcContext* context)
{
    for (;;)
    {
        FrameHeader header;
        uint8_t body[ACK_BODY_SIZE];   // the largest frame expected from Copy in Step 4
        if (!context->copy.ReadFrame(&header, body, sizeof(body)))
        {
            if (!context->copy.IsBroken())   // not ended by the sender itself
            {
                printf("[OriginalQueueProc %s] connection to Copy closed or invalid frame\n", context->queueName);
            }
            return;   // closed, shut down, or a frame that does not fit: the stream is out of sync
        }

        if (header.type == (uint8_t)MessageType::ACK && header.bodyLength == ACK_BODY_SIZE)
        {
            AckBody ack;
            if (!DeserializeAckBody(body, &ack))
            {
                return;
            }
            HandleAck(context, ack.messageId);
        }
        else if (header.type == (uint8_t)MessageType::ERROR_MSG && header.bodyLength == ERROR_BODY_SIZE)
        {
            // Copy could not store a message (or rejected a frame) and will not ACK it (contract 13.4).
            // End the session; the sender pairs again and resends every unacknowledged message.
            ErrorBody error;
            if (DeserializeErrorBody(body, &error))
            {
                printf("[OriginalQueueProc %s] Copy reported error %u; treating the connection as broken\n",
                    context->queueName, (unsigned int)error.errorCode);
            }
            return;
        }
        else
        {
            printf("[OriginalQueueProc %s] unexpected frame type %u from Copy\n",
                context->queueName, (unsigned int)header.type);
            return;
        }
    }
}

DWORD WINAPI AckThread::ThreadMain(LPVOID parameter)
{
    QueueProcContext* context = static_cast<QueueProcContext*>(parameter);
    for (;;)
    {
        if (!context->copy.WaitSessionStarted(INFINITE))
        {
            printf("[OriginalQueueProc %s] waiting for a Copy session failed: %lu\n",
                context->queueName, GetLastError());
            Sleep(SESSION_WAIT_RETRY_MS);
            continue;
        }
        ReadAcks(context);
        context->copy.MarkBroken();
        (void)context->senderWake.Set();   // the sender notices the broken link at once
        context->copy.ReaderStopped();     // from now on the sender may close the socket
    }
}

bool AckThread::Start(QueueProcContext* context)
{
    return context != NULL && thread_.Start(ThreadMain, context);
}
