#include "CopyLink.h"

#include "Common/Constants.h"
#include "Common/MessageTypes.h"
#include "Net/FrameIO.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** @brief Buffer size for the CopyMaster host name or IP address. */
#define COPY_HOST_CAPACITY 256

static_assert(PAIR_REPLY_TIMEOUT_MS > QUEUE_PROC_READY_TIMEOUT_MS, "CopyMaster may start a process first");
static_assert(ERROR_BODY_SIZE <= CONNECT_REPLY_BODY_SIZE, "reply buffer must fit ERROR_MSG");

/** @brief Copy the CopyMaster host into host: the environment variable if set, otherwise the default. */
static void ReadCopyHost(char* host, size_t capacity)
{
    size_t length = 0;
    if (getenv_s(&length, host, capacity, COPY_HOST_ENV) != 0 || length == 0)
    {
        strcpy_s(host, capacity, DEFAULT_COPY_HOST);
    }
}

/** @brief Ask CopyMaster for the Copy-QueueProc port of queueName; false on any error, ERROR_MSG or limit. */
static bool RequestCopyPort(const char* host, const char* queueName, HANDLE stopEvent, uint16_t* port)
{
    TcpConnection master;   // short-lived: CopyMaster answers one request and closes
    if (!master.SetCancelEvent(stopEvent) || !master.SetTimeout(COPY_CONNECT_TIMEOUT_MS) ||
        !master.Connect(host, COPY_MASTER_PORT) || !master.SetTimeout(PAIR_REPLY_TIMEOUT_MS))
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
        !WriteFrame(&master, (uint8_t)MessageType::PAIR_HELLO, requestBytes, sizeof(requestBytes)))
    {
        return false;
    }

    FrameHeader header;
    uint8_t replyBytes[CONNECT_REPLY_BODY_SIZE];
    if (!ReadFrame(&master, &header, replyBytes, sizeof(replyBytes)))
    {
        return false;
    }
    if (header.type != (uint8_t)MessageType::PAIR_HELLO_REPLY || header.bodyLength != CONNECT_REPLY_BODY_SIZE)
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

CopyLink::CopyLink()
    : stopEvent_(NULL),
      sessionStarted_(false, false),
      readerStopped_(false, false),
      broken_(1)   // no session yet
{
}

bool CopyLink::SetStopEvent(HANDLE stopEvent)
{
    stopEvent_ = stopEvent;
    return connection_.SetCancelEvent(stopEvent);
}

bool CopyLink::Pair(const char* queueName)
{
    if (queueName == NULL)
    {
        return false;
    }

    char host[COPY_HOST_CAPACITY];
    ReadCopyHost(host, sizeof(host));

    uint16_t port = 0;
    if (!RequestCopyPort(host, queueName, stopEvent_, &port))
    {
        return false;
    }
    // Copy-QueueProc runs on the same machine as the CopyMaster that started it.
    if (!connection_.SetTimeout(COPY_CONNECT_TIMEOUT_MS) || !connection_.Connect(host, port))
    {
        return false;
    }
    (void)connection_.SetTimeout(INFINITE);   // removing the limit cannot fail; the link may be idle for long

    printf("[OriginalQueueProc %s] paired with Copy-QueueProc %s:%u\n", queueName, host, (unsigned int)port);
    InterlockedExchange(&broken_, 0);
    if (!sessionStarted_.Set())   // the ACK thread may start reading only now
    {
        printf("[OriginalQueueProc %s] cannot wake the ACK thread: %lu\n", queueName, GetLastError());
        connection_.Close();      // the ACK thread never saw this session
        InterlockedExchange(&broken_, 1);
        return false;
    }
    return true;
}

bool CopyLink::SendData(const DataBody& body)
{
    uint8_t bytes[DATA_BODY_SIZE];
    return SerializeDataBody(&body, bytes) &&
           WriteFrame(&connection_, (uint8_t)MessageType::DATA, bytes, sizeof(bytes));
}

bool CopyLink::SendGetMessages()
{
    return WriteFrame(&connection_, (uint8_t)MessageType::GET_MESSAGES, NULL, 0);
}

void CopyLink::Disconnect()
{
    MarkBroken();
    // Ends a ReadFrame blocked in the ACK thread; if the peer already reset the connection there is
    // nothing to shut down and the ACK thread has failed (or will fail) its read anyway.
    (void)connection_.Shutdown();
    if (readerStopped_.Wait(INFINITE) != WAIT_OBJECT_0)
    {
        // Cannot happen with a valid event; never close a socket the ACK thread may still read.
        printf("[OriginalQueueProc] waiting for the ACK thread failed: %lu\n", GetLastError());
        return;
    }
    connection_.Close();
}

bool CopyLink::WaitSessionStarted(HANDLE stopEvent)
{
    HANDLE handles[2] = { sessionStarted_.Handle(), stopEvent };
    return WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0;
}

bool CopyLink::ReadFrame(FrameHeader* header, uint8_t* body, uint32_t capacity)
{
    return ::ReadFrame(&connection_, header, body, capacity);
}

void CopyLink::ReaderStopped()
{
    if (!readerStopped_.Set())
    {
        printf("[OriginalQueueProc] cannot signal that the ACK thread stopped: %lu\n", GetLastError());
    }
}

void CopyLink::MarkBroken()
{
    InterlockedExchange(&broken_, 1);
}

bool CopyLink::IsBroken() const
{
    // InterlockedCompareExchange with equal values is an atomic read with a full barrier.
    return InterlockedCompareExchange(const_cast<volatile LONG*>(&broken_), 0, 0) != 0;
}
