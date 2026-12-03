#pragma once

#include <stdint.h>
#include <winsock2.h>
#include "TcpConnection.h"

/** @brief TCP listening socket. */
class TcpListener
{
public:
    /** @brief Construct a closed listener. */
    TcpListener();
    /** @brief Close the listener. */
    ~TcpListener();
    TcpListener(const TcpListener&) = delete;
    TcpListener& operator=(const TcpListener&) = delete;

    /** @brief Start listening; port 0 lets the OS choose. Returns false on socket setup failure. */
    bool Listen(uint16_t port);
    /** @brief Return the port the listener is bound to (needed after Listen(0)); 0 on error. */
    uint16_t GetPort() const;
    /** @brief Accept and transfer a socket to outConnection; returns false on error or after Close(). */
    bool Accept(TcpConnection* outConnection);
    /** @brief Close the owned listener and unblock pending Accept; no status is returned. */
    void Close();
private:
    SOCKET socketHandle;
};