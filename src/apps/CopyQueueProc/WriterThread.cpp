#include "WriterThread.h"

#include "Common/Constants.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "CopyQueueProcContext.h"
#include "Net/FrameIO.h"

#include <stdio.h>

DWORD WINAPI WriterThread::ThreadMain(LPVOID parameter)
{
    CopyQueueProcContext* context = static_cast<CopyQueueProcContext*>(parameter);
    for (;;)
    {
        (void)context->messageReady.Wait(INFINITE);

        DataBody* message = NULL;
        {
            ScopedLock<CriticalSection> guard(context->receivedLock);
            message = static_cast<DataBody*>(context->received.Pop());
        }
        if (message == NULL)
        {
            continue;   // woken, but the queue was empty: wait again
        }

        // A duplicate is already durable: it is not written again, but it gets an ACK.
        bool duplicate = context->index.Contains(message->messageId);
        if (!duplicate)
        {
            if (!context->log.AppendBatch(message, 1) || !context->log.Flush())
            {
                // Not stored, so no ACK (contract 13.4): ERROR_MSG(ERR_UNKNOWN), then end the connection.
                printf("[CopyQueueProc %s] cannot store message %llu; closing the connection\n",
                    context->queueName, (unsigned long long)message->messageId);
                ErrorBody error;
                error.errorCode = ERR_UNKNOWN;
                uint8_t errorBytes[ERROR_BODY_SIZE];
                if (SerializeErrorBody(&error, errorBytes))
                {
                    (void)WriteFrame(&context->connection, (uint8_t)MessageType::ERROR_MSG, errorBytes,
                        ERROR_BODY_SIZE);
                }
                (void)context->connection.Shutdown();   // the receiver's ReadFrame fails and it ends
                delete message;
                continue;
            }
            (void)context->index.Add(message->messageId);
        }

        // The ACK is sent only after the flush, with the same messageId.
        AckBody ack;
        ack.messageId = message->messageId;
        uint8_t ackBytes[ACK_BODY_SIZE];
        bool sent = SerializeAckBody(&ack, ackBytes) &&
            WriteFrame(&context->connection, (uint8_t)MessageType::ACK, ackBytes, ACK_BODY_SIZE);
        if (!sent)
        {
            printf("[CopyQueueProc %s] cannot send ACK for message %llu\n",
                context->queueName, (unsigned long long)message->messageId);
        }
        delete message;   // created with new by the receiver
    }
}

bool WriterThread::Start(CopyQueueProcContext* context)
{
    return context != NULL && thread_.Start(ThreadMain, context);
}