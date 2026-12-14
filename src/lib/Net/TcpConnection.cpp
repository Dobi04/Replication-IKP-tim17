#include "TcpConnection.h"

#include <ws2tcpip.h>
#include <stdio.h>

#pragma comment(lib, "ws2_32.lib")

TcpConnection::TcpConnection() : socketHandle(INVALID_SOCKET)
{
}

TcpConnection::~TcpConnection()
{
    Close();
}

bool TcpConnection::Connect(const char* host, uint16_t port)
{
    Close();
    if (host == NULL)
    {
        return false;
    }

    char service[6];
    if (sprintf_s(service, sizeof(service), "%u", static_cast<unsigned int>(port)) < 0)
    {
        return false;
    }

    ADDRINFOA hints = {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    ADDRINFOA* addresses = NULL;
    if (getaddrinfo(host, service, &hints, &addresses) != 0)
    {
        return false;
    }

    for (ADDRINFOA* address = addresses; address != NULL; address = address->ai_next)
    {
        const SOCKET candidate = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (candidate == INVALID_SOCKET)
        {
            continue;
        }

        const BOOL noDelay = TRUE;
        if (setsockopt(candidate, IPPROTO_TCP, TCP_NODELAY,
            reinterpret_cast<const char*>(&noDelay), sizeof(noDelay)) == SOCKET_ERROR)
        {
            if (closesocket(candidate) == SOCKET_ERROR)
            {
                OutputDebugStringA("closesocket failed for a connection candidate.\n");
            }
            continue;
        }

        if (connect(candidate, address->ai_addr, static_cast<int>(address->ai_addrlen)) != SOCKET_ERROR)
        {
            socketHandle = candidate;
            break;
        }

        if (closesocket(candidate) == SOCKET_ERROR)
        {
            OutputDebugStringA("closesocket failed for a connection candidate.\n");
        }
    }

    freeaddrinfo(addresses);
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

bool TcpConnection::SendAll(const uint8_t* buffer, uint32_t length)
{
    if (!IsOpen())
    {
        return false;
    }
    if (length == 0)
    {
        return true;
    }
    if (buffer == NULL)
    {
        return false;
    }

    uint32_t sentTotal = 0;
    while (sentTotal < length)
    {
        const uint32_t remaining = length - sentTotal;
        const int chunkLength = remaining > 0x7FFFFFFFu
            ? 0x7FFFFFFF
            : static_cast<int>(remaining);
        const int sent = send(socketHandle,
            reinterpret_cast<const char*>(buffer + sentTotal), chunkLength, 0);
        if (sent == SOCKET_ERROR || sent == 0)
        {
            return false;
        }
        sentTotal += static_cast<uint32_t>(sent);
    }
    return true;
}

bool TcpConnection::RecvAll(uint8_t* buffer, uint32_t length)
{
    if (!IsOpen())
    {
        return false;
    }
    if (length == 0)
    {
        return true;
    }
    if (buffer == NULL)
    {
        return false;
    }

    uint32_t receivedTotal = 0;
    while (receivedTotal < length)
    {
        const uint32_t remaining = length - receivedTotal;
        const int chunkLength = remaining > 0x7FFFFFFFu
            ? 0x7FFFFFFF
            : static_cast<int>(remaining);
        const int received = recv(socketHandle,
            reinterpret_cast<char*>(buffer + receivedTotal), chunkLength, 0);
        if (received == SOCKET_ERROR || received == 0)
        {
            return false;
        }
        receivedTotal += static_cast<uint32_t>(received);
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
