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

    /** @brief Start listening on a port; port 0 lets the OS choose a free port. */
    bool Listen(uint16_t port);
    /** @brief Return the port the listener is bound to (needed after Listen(0)); 0 on error. */
    uint16_t GetPort() const;
    /** @brief Wait for one connection and hand it over to outConnection. False on error or after Close(). */
    bool Accept(TcpConnection* outConnection);
    /** @brief Close the listening socket; this unblocks a pending Accept (graceful shutdown). */
    void Close();
private:
    SOCKET socketHandle;
};