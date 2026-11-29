#include "TcpListener.h"

// TODO: Implement listening and accepting TCP sockets.
TcpListener::TcpListener() : socketHandle(INVALID_SOCKET) {}
TcpListener::~TcpListener() { Close(); }
bool TcpListener::Listen(uint16_t port) { (void)port; return false; }
uint16_t TcpListener::GetPort() const { return 0; }
bool TcpListener::Accept(TcpConnection* outConnection) { (void)outConnection; return false; }
void TcpListener::Close()
{
    if (socketHandle != INVALID_SOCKET)
    {
        closesocket(socketHandle);
        socketHandle = INVALID_SOCKET;
    }
}