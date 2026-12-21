#pragma once

#include "Common/Constants.h"
#include "Common/Sync.h"
#include "DataStructures/Queue.h"
#include "Storage/LogIndex.h"
#include "Storage/AppendOnlyLog.h"
#include "Net/TcpConnection.h"

/**
 * @brief State of one Copy-QueueProc, shared by all its threads.
 * Created once in main; it must outlive every thread that uses it.
 */
struct CopyQueueProcContext
{
    /** @brief Construct the shared state; queueName is filled in by main. */
    CopyQueueProcContext()
        : messageReady(false, false)
    {
        queueName[0] = '\0';
    }
    CopyQueueProcContext(const CopyQueueProcContext&) = delete;
    CopyQueueProcContext& operator=(const CopyQueueProcContext&) = delete;

    char queueName[QUEUE_NAME_MAX];   // own copy of the name (contract section 11)
    Queue received;                   // DATA messages from the receiver to the writer: DataBody* created with
                                      // new by the receiver, deleted by the writer after the ACK; not thread-safe
    Event messageReady;               // auto reset: set by the receiver after each Push, waited on by the writer
    CriticalSection receivedLock;     // guards received; held only for one Push or Pop
    LogIndex index;                   // IDs already in the log; rebuilt in main before the writer starts; used only by the writer
    AppendOnlyLog log;                // the queue's durable log; opened in main, written only by the writer
    TcpConnection connection;         // to Original-QueueProc: the receiver reads DATA, the writer sends ACK
};