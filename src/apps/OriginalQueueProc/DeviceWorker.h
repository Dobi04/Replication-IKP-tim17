#pragma once

#include "Common/Sync.h"
#include "Net/TcpConnection.h"

struct QueueProcContext;

/**
 * @brief Worker for one connected device: one object and one thread per device connection.
 *
 * Handshake (contract section 13.5): the first frame must be CONNECT with this process's queue name. The
 * device gets CONNECT_REPLY with this process's port once the queue is synchronized; before that it gets
 * BUSY and the connection is closed. Anything else gets ERROR_MSG(ERR_BAD_FRAME) and is closed.
 *
 * GET_MESSAGES: relays the Copy's RESPONSE packets to the device one by one (GetMessagesRelay). If the Copy
 * is not connected or the link breaks, the device gets ERROR_MSG(ERR_PEER_UNAVAILABLE) and stays connected.
 *
 * DEVICE_DATA (DataBody, 24 B): ignores the incoming messageId and puts a copy of the
 * measurement into the pending queue, which assigns the real messageId and writes the durable
 * DATA record before the message can be sent. When the queue is full the
 * worker waits, so the device is slowed down by TCP instead of messages being dropped.
 * A frame of another type or size gets ERROR_MSG(ERR_BAD_FRAME) and the connection is closed.
 * If the measurement cannot be written to the LocalLog, it is not queued: the device gets
 * ERROR_MSG(ERR_UNKNOWN) and the connection is closed.
 *
 * Ownership: AcceptThread allocates the worker with new and accepts the connection into it.
 * After a successful Start the worker's own thread owns the object and deletes it when the
 * device disconnects; after a failed Start the caller still owns it.
 */
class DeviceWorker
{
public:
    /** @brief Construct a worker for the given queue; the connection is accepted into Connection(). */
    explicit DeviceWorker(QueueProcContext* context);
    DeviceWorker(const DeviceWorker&) = delete;
    DeviceWorker& operator=(const DeviceWorker&) = delete;

    /** @brief Return the connection object to accept the device into; owned by the worker. */
    TcpConnection* Connection();

    /**
     * @brief Start the worker thread (detached). On success the thread owns and deletes this object.
     * @return false if the thread cannot be created; the caller must then delete the worker.
     */
    bool Start();

private:
    static DWORD WINAPI ThreadMain(LPVOID parameter);
    /** @brief Serve the device until it disconnects or sends an invalid frame. */
    void Run();
    /** @brief Check the first frame and answer it. @return true if the device may be served. */
    bool Handshake();
    /** @brief Store one DEVICE_DATA body. @return false if the connection must be closed. */
    bool HandleDeviceData(const uint8_t* bytes);
    /** @brief Relay all stored messages of the Copy. @return false if the connection must be closed. */
    bool HandleGetMessages();
    /** @brief Send ERROR_MSG(errorCode) to the device and log a failed send. @return false if it failed. */
    bool ReplyError(uint16_t errorCode);

    QueueProcContext* context_;
    TcpConnection connection_;
};
