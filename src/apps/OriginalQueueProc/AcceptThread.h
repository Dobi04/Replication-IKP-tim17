#pragma once

#include <stdint.h>

#include "Common/Sync.h"
#include "Net/TcpListener.h"

struct QueueProcContext;

/** @brief Pause after a failed accept, so a persistent error does not make the loop spin. */
#define ACCEPT_RETRY_DELAY_MS 100
/** @brief Most handles Run accepts as stop signals. */
#define MAX_STOP_HANDLES 3

/**
 * @brief Accept loop for device connections: one DeviceWorker thread per accepted device.
 *
 * Design v3 counts one accept thread among the three service threads (accept, sender, ACK).
 * The process's main thread runs this loop, so with N connected devices Original-QueueProc has
 * exactly N + 3 threads and no idle main thread. The same thread waits for the stop signals and joins the
 * workers of devices that have left, so neither needs a thread of its own.
 */
class AcceptThread
{
public:
    /**
     * @brief Run the accept loop on the calling thread until one of the stop handles is signaled.
     * Device workers keep running afterwards; call StopDevices.
     * @param listener Listening socket owned by the caller.
     * @param context Shared queue state; must outlive this object.
     * @param stopHandles 1 to MAX_STOP_HANDLES handles that stay signaled (manual-reset event, process).
     * @return false if the loop cannot wait for connections or for the stop handles.
     */
    bool Run(TcpListener* listener, QueueProcContext* context, const HANDLE* stopHandles, uint32_t stopCount);

    /**
     * @brief End every device worker and join its thread. A worker first finishes the message it has read.
     * @return the number of workers that were still running.
     */
    uint32_t StopDevices(QueueProcContext* context);

private:
    /** @brief Accept one device and start its worker; false if accepting failed (not if none was waiting). */
    bool AcceptDevice(TcpListener* listener, QueueProcContext* context);

    WorkerList workers_;
};
