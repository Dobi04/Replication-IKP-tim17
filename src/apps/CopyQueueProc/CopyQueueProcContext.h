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
        : receiving(false),
          messagesRequested(false),
          messageReady(false, false),
          logReady(false)
    {
        queueName[0] = '\0';
        logPath[0] = '\0';
    }
    CopyQueueProcContext(const CopyQueueProcContext&) = delete;
    CopyQueueProcContext& operator=(const CopyQueueProcContext&) = delete;

    /**
     * @brief Rebuild the index from logPath and open the log, at startup and again after a failed write.
     * The flush makes every indexed record durable: a record left by a killed process or a failed flush may not
     * be on the disk yet, and a duplicate gets an ACK only for a durable record (contract section 10).
     * @return false if a file operation fails; logReady is then false.
     */
    bool OpenLog()
    {
        log.Close();
        logReady = index.Rebuild(logPath) && log.Open(logPath) && log.Flush();
        return logReady;
    }

    char queueName[QUEUE_NAME_MAX];   // own copy of the name (contract section 11)
    Queue received;                   // DATA messages from the receiver to the writer: DataBody* created with
                                      // new by the receiver, deleted by the writer after the ACK; not thread-safe
    bool receiving;                   // true while the receiver of the current connection runs
    bool messagesRequested;           // true after a GET_MESSAGES until the writer takes it
    Event messageReady;               // auto reset: set by the receiver after each Push and when it ends
    CriticalSection receivedLock;     // guards received, receiving and messagesRequested; held only for one Push or one batch of Pops
    char logPath[MAX_PATH];           // the queue's log file; filled in by main
    LogIndex index;                   // IDs already in the log; rebuilt in main before the writer starts; used only by the writer
    AppendOnlyLog log;                // the queue's durable log; opened in main, written only by the writer
    bool logReady;                    // false after a failed write: the writer calls OpenLog before the next one
    TcpConnection connection;         // to Original-QueueProc: the receiver reads DATA, the writer sends ACK
};