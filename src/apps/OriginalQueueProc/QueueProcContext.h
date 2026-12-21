#pragma once

#include "Common/Constants.h"
#include "Common/Sync.h"

#include "CopyLink.h"
#include "GetMessagesRelay.h"
#include "IntegrityUpdate.h"
#include "LocalLog.h"
#include "PendingQueue.h"

/**
 * @brief State of one Original-QueueProc, shared by all its threads.
 * Created once in main as a static object, so it outlives every (detached) thread.
 * Each member synchronizes itself; queueName is written before any thread
 * starts and devicePort before the first device is accepted; both are only read after that.
 */
struct QueueProcContext
{
    /** @brief Construct the shared state; queueName is filled in by main. */
    QueueProcContext() : devicePort(0), senderWake(false, false) { queueName[0] = '\0'; }
    QueueProcContext(const QueueProcContext&) = delete;
    QueueProcContext& operator=(const QueueProcContext&) = delete;

    char queueName[QUEUE_NAME_MAX];   // own copy of the name (contract section 11)
    uint16_t devicePort;              // port devices connect to, confirmed in CONNECT_REPLY
    LocalLog log;                     // durable DATA / ACKED records of this queue
    PendingQueue pending;             // messages waiting for an ACK; writes DATA records to log
    CopyLink copy;                    // direct connection to Copy-QueueProc
    IntegrityUpdate integrity;        // startup synchronization; devices get BUSY until it is done
    GetMessagesRelay relay;           // a device's GET_MESSAGES, relayed over the Copy link
    Event senderWake;                 // auto reset: new message, ACK, GET_MESSAGES, finished integrity
                                      // update or broken link; the sender also polls
};
