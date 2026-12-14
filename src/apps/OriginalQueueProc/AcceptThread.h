#pragma once

#include "Net/TcpListener.h"

struct QueueProcContext;

/** @brief Pause after a failed Accept, so a persistent error does not make the loop spin. */
#define ACCEPT_RETRY_DELAY_MS 100

/**
 * @brief Accept loop for device connections: one DeviceWorker thread per accepted device.
 *
 * Design v3 counts one accept thread among the three service threads (accept, sender, ACK).
 * The process's main thread runs this loop, so with N connected devices Original-QueueProc has
 * exactly N + 3 threads and no idle main thread.
 */
class AcceptThread
{
public:
    /**
     * @brief Run the accept loop on the calling thread. Does not return before Step 6 (graceful shutdown).
     * @param listener Listening socket owned by the caller.
     * @param context Shared queue state; must outlive every device worker.
     */
    void Run(TcpListener* listener, QueueProcContext* context);
};
