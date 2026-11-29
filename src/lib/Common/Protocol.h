#pragma once

#include <stdint.h>
#include "Constants.h"

/** @brief Fixed protocol frame header. */
struct FrameHeader
{
    uint8_t version;
    uint8_t type;
    uint32_t bodyLength;
};

/** @brief Device measurement payload. (24 bytes on the wire) */
struct DataBody
{
    uint64_t messageId;
    uint32_t deviceNumber;
    float current;
    float voltage;
    float power;
};

/** @brief Acknowledgement payload. */
struct AckBody
{
    uint64_t messageId;
};

/**
 * @brief CONNECT (device -> OriginalMaster) and PAIR_HELLO (OriginalQueueProc -> KopijaMaster).
 * Wire format: QUEUE_NAME_MAX bytes, zero padded, always null-terminated.
 */
struct QueueNameBody
{
	char queueName[QUEUE_NAME_MAX];
};

/**
 * @brief CONNECT_REPLY and PAIR_HELLO_REPLY: port of the queue process that is ready.
 * Wire format: 2 bytes, big-endian. A master never sends this before the process listens.
 */
struct PortBody
{
	uint16_t port;
};

/**
 * @brief Header of a RESPONSE frame (integrity update packet).
 * Wire format: count (2 B, big-endian), isLast (1 B, 0 or 1).
 * It is followed by exactly `count` DataBody records (24 B each), count <= INTEGRITY_PACKET_MAX_RECORDS.
 * The last packet has isLast = 1; an empty copy answers with one packet, count = 0, isLast = 1.
 */
struct ResponseHeader
{
	uint16_t count;
	uint8_t isLast;
};

/** @brief Error codes carried by ERROR_MSG */
enum ErrorCode : uint16_t
{
    ERR_UNKNOWN = 1,
    ERR_BAD_VERSION = 2,
    ERR_BAD_FRAME = 3,
    ERR_QUEUE_LAUNCH_FAILED = 4,
    ERR_PEER_UNAVAILABLE = 5
};

/** @brief ERROR_MSG payload (2 bytes, big-endian). */
struct ErrorBody
{
    uint16_t errorCode;
};

/*
 * Frames with an empty body (bodyLength = 0): BUSY and GET_MESSAGES.
 * DEVICE_DATA uses DataBody; messageId is ignored on receipt, the original queue process assigns it.
 */

/** @brief Serialize a frame header into a six-byte buffer. */
bool SerializeFrameHeader(const FrameHeader* header, uint8_t* buffer);
/** @brief Deserialize a frame header from a six-byte buffer. */
bool DeserializeFrameHeader(const uint8_t* buffer, FrameHeader* header);
/** @brief Serialize a DATA payload into a 24-byte buffer. */
bool SerializeDataBody(const DataBody* body, uint8_t* buffer);
/** @brief Deserialize a DATA payload from a 24-byte buffer. */
bool DeserializeDataBody(const uint8_t* buffer, DataBody* body);
/** @brief Serialize an ACK payload into an eight-byte buffer. */
bool SerializeAckBody(const AckBody* body, uint8_t* buffer);
/** @brief Deserialize an ACK payload from an eight-byte buffer. */
bool DeserializeAckBody(const uint8_t* buffer, AckBody* body);

/** @brief Serialize a queue name body into a QUEUE_NAME_MAX-byte buffer. */
bool SerializeQueueNameBody(const QueueNameBody* body, uint8_t* buffer);
/** @brief Deserialize a queue name body; fails if the name is not null-terminated. */
bool DeserializeQueueNameBody(const uint8_t* buffer, QueueNameBody* body);
/** @brief Serialize a port body into a two-byte buffer. */
bool SerializePortBody(const PortBody* body, uint8_t* buffer);
/** @brief Deserialize a port body from a two-byte buffer. */
bool DeserializePortBody(const uint8_t* buffer, PortBody* body);
/** @brief Serialize a RESPONSE header into a three-byte buffer. */
bool SerializeResponseHeader(const ResponseHeader* header, uint8_t* buffer);
/** @brief Deserialize a RESPONSE header; fails if count exceeds INTEGRITY_PACKET_MAX_RECORDS. */
bool DeserializeResponseHeader(const uint8_t* buffer, ResponseHeader* header);
/** @brief Serialize an error body into a two-byte buffer. */
bool SerializeErrorBody(const ErrorBody* body, uint8_t* buffer);
/** @brief Deserialize an error body from a two-byte buffer. */
bool DeserializeErrorBody(const uint8_t* buffer, ErrorBody* body);