#pragma once

#include <stdint.h>
#include <winsock2.h>
#include "TcpConnection.h"

/** @brief Result of TcpListener::TryAccept. */
enum AcceptResult
{
    ACCEPT_OK,
    ACCEPT_NONE,     // no connection is waiting
    ACCEPT_FAILED    // error; pause before trying again
};

/**
 * @brief TCP listening socket. Use either the blocking Accept, or AcceptEvent with TryAccept to wait for a
 * connection together with other handles (e.g. a stop event).
 */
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
    /**
     * @brief Switch to event mode and return the event that is set when a connection is waiting.
     * The listener owns the event and closes it in Close(). Accept must not be used afterwards.
     * @return NULL if not listening or on error.
     */
    HANDLE AcceptEvent();
    /**
     * @brief Accept one waiting connection without blocking (event mode). Call it after AcceptEvent was set; if
     * more connections are waiting, the event is set again. The accepted socket is a normal blocking one:
     * the event selection and non-blocking mode it inherits from the listener are removed.
     */
    AcceptResult TryAccept(TcpConnection* outConnection);
    /** @brief Close the owned listener and unblock pending Accept; no status is returned. */
    void Close();
private:
    SOCKET socketHandle;
    HANDLE acceptEvent_;   // manual reset, owned; NULL outside event mode
};
