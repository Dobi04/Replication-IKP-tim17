#include "WriterThread.h"

#include "Common/Constants.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "CopyQueueProcContext.h"
#include "Net/FrameIO.h"

#include <stdio.h>

/**
 * @brief Wait for messages and take everything that is waiting, up to WRITE_BATCH_MAX. The caller deletes them.
 * @return the number of messages, or 0 when the receiver has ended and the queue is empty.
 */
static uint32_t TakeBatch(CopyQueueProcContext* context, DataBody** batch)
{
    for (;;)
    {
        uint32_t count = 0;
        bool receiving = false;
        {
            ScopedLock<CriticalSection> guard(context->receivedLock);   // held only while taking
            while (count < WRITE_BATCH_MAX && !context->received.IsEmpty())
            {
                batch[count++] = static_cast<DataBody*>(context->received.Pop());
            }
            receiving = context->receiving;
        }
        if (count > 0 || !receiving)
        {
            return count;
        }
        (void)context->messageReady.Wait(INFINITE);   // the queue is empty: sleep until the next message
    }
}

/** @brief Return true if messageId is among the first count records. */
static bool IsInRecords(const DataBody* records, uint32_t count, uint64_t messageId)
{
    for (uint32_t i = 0; i < count; i++)
    {
        if (records[i].messageId == messageId)
        {
            return true;
        }
    }
    return false;
}

/**
 * @brief Store the new messages of a batch with one append and one flush; duplicates are left out.
 * @return true if every message of the batch is durable and in the index, so each one may get an ACK.
 */
static bool StoreBatch(CopyQueueProcContext* context, DataBody* const* batch, uint32_t count)
{
    // After a failed write the log and the index are read again before anything else is stored.
    if (!context->logReady && !context->OpenLog())
    {
        return false;
    }

    DataBody records[WRITE_BATCH_MAX];
    uint32_t newCount = 0;
    for (uint32_t i = 0; i < count; i++)
    {
        // The index does not know the messages of this batch yet, so they are checked too.
        if (!context->index.Contains(batch[i]->messageId) &&
            !IsInRecords(records, newCount, batch[i]->messageId))
        {
            records[newCount++] = *batch[i];
        }
    }
    if (newCount == 0)
    {
        return true;   // only duplicates: all of them are already durable
    }

    bool stored = context->log.AppendBatch(records, newCount) && context->log.Flush();
    for (uint32_t i = 0; stored && i < newCount; i++)
    {
        stored = context->index.Add(records[i].messageId);
    }
    if (!stored)
    {
        context->logReady = false;   // the log may end with a partial or unflushed record
    }
    return stored;
}

/** @brief Send the ACK for one message; false if the connection is broken. */
static bool SendAck(CopyQueueProcContext* context, uint64_t messageId)
{
    AckBody ack;
    ack.messageId = messageId;
    uint8_t bytes[ACK_BODY_SIZE];
    return SerializeAckBody(&ack, bytes) &&
           WriteFrame(&context->connection, (uint8_t)MessageType::ACK, bytes, ACK_BODY_SIZE);
}

/** @brief Report a failed write with ERROR_MSG(ERR_UNKNOWN) and end the connection (contract 13.4). */
static void EndConnectionWithError(CopyQueueProcContext* context)
{
    ErrorBody error;
    error.errorCode = ERR_UNKNOWN;
    uint8_t bytes[ERROR_BODY_SIZE];
    if (SerializeErrorBody(&error, bytes))
    {
        (void)WriteFrame(&context->connection, (uint8_t)MessageType::ERROR_MSG, bytes, ERROR_BODY_SIZE);
    }
    (void)context->connection.Shutdown();   // the receiver's ReadFrame fails and it ends
}

DWORD WINAPI WriterThread::ThreadMain(LPVOID parameter)
{
    CopyQueueProcContext* context = static_cast<CopyQueueProcContext*>(parameter);
    DataBody* batch[WRITE_BATCH_MAX];
    bool failed = false;      // a write failed: the rest of this connection is dropped, Original sends it again
    bool connected = true;    // false after a failed ACK: messages are still stored, but no ACK is sent
    uint32_t count = 0;
    while ((count = TakeBatch(context, batch)) > 0)
    {
        if (!failed && !StoreBatch(context, batch, count))
        {
            printf("[CopyQueueProc %s] cannot store %u message(s) from message %llu on; closing the connection\n",
                context->queueName, (unsigned int)count, (unsigned long long)batch[0]->messageId);
            failed = true;
            EndConnectionWithError(context);
        }

        // ACKs are sent only after the flush, one for every message of the batch, also for duplicates.
        for (uint32_t i = 0; i < count; i++)
        {
            if (!failed && connected && !SendAck(context, batch[i]->messageId))
            {
                printf("[CopyQueueProc %s] cannot send ACK for message %llu\n",
                    context->queueName, (unsigned long long)batch[i]->messageId);
                connected = false;
            }
            delete batch[i];   // created with new by the receiver
        }
    }
    return 0;
}

bool WriterThread::Start(CopyQueueProcContext* context)
{
    return context != NULL && thread_.Start(ThreadMain, context);
}

void WriterThread::Join()
{
    (void)thread_.Join();
}
