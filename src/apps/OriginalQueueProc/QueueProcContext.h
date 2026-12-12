#pragma once

#include "Common/Constants.h"
#include "Common/Sync.h"

#include "CopyLink.h"
#include "PendingQueue.h"

/**
 * @brief State of one Original-QueueProc, shared by all its threads.
 * Created once in main as a static object, so it outlives every (detached) thread.
 * Each member synchronizes itself; queueName is written before any thread starts and only read after.
 */
struct QueueProcContext
{
    /** @brief Construct the shared state; queueName is filled in by main. */
    QueueProcContext() : ackReceived(false, false) { queueName[0] = '\0'; }
    QueueProcContext(const QueueProcContext&) = delete;
    QueueProcContext& operator=(const QueueProcContext&) = delete;

    char queueName[QUEUE_NAME_MAX];   // own copy of the name (contract section 11)
    PendingQueue pending;             // messages waiting for an ACK; written by device workers
    CopyLink copy;                    // direct connection to Copy-QueueProc
    Event ackReceived;                // auto reset: set by the ACK thread after each matching ACK
};
