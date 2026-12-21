#pragma once

#include <stdint.h>
#include <winsock2.h>

/**
 * @brief TCP connection that owns its socket handle.
 *
 * Without limits every call blocks until it is done. SetCancelEvent and SetTimeout limit Connect, SendAll and
 * RecvAll: these calls then use overlapped I/O and also end when the event is set or the time is up. So a
 * thread blocked on a connection can be stopped without another thread touching its socket. After a limited
 * call fails, the stream may be out of sync: close the connection.
 * One thread may send while another one receives; the limits must be set before the connection is shared.
 */
class TcpConnection
{
public:
    /** @brief Construct a closed connection without limits. */
    TcpConnection();
    /** @brief Close the connection. */
    ~TcpConnection();
    TcpConnection(const TcpConnection&) = delete;
    TcpConnection& operator=(const TcpConnection&) = delete;

    /**
     * @brief End every current and later Connect, SendAll and RecvAll once cancelEvent is set.
     * @param cancelEvent Manual-reset event, not owned, must outlive its use here; NULL removes it.
     *        It stays set for the object, also after Close and a new Connect.
     * @return false if the internal events cannot be created (nothing is changed then).
     */
    bool SetCancelEvent(HANDLE cancelEvent);
    /**
     * @brief Give all following Connect, SendAll and RecvAll calls together timeoutMs from now.
     * INFINITE removes the limit; do that before a connection becomes idle.
     * @return false if the internal events cannot be created (nothing is changed then).
     */
    bool SetTimeout(DWORD timeoutMs);

    /** @brief Connect to a host and port; returns false on resolution or socket error, or at a limit. */
    bool Connect(const char* host, uint16_t port);
    /** @brief Take ownership of a connected socket; returns false if setup fails. */
    bool Attach(SOCKET socketHandle);
    /** @brief Return true while the connection owns an open socket; no resources are transferred. */
    bool IsOpen() const;
    /** @brief Send all caller-owned bytes; returns false on invalid input, socket error, or at a limit. */
    bool SendAll(const uint8_t* buffer, uint32_t length);
    /** @brief Receive exactly the requested bytes into caller-owned storage; false on error, close, or a limit. */
    bool RecvAll(uint8_t* buffer, uint32_t length);
    /**
     * @brief Shut the connection down in both directions without releasing the socket handle.
     * A recv blocked in another thread returns with an error, but the handle stays valid,
     * so that thread never touches a closed (and possibly reused) handle. Call Close() later,
     * once no other thread uses the connection. A send blocked on a peer that does not read needs
     * SetCancelEvent instead. Returns false if not open or shutdown fails.
     */
    bool Shutdown();
    /** @brief Close and release the owned socket; no status is returned. */
    void Close();
private:
    /** @brief Create sendEvent and recvEvent if they do not exist yet. */
    bool EnsureEvents();
    /** @brief Return true if a cancel event or a time limit is set. */
    bool IsLimited() const;
    /** @brief Wait for ioEvent, the cancel event or the time limit; true only for ioEvent. */
    bool WaitLimited(HANDLE ioEvent) const;
    /** @brief Resolve host to at most capacity IPv4 addresses; returns how many were found. */
    uint32_t Resolve(const char* host, sockaddr_in* addresses, uint32_t capacity);
    /** @brief Connect candidate to address, within the limits if there are any. */
    bool ConnectSocket(SOCKET candidate, const sockaddr_in* address);
    /** @brief One send (isSend) or receive of at most length bytes; returns the byte count, 0 on failure or close. */
    uint32_t TransferSome(bool isSend, uint8_t* buffer, uint32_t length);

    SOCKET socketHandle;
    HANDLE cancelEvent_;     // not owned
    ULONGLONG deadline_;     // GetTickCount64 value, 0 = no time limit
    HANDLE sendEvent_;       // manual reset, owned, created on demand: completion of a send
    HANDLE recvEvent_;       // manual reset, owned, created on demand: completion of a receive or connect
};
