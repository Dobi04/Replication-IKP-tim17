#include "TcpListener.h"

#pragma comment(lib, "ws2_32.lib")

TcpListener::TcpListener() : socketHandle(INVALID_SOCKET), acceptEvent_(NULL)
{
}

TcpListener::~TcpListener()
{
    Close();
}

bool TcpListener::Listen(uint16_t port)
{
    Close();
    const SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET)
    {
        return false;
    }

    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port);
    if (bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR ||
        listen(listener, SOMAXCONN) == SOCKET_ERROR)
    {
        if (closesocket(listener) == SOCKET_ERROR)
        {
            OutputDebugStringA("closesocket failed after listener setup failed.\n");
        }
        return false;
    }

    socketHandle = listener;
    return true;
}

uint16_t TcpListener::GetPort() const
{
    if (socketHandle == INVALID_SOCKET)
    {
        return 0;
    }

    sockaddr_in address = {};
    int addressLength = sizeof(address);
    if (getsockname(socketHandle, reinterpret_cast<sockaddr*>(&address), &addressLength) == SOCKET_ERROR)
    {
        return 0;
    }
    return ntohs(address.sin_port);
}

bool TcpListener::Accept(TcpConnection* outConnection)
{
    if (socketHandle == INVALID_SOCKET || outConnection == NULL)
    {
        return false;
    }

    const SOCKET accepted = accept(socketHandle, NULL, NULL);
    if (accepted == INVALID_SOCKET)
    {
        return false;
    }
    return outConnection->Attach(accepted);
}

HANDLE TcpListener::AcceptEvent()
{
    if (socketHandle == INVALID_SOCKET || acceptEvent_ != NULL)
    {
        return acceptEvent_;
    }
    HANDLE created = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (created == NULL)
    {
        return NULL;
    }
    if (WSAEventSelect(socketHandle, created, FD_ACCEPT) == SOCKET_ERROR)
    {
        (void)CloseHandle(created);
        return NULL;
    }
    acceptEvent_ = created;
    return acceptEvent_;
}

AcceptResult TcpListener::TryAccept(TcpConnection* outConnection)
{
    if (socketHandle == INVALID_SOCKET || acceptEvent_ == NULL || outConnection == NULL)
    {
        return ACCEPT_FAILED;
    }
    // Reset before accept: accept sets the event again if another connection is waiting.
    if (!ResetEvent(acceptEvent_))
    {
        return ACCEPT_FAILED;
    }
    const SOCKET accepted = accept(socketHandle, NULL, NULL);
    if (accepted == INVALID_SOCKET)
    {
        return WSAGetLastError() == WSAEWOULDBLOCK ? ACCEPT_NONE : ACCEPT_FAILED;
    }
    // The event selection must be cleared first: while it is active the socket cannot be made blocking.
    u_long blocking = 0;
    if (WSAEventSelect(accepted, NULL, 0) == SOCKET_ERROR ||
        ioctlsocket(accepted, FIONBIO, &blocking) == SOCKET_ERROR)
    {
        if (closesocket(accepted) == SOCKET_ERROR)
        {
            OutputDebugStringA("closesocket failed for an accepted socket.\n");
        }
        return ACCEPT_FAILED;
    }
    return outConnection->Attach(accepted) ? ACCEPT_OK : ACCEPT_FAILED;
}

void TcpListener::Close()
{
    if (socketHandle != INVALID_SOCKET)
    {
        if (closesocket(socketHandle) == SOCKET_ERROR)
        {
            OutputDebugStringA("closesocket failed while closing a TCP listener.\n");
        }
        socketHandle = INVALID_SOCKET;
    }
    if (acceptEvent_ != NULL)
    {
        if (!CloseHandle(acceptEvent_))
        {
            OutputDebugStringA("CloseHandle failed for an accept event.\n");
        }
        acceptEvent_ = NULL;
    }
}
