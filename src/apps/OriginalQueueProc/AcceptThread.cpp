#include "AcceptThread.h"

#include "DeviceWorker.h"
#include "QueueProcContext.h"

#include <stdio.h>

bool AcceptThread::AcceptDevice(TcpListener* listener, QueueProcContext* context)
{
    DeviceWorker* worker = new DeviceWorker(context);
    AcceptResult result = listener->TryAccept(worker->Connection());
    if (result != ACCEPT_OK)
    {
        delete worker;
        return result == ACCEPT_NONE;
    }
    if (!worker->Connection()->SetCancelEvent(context->devicesStop.Handle()) || !workers_.Start(worker))
    {
        printf("[OriginalQueueProc %s] cannot start a device worker: %lu\n",
            context->queueName, GetLastError());
        delete worker;   // the thread never started, so the worker is still ours; closes the device
    }
    return true;
}

bool AcceptThread::Run(TcpListener* listener, QueueProcContext* context, const HANDLE* stopHandles,
    uint32_t stopCount)
{
    HANDLE acceptEvent = listener->AcceptEvent();
    if (acceptEvent == NULL || stopCount == 0 || stopCount > MAX_STOP_HANDLES)
    {
        return false;
    }
    // The wait reports the first signaled handle, so a stop signal wins over waiting devices.
    HANDLE handles[MAX_STOP_HANDLES + 2];
    for (uint32_t i = 0; i < stopCount; ++i)
    {
        handles[i] = stopHandles[i];
    }
    handles[stopCount] = workers_.FinishedEvent();
    handles[stopCount + 1] = acceptEvent;

    bool failing = false;
    for (;;)
    {
        // After a failure accept is tried again in any case: the event may not be set for that connection again.
        DWORD signaled = WaitForMultipleObjects(stopCount + 2, handles, FALSE, failing ? 0 : INFINITE);
        if (signaled == WAIT_FAILED)
        {
            return false;
        }
        if (signaled < WAIT_OBJECT_0 + stopCount)
        {
            return true;
        }
        if (signaled == WAIT_OBJECT_0 + stopCount)
        {
            workers_.ReleaseFinished();
            continue;
        }

        if (AcceptDevice(listener, context))
        {
            failing = false;
            continue;
        }
        if (!failing)
        {
            printf("[OriginalQueueProc %s] accept failed; retrying every %u ms\n", context->queueName,
                (unsigned int)ACCEPT_RETRY_DELAY_MS);
            failing = true;   // log once, not on every attempt
        }
        (void)WaitForMultipleObjects(stopCount, handles, FALSE, ACCEPT_RETRY_DELAY_MS);
    }
}

uint32_t AcceptThread::StopDevices(QueueProcContext* context)
{
    workers_.ReleaseFinished();
    uint32_t running = workers_.Count();
    (void)context->devicesStop.Set();         // ends a blocked receive or send on a device connection
    (void)context->pending.StopProducers();   // ends a wait for a free slot
    context->relay.Stop();                    // ends a wait for the Copy's RESPONSE
    workers_.JoinAll();
    return running;
}
