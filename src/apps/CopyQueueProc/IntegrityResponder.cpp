#include "IntegrityResponder.h"

#include "Common/Constants.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "CopyQueueProcContext.h"
#include "Net/FrameIO.h"

struct ResponsePacket
{
    CopyQueueProcContext* context;
    uint8_t body[RESPONSE_HEADER_SIZE + INTEGRITY_PACKET_MAX_RECORDS * DATA_BODY_SIZE];
    uint16_t count;
};

/** @brief Send the collected records as one RESPONSE frame and empty the packet; false if the send fails. */
static bool SendPacket(ResponsePacket* packet, bool isLast)
{
    ResponseHeader header;
    header.count = packet->count;
    header.isLast = isLast ? 1 : 0;
    if (!SerializeResponseHeader(&header, packet->body))
    {
        return false;
    }

    uint32_t length = RESPONSE_HEADER_SIZE + packet->count * DATA_BODY_SIZE;
    packet->count = 0;
    return WriteFrame(&packet->context->connection, (uint8_t)MessageType::RESPONSE, packet->body, length);
}

/** @brief ReadAll callback: add one record to the packet; a full packet is sent first, as another record follows it. */
static bool AddRecord(const DataBody* record, void* context)
{
    ResponsePacket* packet = static_cast<ResponsePacket*>(context);
    if (packet->count == INTEGRITY_PACKET_MAX_RECORDS && !SendPacket(packet, false))
    {
        return false;
    }

    uint8_t* position = packet->body + RESPONSE_HEADER_SIZE + packet->count * DATA_BODY_SIZE;
    if (!SerializeDataBody(record, position))
    {
        return false;
    }
    packet->count++;
    return true;
}

bool SendStoredMessages(CopyQueueProcContext* context)
{
    // After a failed write the log may end with an unflushed record, so it is opened again first.
    if (!context->logReady && !context->OpenLog())
    {
        return false;
    }

    ResponsePacket packet;
    packet.context = context;
    packet.count = 0;
    return context->log.ReadAll(AddRecord, &packet) && SendPacket(&packet, true);
}