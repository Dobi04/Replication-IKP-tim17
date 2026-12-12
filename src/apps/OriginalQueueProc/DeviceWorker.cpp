#include "DeviceWorker.h"

#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "Net/FrameIO.h"
#include "QueueProcContext.h"

#include <stdio.h>

/** @brief Send ERROR_MSG(errorCode) to the device; failures are only logged by the caller. */
static bool SendError(TcpConnection* connection, uint16_t errorCode)
{
    ErrorBody body;
    body.errorCode = errorCode;
    uint8_t bytes[ERROR_BODY_SIZE];
    return SerializeErrorBody(&body, bytes) &&
           WriteFrame(connection, (uint8_t)MessageType::ERROR_MSG, bytes, sizeof(bytes));
}

DeviceWorker::DeviceWorker(QueueProcContext* context)
    : context_(context)
{
}

TcpConnection* DeviceWorker::Connection()
{
    return &connection_;
}

void DeviceWorker::Run()
{
    for (;;)
    {
        FrameHeader header;
        uint8_t bytes[DATA_BODY_SIZE];
        if (!ReadFrame(&connection_, &header, bytes, sizeof(bytes)))
        {
            return;   // the device disconnected, or sent a broken/oversized frame
        }

        DataBody measurement;
        if (header.type != (uint8_t)MessageType::DEVICE_DATA || header.bodyLength != DATA_BODY_SIZE ||
            !DeserializeDataBody(bytes, &measurement))
        {
            if (!SendError(&connection_, ERR_BAD_FRAME))
            {
                printf("[OriginalQueueProc %s] failed to send ERROR_MSG to a device\n", context_->queueName);
            }
            return;
        }

        // Assigns the messageId and copies the measurement; waits while the queue is full.
        if (!context_->pending.Enqueue(measurement, INFINITE, NULL))
        {
            printf("[OriginalQueueProc %s] failed to queue a measurement\n", context_->queueName);
            return;
        }
    }
}

DWORD WINAPI DeviceWorker::ThreadMain(LPVOID parameter)
{
    DeviceWorker* worker = static_cast<DeviceWorker*>(parameter);
    worker->Run();
    delete worker;   // also closes the device connection
    return 0;
}

bool DeviceWorker::Start()
{
    HANDLE thread = CreateThread(NULL, 0, ThreadMain, this, 0, NULL);
    if (thread == NULL)
    {
        return false;
    }
    CloseHandle(thread);   // detached: the thread deletes the worker when the device leaves
    return true;
}
