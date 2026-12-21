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
 * Shutdown: the connection uses devicesStop as its cancel event, so a blocked receive or send ends at once;
 * PendingQueue::StopProducers and GetMessagesRelay::Stop end the other waits. A measurement that was read
 * completely is still stored if the pending queue has a free slot.
 *
 * Ownership: AcceptThread allocates the worker with new and accepts the connection into it. After a successful
 * WorkerList::Start the list owns it, and joins the thread before it deletes the worker.
 */
class DeviceWorker : public JoinableWorker
{
public:
    /** @brief Construct a worker for the given queue; the connection is accepted into Connection(). */
    explicit DeviceWorker(QueueProcContext* context);

    /** @brief Return the connection object to accept the device into; owned by the worker. */
    TcpConnection* Connection();

protected:
    /** @brief Thread body: Serve, then close the connection. */
    void Run() override;

private:
    /** @brief Serve the device until it disconnects, sends an invalid frame, or the process shuts down. */
    void Serve();
    /** @brief Return true once the device workers must end. */
    bool IsStopping();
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
