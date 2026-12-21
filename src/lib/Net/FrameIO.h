#pragma once

#include <stdint.h>
#include "Common/Protocol.h"
#include "TcpConnection.h"

/**
 * @brief Write a complete protocol frame; buffers remain caller-owned.
 * Returns false for invalid arguments, an invalid frame, or a send failure.
 * Concurrent writes on one connection require external locking.
 */
bool WriteFrame(TcpConnection* connection, uint8_t type, const uint8_t* body, uint32_t bodyLength);
/**
 * @brief Read one complete protocol frame into caller-owned storage.
 * Returns false on invalid arguments, invalid/incomplete frames, or receive failure.
 * After false, the stream is out of sync and the caller must close the connection.
 */
bool ReadFrame(TcpConnection* connection, FrameHeader* header, uint8_t* bodyBuffer, uint32_t bufferCapacity);