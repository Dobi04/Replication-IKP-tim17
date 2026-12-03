#include "FrameIO.h"

#include <string.h>

bool WriteFrame(TcpConnection* connection, uint8_t type, const uint8_t* body, uint32_t bodyLength)
{
    if (connection == NULL || !connection->IsOpen() ||
        bodyLength > MAX_FRAME_SIZE || (bodyLength > 0 && body == NULL))
    {
        return false;
    }

    const FrameHeader header = { PROTOCOL_VERSION, type, bodyLength };
    uint8_t serializedHeader[FRAME_HEADER_SIZE];
    if (!SerializeFrameHeader(&header, serializedHeader))
    {
        return false;
    }

    if (bodyLength <= 512)
    {
        uint8_t frame[FRAME_HEADER_SIZE + 512];
        memcpy(frame, serializedHeader, sizeof(serializedHeader));
        if (bodyLength > 0)
        {
            memcpy(frame + FRAME_HEADER_SIZE, body, bodyLength);
        }
        return connection->SendAll(frame, FRAME_HEADER_SIZE + bodyLength);
    }

    return connection->SendAll(serializedHeader, sizeof(serializedHeader)) &&
        connection->SendAll(body, bodyLength);
}

bool ReadFrame(TcpConnection* connection, FrameHeader* header, uint8_t* bodyBuffer, uint32_t bufferCapacity)
{
    if (connection == NULL || header == NULL || !connection->IsOpen())
    {
        return false;
    }

    uint8_t serializedHeader[FRAME_HEADER_SIZE];
    if (!connection->RecvAll(serializedHeader, sizeof(serializedHeader)))
    {
        return false;
    }

    FrameHeader parsedHeader;
    if (!DeserializeFrameHeader(serializedHeader, &parsedHeader) ||
        parsedHeader.bodyLength > bufferCapacity)
    {
        return false;
    }

    if (parsedHeader.bodyLength > 0)
    {
        if (bodyBuffer == NULL ||
            !connection->RecvAll(bodyBuffer, parsedHeader.bodyLength))
        {
            return false;
        }
    }

    *header = parsedHeader;
    return true;
}
