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
            return 0;   // the stream is out of sync; a new connection is handled in a later step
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
}

bool ReceiverThread::Start(CopyQueueProcContext* context)
{
    return context != NULL && thread_.Start(ThreadMain, context);
}