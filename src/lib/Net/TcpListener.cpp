#include "TcpListener.h"

#pragma comment(lib, "ws2_32.lib")

TcpListener::TcpListener() : socketHandle(INVALID_SOCKET)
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

void TcpListener::Close()
{
    if (socketHandle != INVALID_SOCKET)
    {
        if (shutdown(socketHandle, SD_BOTH) == SOCKET_ERROR)
        {
            OutputDebugStringA("shutdown failed while closing a TCP listener.\n");
        }
        if (closesocket(socketHandle) == SOCKET_ERROR)
        {
            OutputDebugStringA("closesocket failed while closing a TCP listener.\n");
        }
        socketHandle = INVALID_SOCKET;
    }
}
