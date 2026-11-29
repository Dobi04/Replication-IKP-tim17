#pragma once

#include <stdint.h>
#include <winsock2.h>

/** @brief TCP connection socket. Owns a socket */
class TcpConnection
{
public:
    /** @brief Construct a closed connection. */
    TcpConnection();
    /** @brief Close the connection. */
    ~TcpConnection();
    TcpConnection(const TcpConnection&) = delete;
    TcpConnection& operator=(const TcpConnection&) = delete;

    /** @brief Connect to a host and port. */
    bool Connect(const char* host, uint16_t port);
    /** @brief Take ownership of an already connected socket (used by TcpListener::Accept). */
    bool Attach(SOCKET socketHandle);
    /** @brief Return true while the connection owns an open socket. */
    bool IsOpen() const;
    /** @brief Send all bytes in a buffer. */
    bool SendAll(const uint8_t* buffer, uint32_t length);
    /** @brief Receive exactly the requested byte count. */
    bool RecvAll(uint8_t* buffer, uint32_t length);
    /** @brief Close the connection. */
    void Close();
private:
    SOCKET socketHandle;
};