#include "Protocol.h"

#include "ByteOrder.h"
#include "MessageTypes.h"

#include <string.h>

static bool IsValidMessageType(uint8_t type)
{
    return type >= static_cast<uint8_t>(MessageType::CONNECT) &&
        type <= static_cast<uint8_t>(MessageType::ERROR_MSG);
}

bool SerializeFrameHeader(const FrameHeader* header, uint8_t* buffer)
{
    if (header == NULL || buffer == NULL ||
        header->version != PROTOCOL_VERSION ||
        !IsValidMessageType(header->type) ||
        header->bodyLength > MAX_FRAME_SIZE)
    {
        return false;
    }

    uint8_t serialized[FRAME_HEADER_SIZE];
    serialized[0] = header->version;
    serialized[1] = header->type;
    WriteUint32Be(serialized + 2, header->bodyLength);
    memcpy(buffer, serialized, sizeof(serialized));
    return true;
}

bool DeserializeFrameHeader(const uint8_t* buffer, FrameHeader* header)
{
    if (buffer == NULL || header == NULL)
    {
        return false;
    }

    FrameHeader parsed;
    parsed.version = buffer[0];
    parsed.type = buffer[1];
    parsed.bodyLength = ReadUint32Be(buffer + 2);
    if (parsed.version != PROTOCOL_VERSION ||
        !IsValidMessageType(parsed.type) ||
        parsed.bodyLength > MAX_FRAME_SIZE)
    {
        return false;
    }

    *header = parsed;
    return true;
}

bool SerializeDataBody(const DataBody* body, uint8_t* buffer)
{
    if (body == NULL || buffer == NULL)
    {
        return false;
    }

    uint8_t serialized[DATA_BODY_SIZE];
    WriteUint64Be(serialized, body->messageId);
    WriteUint32Be(serialized + 8, body->deviceNumber);
    WriteFloat32Be(serialized + 12, body->current);
    WriteFloat32Be(serialized + 16, body->voltage);
    WriteFloat32Be(serialized + 20, body->power);
    memcpy(buffer, serialized, sizeof(serialized));
    return true;
}

bool DeserializeDataBody(const uint8_t* buffer, DataBody* body)
{
    if (buffer == NULL || body == NULL)
    {
        return false;
    }

    DataBody parsed;
    parsed.messageId = ReadUint64Be(buffer);
    parsed.deviceNumber = ReadUint32Be(buffer + 8);
    parsed.current = ReadFloat32Be(buffer + 12);
    parsed.voltage = ReadFloat32Be(buffer + 16);
    parsed.power = ReadFloat32Be(buffer + 20);
    *body = parsed;
    return true;
}

bool SerializeAckBody(const AckBody* body, uint8_t* buffer)
{
    if (body == NULL || buffer == NULL)
    {
        return false;
    }

    uint8_t serialized[ACK_BODY_SIZE];
    WriteUint64Be(serialized, body->messageId);
    memcpy(buffer, serialized, sizeof(serialized));
    return true;
}

bool DeserializeAckBody(const uint8_t* buffer, AckBody* body)
{
    if (buffer == NULL || body == NULL)
    {
        return false;
    }

    AckBody parsed;
    parsed.messageId = ReadUint64Be(buffer);
    *body = parsed;
    return true;
}

bool SerializeQueueNameBody(const QueueNameBody* body, uint8_t* buffer)
{
    if (body == NULL || buffer == NULL)
    {
        return false;
    }

    uint32_t nameLength = 0;
    while (nameLength < QUEUE_NAME_MAX && body->queueName[nameLength] != '\0')
    {
        ++nameLength;
    }
    if (nameLength == QUEUE_NAME_MAX)
    {
        return false;
    }

    uint8_t serialized[QUEUE_NAME_MAX] = {};
    memcpy(serialized, body->queueName, nameLength + 1);
    memcpy(buffer, serialized, sizeof(serialized));
    return true;
}

bool DeserializeQueueNameBody(const uint8_t* buffer, QueueNameBody* body)
{
    if (buffer == NULL || body == NULL)
    {
        return false;
    }

    uint32_t nameLength = 0;
    while (nameLength < QUEUE_NAME_MAX && buffer[nameLength] != '\0')
    {
        ++nameLength;
    }
    if (nameLength == QUEUE_NAME_MAX)
    {
        return false;
    }

    QueueNameBody parsed = {};
    memcpy(parsed.queueName, buffer, nameLength + 1);
    *body = parsed;
    return true;
}

bool SerializePortBody(const PortBody* body, uint8_t* buffer)
{
    if (body == NULL || buffer == NULL)
    {
        return false;
    }

    uint8_t serialized[CONNECT_REPLY_BODY_SIZE];
    WriteUint16Be(serialized, body->port);
    memcpy(buffer, serialized, sizeof(serialized));
    return true;
}

bool DeserializePortBody(const uint8_t* buffer, PortBody* body)
{
    if (buffer == NULL || body == NULL)
    {
        return false;
    }

    PortBody parsed;
    parsed.port = ReadUint16Be(buffer);
    *body = parsed;
    return true;
}

bool SerializeResponseHeader(const ResponseHeader* header, uint8_t* buffer)
{
    if (header == NULL || buffer == NULL ||
        header->count > INTEGRITY_PACKET_MAX_RECORDS || header->isLast > 1)
    {
        return false;
    }

    uint8_t serialized[RESPONSE_HEADER_SIZE];
    WriteUint16Be(serialized, header->count);
    serialized[2] = header->isLast;
    memcpy(buffer, serialized, sizeof(serialized));
    return true;
}

bool DeserializeResponseHeader(const uint8_t* buffer, ResponseHeader* header)
{
    if (buffer == NULL || header == NULL)
    {
        return false;
    }

    ResponseHeader parsed;
    parsed.count = ReadUint16Be(buffer);
    parsed.isLast = buffer[2];
    if (parsed.count > INTEGRITY_PACKET_MAX_RECORDS || parsed.isLast > 1)
    {
        return false;
    }

    *header = parsed;
    return true;
}

bool SerializeErrorBody(const ErrorBody* body, uint8_t* buffer)
{
    if (body == NULL || buffer == NULL)
    {
        return false;
    }

    uint8_t serialized[ERROR_BODY_SIZE];
    WriteUint16Be(serialized, body->errorCode);
    memcpy(buffer, serialized, sizeof(serialized));
    return true;
}

bool DeserializeErrorBody(const uint8_t* buffer, ErrorBody* body)
{
    if (buffer == NULL || body == NULL)
    {
        return false;
    }

    ErrorBody parsed;
    parsed.errorCode = ReadUint16Be(buffer);
    *body = parsed;
    return true;
}