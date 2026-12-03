#include "SocketInit.h"

#pragma comment(lib, "ws2_32.lib")

SocketInit::SocketInit() : initialized(false)
{
    WSADATA data;
    initialized = WSAStartup(MAKEWORD(2, 2), &data) == 0;
}

SocketInit::~SocketInit()
{
    if (initialized && WSACleanup() == SOCKET_ERROR)
    {
        OutputDebugStringA("WSACleanup failed.\n");
    }
}

bool SocketInit::IsInitialized() const
{
    return initialized;
}
