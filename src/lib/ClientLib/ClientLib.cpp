#include "Common/Constants.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "Common/QueueName.h"
#include "Common/Sync.h"
#include "Net/FrameIO.h"
#include "Net/SocketInit.h"
#include "Net/TcpConnection.h"

#include <stdlib.h>
#include <string.h>

#include "ClientLib.h"   // last: it removes the Windows SendMessage macro defined by the headers above

/** @brief Environment variable with the OriginalMaster host; default is the local machine. */
#define ORIGINAL_HOST_ENV "REPLICATION_ORIGINAL_HOST"
/** @brief OriginalMaster host used when ORIGINAL_HOST_ENV is not set. */
#define DEFAULT_ORIGINAL_HOST "127.0.0.1"
/** @brief Buffer size for the host name or IP address read from the environment. */
#define HOST_NAME_CAPACITY 256

// The reply buffer is sized for CONNECT_REPLY; ReadFrame must also fit an ERROR_MSG body in it.
static_assert(ERROR_BODY_SIZE <= CONNECT_REPLY_BODY_SIZE, "reply buffer must fit ERROR_MSG");

/** @brief Winsock reference held by the library; created on first Connect, released at exit. */
static SocketInit& LibrarySockets()
{
    static SocketInit sockets;
    return sockets;
}

/** @brief Serializes Connect and SendMessage, which share the queue connection. */
static CriticalSection& ConnectionLock()
{
    static CriticalSection lock;
    return lock;
}

/** @brief Connection to the queue process. Created after LibrarySockets, so it is closed before WSACleanup. */
static TcpConnection& QueueConnection()
{
    static TcpConnection connection;
    return connection;
}

/**
 * @brief Copy the OriginalMaster host into the caller's buffer: the environment variable if set,
 * otherwise DEFAULT_ORIGINAL_HOST (also when the value is empty or does not fit).
 */
static void ReadOriginalHost(char* host, size_t capacity)
{
    size_t length = 0;
    if (getenv_s(&length, host, capacity, ORIGINAL_HOST_ENV) != 0 || length == 0)
    {
        strcpy_s(host, capacity, DEFAULT_ORIGINAL_HOST);
    }
}

/** @brief Ask OriginalMaster for the queue process port; false on network error, ERROR_MSG or bad reply. */
static bool RequestQueuePort(const char* host, const char* queueName, uint16_t* port)
{
    TcpConnection master;   // short-lived: closed when this function returns
    if (!master.Connect(host, ORIGINAL_MASTER_PORT))
    {
        return false;
    }

    QueueNameBody request;
    memset(&request, 0, sizeof(request));
    if (strcpy_s(request.queueName, sizeof(request.queueName), queueName) != 0)
    {
        return false;
    }

    uint8_t requestBytes[CONNECT_BODY_SIZE];
    if (!SerializeQueueNameBody(&request, requestBytes) ||
        !WriteFrame(&master, (uint8_t)MessageType::CONNECT, requestBytes, sizeof(requestBytes)))
    {
        return false;
    }

    FrameHeader header;
    uint8_t replyBytes[CONNECT_REPLY_BODY_SIZE];
    if (!ReadFrame(&master, &header, replyBytes, sizeof(replyBytes)))
    {
        return false;
    }
    if (header.type != (uint8_t)MessageType::CONNECT_REPLY || header.bodyLength != CONNECT_REPLY_BODY_SIZE)
    {
        return false;   // ERROR_MSG or an unexpected frame
    }

    PortBody reply;
    if (!DeserializePortBody(replyBytes, &reply) || reply.port == 0)
    {
        return false;
    }
    *port = reply.port;
    return true;
}

bool Connect(const char* queueName)
{
    if (!IsValidQueueName(queueName) || !LibrarySockets().IsInitialized())
    {
        return false;
    }

    ScopedLock<CriticalSection> guard(ConnectionLock());
    TcpConnection& queue = QueueConnection();
    queue.Close();   // a new Connect always replaces the previous queue connection

    char host[HOST_NAME_CAPACITY];
    ReadOriginalHost(host, sizeof(host));

    uint16_t port = 0;
    if (!RequestQueuePort(host, queueName, &port))
    {
        return false;
    }
    return queue.Connect(host, port);
}

// SendMessage copies the caller's DataBody field by field, so the in-memory layout only matters for the size check.
static_assert(sizeof(DataBody) == DATA_BODY_SIZE, "SendMessage expects messageSize == sizeof(DataBody)");

bool SendMessage(const void* message, int messageSize)
{
    if (message == NULL || messageSize != (int)sizeof(DataBody))
    {
        return false;
    }

    // The queue process assigns the real messageId; the device's value is sent but ignored.
    uint8_t bytes[DATA_BODY_SIZE];
    if (!SerializeDataBody(static_cast<const DataBody*>(message), bytes))
    {
        return false;
    }

    ScopedLock<CriticalSection> guard(ConnectionLock());
    TcpConnection& queue = QueueConnection();
    if (!queue.IsOpen())
    {
        return false;   // Connect was not called or did not succeed
    }
    if (!WriteFrame(&queue, (uint8_t)MessageType::DEVICE_DATA, bytes, sizeof(bytes)))
    {
        queue.Close();   // a partly written frame leaves the stream out of sync; Connect again to retry
        return false;
    }
    return true;
}

bool GetMessages(void** outMessages, int* outCount)
{
    if (outMessages == NULL || outCount == NULL)
    {
        return false;
    }

    *outMessages = NULL;
    *outCount = 0;
    return true;
}

void FreeMessages(void* messages)
{
    free(messages);
}