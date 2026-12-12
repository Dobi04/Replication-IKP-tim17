#include "AckThread.h"

#include "Common/MessageTypes.h"
#include "QueueProcContext.h"

#include <stdio.h>

/** @brief Read frames until the connection breaks; returns when the link must be treated as broken. */
static void ReadAcks(QueueProcContext* context)
{
    for (;;)
    {
        FrameHeader header;
        uint8_t body[ACK_BODY_SIZE];   // the largest frame expected from Copy in Step 3
        if (!context->copy.ReadFrame(&header, body, sizeof(body)))
        {
            return;   // closed, broken or a frame that does not fit: the stream is out of sync
        }

        if (header.type == (uint8_t)MessageType::ACK && header.bodyLength == ACK_BODY_SIZE)
        {
            AckBody ack;
            if (!DeserializeAckBody(body, &ack))
            {
                return;
            }
            if (context->pending.Remove(ack.messageId))
            {
                context->ackReceived.Set();
            }
            else
            {
                printf("[OriginalQueueProc %s] ignoring ACK for unknown messageId %llu\n",
                    context->queueName, (unsigned long long)ack.messageId);
            }
        }
        else if (header.type == (uint8_t)MessageType::ERROR_MSG && header.bodyLength == ERROR_BODY_SIZE)
        {
            // Copy could not store a message (or rejected a frame) and will not ACK it (contract 13.4).
            // Treat the link as broken; otherwise the sender would wait forever for that ACK.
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
    if (context->copy.WaitConnected(INFINITE))
    {
        ReadAcks(context);
        context->copy.MarkBroken();
        context->ackReceived.Set();   // wake the sender so it notices the broken link at once
    }

    // Step 3: no reconnect. The thread stays alive (idle) so the thread count stays N + 3.
    for (;;)
    {
        Sleep(INFINITE);
    }
}

bool AckThread::Start(QueueProcContext* context)
{
    return context != NULL && thread_.Start(ThreadMain, context);
}
