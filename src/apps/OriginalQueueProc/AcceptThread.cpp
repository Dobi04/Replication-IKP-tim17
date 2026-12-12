#include "AcceptThread.h"

#include "DeviceWorker.h"
#include "QueueProcContext.h"

#include <stdio.h>

void AcceptThread::Run(TcpListener* listener, QueueProcContext* context)
{
    for (;;)
    {
        DeviceWorker* worker = new DeviceWorker(context);
        if (!listener->Accept(worker->Connection()))
        {
            delete worker;
            Sleep(ACCEPT_RETRY_DELAY_MS);
            continue;
        }

        if (!worker->Start())
        {
            printf("[OriginalQueueProc %s] cannot start a device worker: %lu\n",
                context->queueName, GetLastError());
            delete worker;   // the thread never started, so the worker is still ours; closes the device
        }
    }
}
