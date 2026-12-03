#pragma once

#include <winsock2.h>

/** @brief RAII-style wrapper for Winsock initialization and cleanup. */
class SocketInit
{
public:
    /** @brief Initialize Winsock; the object owns the successful startup reference. */
    SocketInit();
    /** @brief Release the successful startup reference; no status is returned. */
    ~SocketInit();
    /** @brief Return whether initialization succeeded; no resources are transferred. */
    bool IsInitialized() const;
    SocketInit(const SocketInit&) = delete;
    SocketInit& operator=(const SocketInit&) = delete;
private:
    bool initialized;
};