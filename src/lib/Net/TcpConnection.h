#pragma once

#include <stdint.h>
#include <winsock2.h>

/** @brief TCP connection that owns its socket handle. */
class TcpConnection
{
public:
    /** @brief Construct a closed connection. */
    TcpConnection();
    /** @brief Close the connection. */
    ~TcpConnection();
    TcpConnection(const TcpConnection&) = delete;
    TcpConnection& operator=(const TcpConnection&) = delete;

    /** @brief Connect to a host and port; returns false on resolution or socket error. */
    bool Connect(const char* host, uint16_t port);
    /** @brief Take ownership of a connected socket; returns false if setup fails. */
    bool Attach(SOCKET socketHandle);
    /** @brief Return true while the connection owns an open socket; no resources are transferred. */
    bool IsOpen() const;
    /** @brief Send all caller-owned bytes; returns false on invalid input or socket error. */
    bool SendAll(const uint8_t* buffer, uint32_t length);
    /** @brief Receive exactly the requested bytes into caller-owned storage; false on error or close. */
    bool RecvAll(uint8_t* buffer, uint32_t length);
    /**
     * @brief Shut the connection down in both directions without releasing the socket handle.
     * A recv/send blocked in another thread returns with an error, but the handle stays valid,
     * so that thread never touches a closed (and possibly reused) handle. Call Close() later,
     * once no other thread uses the connection. Returns false if not open or shutdown fails.
     */
    bool Shutdown();
    /** @brief Close and release the owned socket; no status is returned. */
    void Close();
private:
    SOCKET socketHandle;
};