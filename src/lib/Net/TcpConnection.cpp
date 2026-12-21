#include "TcpConnection.h"

#include <ws2tcpip.h>
#include <string.h>

#pragma comment(lib, "ws2_32.lib")

/** @brief Most addresses of one host name that Connect tries. */
#define MAX_RESOLVED_ADDRESSES 8
/** @brief Capacity (in wide characters) of a host name. */
#define HOST_NAME_CAPACITY 256

TcpConnection::TcpConnection()
    : socketHandle(INVALID_SOCKET),
      cancelEvent_(NULL),
      deadline_(0),
      sendEvent_(NULL),
      recvEvent_(NULL)
{
}

TcpConnection::~TcpConnection()
{
    Close();
    if (sendEvent_ != NULL && !CloseHandle(sendEvent_))
    {
        OutputDebugStringA("CloseHandle failed for a send event.\n");
    }
    if (recvEvent_ != NULL && !CloseHandle(recvEvent_))
    {
        OutputDebugStringA("CloseHandle failed for a receive event.\n");
    }
}

bool TcpConnection::EnsureEvents()
{
    if (sendEvent_ == NULL)
    {
        sendEvent_ = CreateEventW(NULL, TRUE, FALSE, NULL);
    }
    if (recvEvent_ == NULL)
    {
        recvEvent_ = CreateEventW(NULL, TRUE, FALSE, NULL);
    }
    return sendEvent_ != NULL && recvEvent_ != NULL;
}

bool TcpConnection::SetCancelEvent(HANDLE cancelEvent)
{
    if (cancelEvent != NULL && !EnsureEvents())
    {
        return false;
    }
    cancelEvent_ = cancelEvent;
    return true;
}

bool TcpConnection::SetTimeout(DWORD timeoutMs)
{
    if (timeoutMs == INFINITE)
    {
        deadline_ = 0;
        return true;
    }
    if (!EnsureEvents())
    {
        return false;
    }
    deadline_ = GetTickCount64() + timeoutMs;
    return true;
}

bool TcpConnection::IsLimited() const
{
    return cancelEvent_ != NULL || deadline_ != 0;
}

bool TcpConnection::WaitLimited(HANDLE ioEvent) const
{
    DWORD timeout = INFINITE;
    if (deadline_ != 0)
    {
        ULONGLONG now = GetTickCount64();
        timeout = now >= deadline_ ? 0 : (DWORD)(deadline_ - now);
    }
    HANDLE handles[2] = { ioEvent, cancelEvent_ };
    return WaitForMultipleObjects(cancelEvent_ != NULL ? 2 : 1, handles, FALSE, timeout) == WAIT_OBJECT_0;
}

/**
 * @brief Take one extra Winsock reference, once per process, that is released only by the process exit.
 * After GetAddrInfoExCancel a thread-pool thread of Windows can still be finishing the query although its event
 * is already set. If the last WSACleanup runs in that moment, that thread uses freed memory and the process
 * crashes (reproduced with a program that calls only these functions). There is nothing to wait for, so the
 * library must stay loaded. Only needed when the name query of a slow name service was really cancelled.
 */
static void KeepWinsockLoaded()
{
    static volatile LONG taken = 0;
    WSADATA data;
    if (InterlockedExchange(&taken, 1) == 0 && WSAStartup(MAKEWORD(2, 2), &data) != 0)
    {
        OutputDebugStringA("WSAStartup failed before cancelling a name query.\n");
    }
}

uint32_t TcpConnection::Resolve(const char* host, sockaddr_in* addresses, uint32_t capacity)
{
    memset(addresses, 0, capacity * sizeof(addresses[0]));
    addresses[0].sin_family = AF_INET;
    if (inet_pton(AF_INET, host, &addresses[0].sin_addr) == 1)
    {
        return 1;   // an IP address needs no name service
    }

    wchar_t wideHost[HOST_NAME_CAPACITY];
    if (MultiByteToWideChar(CP_ACP, 0, host, -1, wideHost, HOST_NAME_CAPACITY) == 0)
    {
        return 0;   // does not fit
    }
    ADDRINFOEXW hints = {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    ADDRINFOEXW* found = NULL;
    INT result = 0;
    if (!IsLimited())
    {
        result = GetAddrInfoExW(wideHost, NULL, NS_ALL, NULL, &hints, &found, NULL, NULL, NULL, NULL);
    }
    else
    {
        // A name service can take many seconds, so the query must be cancellable.
        OVERLAPPED overlapped = {};
        overlapped.hEvent = recvEvent_;
        HANDLE query = NULL;
        if (!ResetEvent(recvEvent_))
        {
            return 0;
        }
        result = GetAddrInfoExW(wideHost, NULL, NS_ALL, NULL, &hints, &found, NULL, &overlapped, NULL, &query);
        if (result == WSA_IO_PENDING)
        {
            if (!WaitLimited(recvEvent_))
            {
                KeepWinsockLoaded();
                (void)GetAddrInfoExCancel(&query);   // fails only if the query has just finished
            }
            // overlapped and found must stay valid until the query has really ended.
            (void)WaitForSingleObject(recvEvent_, INFINITE);
            result = GetAddrInfoExOverlappedResult(&overlapped);
        }
    }

    uint32_t count = 0;
    if (result == NO_ERROR)
    {
        for (ADDRINFOEXW* entry = found; entry != NULL && count < capacity; entry = entry->ai_next)
        {
            if (entry->ai_family == AF_INET && entry->ai_addrlen == sizeof(sockaddr_in))
            {
                memcpy(&addresses[count++], entry->ai_addr, sizeof(sockaddr_in));
            }
        }
    }
    if (found != NULL)
    {
        FreeAddrInfoExW(found);
    }
    return count;
}

bool TcpConnection::ConnectSocket(SOCKET candidate, const sockaddr_in* address)
{
    const sockaddr* target = reinterpret_cast<const sockaddr*>(address);
    if (!IsLimited())
    {
        return connect(candidate, target, sizeof(*address)) != SOCKET_ERROR;
    }

    // WSAEventSelect makes the socket non-blocking; both settings are undone below.
    if (!ResetEvent(recvEvent_) || WSAEventSelect(candidate, recvEvent_, FD_CONNECT) == SOCKET_ERROR)
    {
        return false;
    }
    if (connect(candidate, target, sizeof(*address)) == SOCKET_ERROR)
    {
        WSANETWORKEVENTS events;
        if (WSAGetLastError() != WSAEWOULDBLOCK || !WaitLimited(recvEvent_) ||
            WSAEnumNetworkEvents(candidate, recvEvent_, &events) == SOCKET_ERROR ||
            (events.lNetworkEvents & FD_CONNECT) == 0 || events.iErrorCode[FD_CONNECT_BIT] != 0)
        {
            return false;   // the caller closes the socket, which also ends a pending connect
        }
    }
    u_long blocking = 0;
    return WSAEventSelect(candidate, NULL, 0) != SOCKET_ERROR &&
           ioctlsocket(candidate, FIONBIO, &blocking) != SOCKET_ERROR;
}

bool TcpConnection::Connect(const char* host, uint16_t port)
{
    Close();
    if (host == NULL)
    {
        return false;
    }

    sockaddr_in addresses[MAX_RESOLVED_ADDRESSES];
    const uint32_t count = Resolve(host, addresses, MAX_RESOLVED_ADDRESSES);
    for (uint32_t i = 0; i < count && !IsOpen(); ++i)
    {
        addresses[i].sin_port = htons(port);
        const SOCKET candidate = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (candidate == INVALID_SOCKET)
        {
            continue;
        }
        const BOOL noDelay = TRUE;
        if (setsockopt(candidate, IPPROTO_TCP, TCP_NODELAY,
                reinterpret_cast<const char*>(&noDelay), sizeof(noDelay)) != SOCKET_ERROR &&
            ConnectSocket(candidate, &addresses[i]))
        {
            socketHandle = candidate;
        }
        else if (closesocket(candidate) == SOCKET_ERROR)
        {
            OutputDebugStringA("closesocket failed for a connection candidate.\n");
        }
    }
    return IsOpen();
}

bool TcpConnection::Attach(SOCKET handle)
{
    Close();
    if (handle == INVALID_SOCKET)
    {
        return false;
    }

    const BOOL noDelay = TRUE;
    if (setsockopt(handle, IPPROTO_TCP, TCP_NODELAY,
        reinterpret_cast<const char*>(&noDelay), sizeof(noDelay)) == SOCKET_ERROR)
    {
        if (closesocket(handle) == SOCKET_ERROR)
        {
            OutputDebugStringA("closesocket failed for an attached socket.\n");
        }
        return false;
    }

    socketHandle = handle;
    return true;
}

bool TcpConnection::IsOpen() const
{
    return socketHandle != INVALID_SOCKET;
}

uint32_t TcpConnection::TransferSome(bool isSend, uint8_t* buffer, uint32_t length)
{
    const uint32_t chunk = length > 0x7FFFFFFFu ? 0x7FFFFFFFu : length;
    if (!IsLimited())
    {
        const int done = isSend
            ? send(socketHandle, reinterpret_cast<const char*>(buffer), static_cast<int>(chunk), 0)
            : recv(socketHandle, reinterpret_cast<char*>(buffer), static_cast<int>(chunk), 0);
        return done == SOCKET_ERROR ? 0 : static_cast<uint32_t>(done);
    }

    // Checked first: with data always available the I/O would complete every time and hide the stop signal.
    if ((cancelEvent_ != NULL && WaitForSingleObject(cancelEvent_, 0) != WAIT_TIMEOUT) ||
        (deadline_ != 0 && GetTickCount64() >= deadline_))
    {
        return 0;
    }

    WSABUF data;
    data.buf = reinterpret_cast<char*>(buffer);
    data.len = chunk;
    WSAOVERLAPPED overlapped = {};
    overlapped.hEvent = isSend ? sendEvent_ : recvEvent_;
    DWORD transferred = 0;
    DWORD flags = 0;
    const int started = isSend
        ? WSASend(socketHandle, &data, 1, NULL, 0, &overlapped, NULL)
        : WSARecv(socketHandle, &data, 1, NULL, &flags, &overlapped, NULL);
    if (started == SOCKET_ERROR && WSAGetLastError() != WSA_IO_PENDING)
    {
        return 0;
    }
    if (WaitLimited(overlapped.hEvent))
    {
        return WSAGetOverlappedResult(socketHandle, &overlapped, &transferred, FALSE, &flags) ? transferred : 0;
    }
    // Cancelled or out of time. The system may use buffer and overlapped until the operation has ended.
    (void)CancelIoEx(reinterpret_cast<HANDLE>(socketHandle), &overlapped);   // fails if it has just finished
    (void)WSAGetOverlappedResult(socketHandle, &overlapped, &transferred, TRUE, &flags);
    return 0;
}

bool TcpConnection::SendAll(const uint8_t* buffer, uint32_t length)
{
    if (!IsOpen() || (length > 0 && buffer == NULL))
    {
        return false;
    }
    uint32_t sentTotal = 0;
    while (sentTotal < length)
    {
        // Sending only reads the buffer; the cast is needed because WSABUF is not const.
        const uint32_t sent = TransferSome(true, const_cast<uint8_t*>(buffer) + sentTotal, length - sentTotal);
        if (sent == 0)
        {
            return false;
        }
        sentTotal += sent;
    }
    return true;
}

bool TcpConnection::RecvAll(uint8_t* buffer, uint32_t length)
{
    if (!IsOpen() || (length > 0 && buffer == NULL))
    {
        return false;
    }
    uint32_t receivedTotal = 0;
    while (receivedTotal < length)
    {
        const uint32_t received = TransferSome(false, buffer + receivedTotal, length - receivedTotal);
        if (received == 0)
        {
            return false;   // error, limit, or the peer closed the connection
        }
        receivedTotal += received;
    }
    return true;
}

bool TcpConnection::Shutdown()
{
    if (!IsOpen())
    {
        return false;
    }
    // WSAENOTCONN: the peer already reset the connection; it is shut down either way.
    return shutdown(socketHandle, SD_BOTH) != SOCKET_ERROR || WSAGetLastError() == WSAENOTCONN;
}

void TcpConnection::Close()
{
    if (socketHandle != INVALID_SOCKET)
    {
        if (shutdown(socketHandle, SD_BOTH) == SOCKET_ERROR && WSAGetLastError() != WSAENOTCONN)
        {
            OutputDebugStringA("shutdown failed while closing a TCP connection.\n");
        }
        if (closesocket(socketHandle) == SOCKET_ERROR)
        {
            OutputDebugStringA("closesocket failed while closing a TCP connection.\n");
        }
        socketHandle = INVALID_SOCKET;
    }
}
