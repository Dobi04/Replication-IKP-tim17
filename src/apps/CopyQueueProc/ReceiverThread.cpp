#include "ReceiverThread.h"

#include "Common/Constants.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "CopyQueueProcContext.h"
#include "Net/FrameIO.h"

#include <stdio.h>

DWORD WINAPI ReceiverThread::ThreadMain(LPVOID parameter)
{
    CopyQueueProcContext* context = static_cast<CopyQueueProcContext*>(parameter);
    for (;;)
    {
        // Sleeps here until a whole frame has arrived from Original-QueueProc.
        FrameHeader header;
        uint8_t body[DATA_BODY_SIZE];
        if (!ReadFrame(&context->connection, &header, body, sizeof(body)))
        {
            printf("[CopyQueueProc %s] connection to Original closed or invalid frame\n", context->queueName);
            break;   // the stream is out of sync; main accepts a new connection
        }

        if (header.type == (uint8_t)MessageType::GET_MESSAGES && header.bodyLength == 0)
        {
            {
                ScopedLock<CriticalSection> guard(context->receivedLock);
                context->messagesRequested = true;
            }
            (void)context->messageReady.Set();   // wake the writer
            continue;
        }

        if (header.type != (uint8_t)MessageType::DATA || header.bodyLength != DATA_BODY_SIZE)
        {
            printf("[CopyQueueProc %s] unexpected frame type %u\n", context->queueName, (unsigned int)header.type);
            continue;
        }

        DataBody* message = new DataBody;   // deleted by the writer after the ACK
        if (!DeserializeDataBody(body, message))
        {
            delete message;
            continue;
        }

        bool pushed = false;
        {
            ScopedLock<CriticalSection> guard(context->receivedLock);
            pushed = context->received.Push(message);
        }
        if (!pushed)
        {
            printf("[CopyQueueProc %s] out of memory; message %llu dropped\n",
                context->queueName, (unsigned long long)message->messageId);
            delete message;
            continue;
        }
        (void)context->messageReady.Set();   // wake the writer
    }

    (void)context->connection.Shutdown();   // the writer must not wait on a connection nobody reads
    {
        ScopedLock<CriticalSection> guard(context->receivedLock);
        context->receiving = false;
    }
    (void)context->messageReady.Set();   // the writer stores what is left in the queue and ends
    return 0;
}

bool ReceiverThread::Start(CopyQueueProcContext* context)
{
    return context != NULL && thread_.Start(ThreadMain, context);
}

void ReceiverThread::Join()
{
    (void)thread_.Join();
}