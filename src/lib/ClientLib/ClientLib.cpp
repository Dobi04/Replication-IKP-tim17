#include "Common/Constants.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "Common/QueueName.h"
#include "Common/Sync.h"
#include "Net/FrameIO.h"
#include "Net/SocketInit.h"
#include "Net/TcpConnection.h"

#include <limits.h>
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
static_assert(MASTER_REPLY_TIMEOUT_MS > 2 * QUEUE_PROC_READY_TIMEOUT_MS, "the master may start two processes first");
static_assert(ERROR_BODY_SIZE <= CONNECT_REPLY_BODY_SIZE, "reply buffer must fit ERROR_MSG");

/** @brief Winsock reference held by the library; created on first Connect, released at exit. */
static SocketInit& LibrarySockets()
{
    static SocketInit sockets;
    return sockets;
}

/** @brief Serializes Connect, SendMessage and GetMessages, which share the queue connection. */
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

/** @brief Send CONNECT with queueName on an open connection (to the master or to the queue process). */
static bool SendConnect(TcpConnection* connection, const char* queueName)
{
    QueueNameBody request;
    memset(&request, 0, sizeof(request));
    if (strcpy_s(request.queueName, sizeof(request.queueName), queueName) != 0)
    {
        return false;
    }
    uint8_t bytes[CONNECT_BODY_SIZE];
    return SerializeQueueNameBody(&request, bytes) &&
           WriteFrame(connection, (uint8_t)MessageType::CONNECT, bytes, sizeof(bytes));
}

/** @brief Result of one step of Connect. */
enum ConnectStep
{
    CONNECT_STEP_OK,
    CONNECT_STEP_BUSY,     // the queue process runs its integrity update: try again later
    CONNECT_STEP_FAILED    // network error, ERROR_MSG or an unexpected reply
};

/** @brief Read the reply to CONNECT: CONNECT_REPLY with a port, or BUSY. */
static ConnectStep ReadConnectReply(TcpConnection* connection, uint16_t* port)
{
    FrameHeader header;
    uint8_t bytes[CONNECT_REPLY_BODY_SIZE];
    if (!ReadFrame(connection, &header, bytes, sizeof(bytes)))
    {
        return CONNECT_STEP_FAILED;
    }
    if (header.type == (uint8_t)MessageType::BUSY && header.bodyLength == 0)
    {
        return CONNECT_STEP_BUSY;
    }
    PortBody reply;
    if (header.type != (uint8_t)MessageType::CONNECT_REPLY || header.bodyLength != CONNECT_REPLY_BODY_SIZE ||
        !DeserializePortBody(bytes, &reply) || reply.port == 0)
    {
        return CONNECT_STEP_FAILED;   // ERROR_MSG or an unexpected frame
    }
    *port = reply.port;
    return CONNECT_STEP_OK;
}

/** @brief Ask OriginalMaster for the queue process port. The connection to the master is closed on return. */
static ConnectStep RequestQueuePort(const char* host, const char* queueName, uint16_t* port)
{
    TcpConnection master;
    if (!master.SetTimeout(CLIENT_CONNECT_TIMEOUT_MS) || !master.Connect(host, ORIGINAL_MASTER_PORT) ||
        !master.SetTimeout(MASTER_REPLY_TIMEOUT_MS) || !SendConnect(&master, queueName))
    {
        return CONNECT_STEP_FAILED;
    }
    return ReadConnectReply(&master, port);
}

/**
 * @brief One whole Connect: master, TCP connection to the queue process, handshake on it (contract 13.5).
 * queue stays open only on CONNECT_STEP_OK.
 */
static ConnectStep ConnectOnce(TcpConnection* queue, const char* host, const char* queueName)
{
    uint16_t port = 0;
    ConnectStep step = RequestQueuePort(host, queueName, &port);
    if (step != CONNECT_STEP_OK)
    {
        return step;
    }

    step = CONNECT_STEP_FAILED;
    uint16_t confirmedPort = 0;
    if (queue->SetTimeout(CLIENT_CONNECT_TIMEOUT_MS) && queue->Connect(host, port) &&
        queue->SetTimeout(HANDSHAKE_REPLY_TIMEOUT_MS) && SendConnect(queue, queueName))
    {
        step = ReadConnectReply(queue, &confirmedPort);
        if (step == CONNECT_STEP_OK && confirmedPort != port)
        {
            step = CONNECT_STEP_FAILED;   // not the process the master told us about
        }
    }
    (void)queue->SetTimeout(INFINITE);   // removing the limit cannot fail; the device may now be idle
    if (step != CONNECT_STEP_OK)
    {
        queue->Close();
    }
    return step;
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

    ULONGLONG start = GetTickCount64();
    for (;;)
    {
        ConnectStep step = ConnectOnce(&queue, host, queueName);
        if (step != CONNECT_STEP_BUSY)
        {
            return step == CONNECT_STEP_OK;
        }
        if (GetTickCount64() - start + BUSY_RETRY_DELAY_MS > CONNECT_BUSY_TIMEOUT_MS)
        {
            return false;   // still not synchronized, e.g. the Copy side is down
        }
        Sleep(BUSY_RETRY_DELAY_MS);
    }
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

/** @brief Largest valid RESPONSE body: the header and a full packet of records. */
#define RESPONSE_BODY_MAX (RESPONSE_HEADER_SIZE + INTEGRITY_PACKET_MAX_RECORDS * DATA_BODY_SIZE)

/** @brief Messages collected from the RESPONSE packets; data is malloc-allocated. */
struct MessageArray
{
    DataBody* data;
    uint32_t count;
    uint32_t capacity;
};

/** @brief Append the records of one valid RESPONSE body; false if out of memory or more than INT_MAX records. */
static bool AppendRecords(MessageArray* messages, const uint8_t* body, uint32_t count)
{
    if (count > (uint32_t)INT_MAX - messages->count)
    {
        return false;   // outCount is an int
    }
    uint32_t needed = messages->count + count;
    if (needed > messages->capacity)
    {
        // Doubling keeps the number of reallocations small; needed <= INT_MAX, so this cannot overflow.
        uint32_t capacity = messages->capacity * 2 > needed ? messages->capacity * 2 : needed;
        DataBody* grown = (DataBody*)realloc(messages->data, (size_t)capacity * sizeof(DataBody));
        if (grown == NULL)
        {
            return false;   // messages->data is still valid and freed by the caller
        }
        messages->data = grown;
        messages->capacity = capacity;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        if (!DeserializeDataBody(body + RESPONSE_HEADER_SIZE + i * DATA_BODY_SIZE, &messages->data[messages->count + i]))
        {
            return false;
        }
    }
    messages->count = needed;
    return true;
}

/**
 * @brief Read RESPONSE packets until isLast and append their records to messages.
 * @param packet Work buffer of RESPONSE_BODY_MAX bytes.
 * @param inSync Receives true if the connection can still be used after a failure.
 * @return false on a network error, ERROR_MSG or an invalid packet.
 */
static bool ReadAllResponses(TcpConnection* queue, uint8_t* packet, MessageArray* messages, bool* inSync)
{
    *inSync = false;
    for (;;)
    {
        FrameHeader header;
        if (!ReadFrame(queue, &header, packet, RESPONSE_BODY_MAX))
        {
            return false;
        }
        if (header.type == (uint8_t)MessageType::ERROR_MSG && header.bodyLength == ERROR_BODY_SIZE)
        {
            // ERR_PEER_UNAVAILABLE ends the transfer between two frames and the queue process keeps the
            // connection; after every other error it closes it (contract 13.5).
            ErrorBody error;
            *inSync = DeserializeErrorBody(packet, &error) && error.errorCode == ERR_PEER_UNAVAILABLE;
            return false;
        }

        ResponseHeader response;
        if (header.type != (uint8_t)MessageType::RESPONSE || header.bodyLength < RESPONSE_HEADER_SIZE ||
            !DeserializeResponseHeader(packet, &response) ||
            response.count > INTEGRITY_PACKET_MAX_RECORDS || response.isLast > 1 ||
            header.bodyLength != RESPONSE_HEADER_SIZE + (uint32_t)response.count * DATA_BODY_SIZE ||
            !AppendRecords(messages, packet, response.count))
        {
            return false;
        }
        if (response.isLast == 1)
        {
            *inSync = true;
            return true;
        }
    }
}

bool GetMessages(void** outMessages, int* outCount)
{
    if (outMessages == NULL || outCount == NULL)
    {
        return false;
    }
    *outMessages = NULL;
    *outCount = 0;

    ScopedLock<CriticalSection> guard(ConnectionLock());
    TcpConnection& queue = QueueConnection();
    if (!queue.IsOpen())
    {
        return false;   // Connect was not called or did not succeed
    }

    uint8_t* packet = (uint8_t*)malloc(RESPONSE_BODY_MAX);   // freed below
    if (packet == NULL)
    {
        return false;
    }
    MessageArray messages = { NULL, 0, 0 };
    bool inSync = false;
    bool ok = WriteFrame(&queue, (uint8_t)MessageType::GET_MESSAGES, NULL, 0) &&
              ReadAllResponses(&queue, packet, &messages, &inSync);
    free(packet);
    if (!inSync)
    {
        queue.Close();   // unread or half-read packets may follow; Connect again to retry
    }
    if (!ok)
    {
        free(messages.data);   // never return a part of the messages
        return false;
    }

    *outMessages = messages.data;   // NULL if the Copy is empty; the caller frees it with FreeMessages
    *outCount = (int)messages.count;
    return true;
}

void FreeMessages(void* messages)
{
    free(messages);
}
