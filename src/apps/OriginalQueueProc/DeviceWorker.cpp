#include "DeviceWorker.h"

#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "Net/FrameIO.h"
#include "QueueProcContext.h"

#include <stdio.h>
#include <string.h>

/** @brief Send ERROR_MSG(errorCode) to the device; the caller logs a failure. */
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

bool DeviceWorker::IsStopping()
{
    return context_->devicesStop.Wait(0) == WAIT_OBJECT_0;
}

bool DeviceWorker::ReplyError(uint16_t errorCode)
{
    if (!SendError(&connection_, errorCode))
    {
        if (IsStopping())
        {
            return false;   // expected: the shutdown ends every send
        }
        printf("[OriginalQueueProc %s] failed to send ERROR_MSG to a device\n", context_->queueName);
        return false;
    }
    return true;
}

bool DeviceWorker::Handshake()
{
    FrameHeader header;
    uint8_t bytes[CONNECT_BODY_SIZE];
    if (!ReadFrame(&connection_, &header, bytes, sizeof(bytes)))
    {
        return false;   // the device disconnected, or sent a broken/oversized frame
    }

    QueueNameBody request;
    if (header.type != (uint8_t)MessageType::CONNECT || header.bodyLength != CONNECT_BODY_SIZE ||
        !DeserializeQueueNameBody(bytes, &request) || strcmp(request.queueName, context_->queueName) != 0)
    {
        (void)ReplyError(ERR_BAD_FRAME);
        return false;
    }

    if (!context_->integrity.IsSynchronized())
    {
        if (!WriteFrame(&connection_, (uint8_t)MessageType::BUSY, NULL, 0))
        {
            printf("[OriginalQueueProc %s] failed to send BUSY to a device\n", context_->queueName);
        }
        return false;   // the device repeats the whole Connect after BUSY_RETRY_DELAY_MS
    }

    PortBody reply;
    reply.port = context_->devicePort;
    uint8_t replyBytes[CONNECT_REPLY_BODY_SIZE];
    return SerializePortBody(&reply, replyBytes) &&
           WriteFrame(&connection_, (uint8_t)MessageType::CONNECT_REPLY, replyBytes, sizeof(replyBytes));
}

bool DeviceWorker::HandleDeviceData(const uint8_t* bytes)
{
    DataBody measurement;
    if (!DeserializeDataBody(bytes, &measurement))
    {
        (void)ReplyError(ERR_BAD_FRAME);
        return false;
    }

    // Assigns the messageId, writes and flushes the DATA record, then queues the measurement;
    // waits while the queue is full. With INFINITE it fails only if the LocalLog append fails, or if the
    // process shuts down while the queue is full.
    if (!context_->pending.Enqueue(measurement, INFINITE, NULL))
    {
        if (IsStopping() && !context_->log.IsFailed())
        {
            // No slot, so no DATA record either: the log may hold at most PENDING_QUEUE_CAPACITY pending messages.
            printf("[OriginalQueueProc %s] shutting down with a full queue: one measurement of device %u was "
                "not stored\n", context_->queueName, (unsigned int)measurement.deviceNumber);
            return false;
        }
        printf("[OriginalQueueProc %s] cannot store a measurement durably; closing the device\n",
            context_->queueName);
        (void)ReplyError(ERR_UNKNOWN);
        return false;
    }
    (void)context_->senderWake.Set();   // the sender also polls, so a failed Set only delays it
    return true;
}

bool DeviceWorker::HandleGetMessages()
{
    RelayRequest* request = new RelayRequest();   // about 12 KB, one packet; deleted below
    bool deviceOk = true;
    bool finished = false;
    RelayStatus status = context_->relay.Request(request);
    if (status == RELAY_OK)
    {
        (void)context_->senderWake.Set();   // the sender sends GET_MESSAGES; it also polls
    }
    while (status == RELAY_OK && deviceOk && !finished)
    {
        status = context_->relay.Next(request);
        if (status == RELAY_OK)
        {
            deviceOk = WriteFrame(&connection_, (uint8_t)MessageType::RESPONSE, request->body, request->length);
            finished = request->isLast;
            context_->relay.Release(request);
        }
    }
    context_->relay.Cancel(request);   // no effect if the transfer has ended
    delete request;

    if (status == RELAY_PEER_UNAVAILABLE)
    {
        // Sent between two complete frames, so the stream stays in sync and the device can go on.
        return ReplyError(ERR_PEER_UNAVAILABLE);
    }
    if (status == RELAY_STOPPED)
    {
        return false;
    }
    if (status != RELAY_OK)
    {
        printf("[OriginalQueueProc %s] GET_MESSAGES stopped: %s\n", context_->queueName,
            status == RELAY_DEVICE_TOO_SLOW ? "the device does not read fast enough" : "wait failed");
        (void)ReplyError(ERR_UNKNOWN);
        return false;
    }
    return deviceOk;
}

void DeviceWorker::Run()
{
    Serve();
    connection_.Close();   // now, not when the accept thread gets to deleting the worker
}

void DeviceWorker::Serve()
{
    if (!Handshake())
    {
        return;
    }
    for (;;)
    {
        FrameHeader header;
        uint8_t bytes[CONNECT_BODY_SIZE];   // also fits a repeated CONNECT, which gets an ERROR_MSG
        if (!ReadFrame(&connection_, &header, bytes, sizeof(bytes)))
        {
            return;   // the device disconnected, or sent a broken/oversized frame
        }

        bool keep = false;
        if (header.type == (uint8_t)MessageType::DEVICE_DATA && header.bodyLength == DATA_BODY_SIZE)
        {
            keep = HandleDeviceData(bytes);
        }
        else if (header.type == (uint8_t)MessageType::GET_MESSAGES && header.bodyLength == 0)
        {
            keep = HandleGetMessages();
        }
        else
        {
            (void)ReplyError(ERR_BAD_FRAME);
        }
        if (!keep)
        {
            return;
        }
    }
}
