#include "../TestFramework.h"

#include "Common/ByteOrder.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"

#include <string.h>

TEST(FrameHeaderExactBytesAndRoundTrip)
{
    const FrameHeader source = { PROTOCOL_VERSION, static_cast<uint8_t>(MessageType::DATA), DATA_BODY_SIZE };
    const uint8_t expected[FRAME_HEADER_SIZE] = { 0x01, 0x07, 0x00, 0x00, 0x00, 0x18 };
    uint8_t bytes[FRAME_HEADER_SIZE] = {};
    ASSERT_TRUE(SerializeFrameHeader(&source, bytes));
    ASSERT_EQ(memcmp(bytes, expected, sizeof(expected)), 0);

    FrameHeader decoded = {};
    ASSERT_TRUE(DeserializeFrameHeader(bytes, &decoded));
    ASSERT_EQ(decoded.version, source.version);
    ASSERT_EQ(decoded.type, source.type);
    ASSERT_EQ(decoded.bodyLength, source.bodyLength);
    return true;
}

TEST(FrameHeaderRejectsInvalidValuesWithoutChangingOutputs)
{
    FrameHeader source = { 2, static_cast<uint8_t>(MessageType::DATA), 0 };
    uint8_t bytes[FRAME_HEADER_SIZE];
    memset(bytes, 0xA5, sizeof(bytes));
    ASSERT_TRUE(!SerializeFrameHeader(&source, bytes));
    ASSERT_EQ(bytes[0], 0xA5);

    source.version = PROTOCOL_VERSION;
    source.type = 0;
    ASSERT_TRUE(!SerializeFrameHeader(&source, bytes));
    source.type = 12;
    ASSERT_TRUE(!SerializeFrameHeader(&source, bytes));
    source.type = static_cast<uint8_t>(MessageType::DATA);
    source.bodyLength = MAX_FRAME_SIZE + 1u;
    ASSERT_TRUE(!SerializeFrameHeader(&source, bytes));

    FrameHeader output = { 9, 8, 7 };
    uint8_t invalid[FRAME_HEADER_SIZE] = { 2, 7, 0, 0, 0, 0 };
    ASSERT_TRUE(!DeserializeFrameHeader(invalid, &output));
    ASSERT_EQ(output.version, 9);
    invalid[0] = PROTOCOL_VERSION;
    invalid[1] = 0;
    ASSERT_TRUE(!DeserializeFrameHeader(invalid, &output));
    invalid[1] = 12;
    ASSERT_TRUE(!DeserializeFrameHeader(invalid, &output));
    invalid[1] = 7;
    WriteUint32Be(invalid + 2, MAX_FRAME_SIZE + 1u);
    ASSERT_TRUE(!DeserializeFrameHeader(invalid, &output));
    ASSERT_EQ(output.bodyLength, 7);
    return true;
}

TEST(FrameHeaderAcceptsMaximumLengthAndRejectsNull)
{
    FrameHeader source = { PROTOCOL_VERSION, 1, MAX_FRAME_SIZE };
    uint8_t bytes[FRAME_HEADER_SIZE] = {};
    ASSERT_TRUE(SerializeFrameHeader(&source, bytes));
    FrameHeader decoded = {};
    ASSERT_TRUE(DeserializeFrameHeader(bytes, &decoded));
    ASSERT_EQ(decoded.bodyLength, MAX_FRAME_SIZE);
    ASSERT_TRUE(!SerializeFrameHeader(NULL, bytes));
    ASSERT_TRUE(!SerializeFrameHeader(&source, NULL));
    ASSERT_TRUE(!DeserializeFrameHeader(NULL, &decoded));
    ASSERT_TRUE(!DeserializeFrameHeader(bytes, NULL));
    return true;
}

TEST(DataBodyExactBytesAndRoundTrip)
{
    const DataBody source = {
        UINT64_C(0x0102030405060708), 0x11223344, 1.0f, -2.5f, 2.0f
    };
    const uint8_t expected[DATA_BODY_SIZE] = {
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
        0x11, 0x22, 0x33, 0x44,
        0x3F, 0x80, 0x00, 0x00,
        0xC0, 0x20, 0x00, 0x00,
        0x40, 0x00, 0x00, 0x00
    };
    uint8_t bytes[DATA_BODY_SIZE] = {};
    ASSERT_TRUE(SerializeDataBody(&source, bytes));
    ASSERT_EQ(memcmp(bytes, expected, sizeof(expected)), 0);

    DataBody decoded = {};
    ASSERT_TRUE(DeserializeDataBody(bytes, &decoded));
    ASSERT_EQ(decoded.messageId, source.messageId);
    ASSERT_EQ(decoded.deviceNumber, source.deviceNumber);
    ASSERT_EQ(memcmp(&decoded.current, &source.current, sizeof(float)), 0);
    ASSERT_EQ(memcmp(&decoded.voltage, &source.voltage, sizeof(float)), 0);
    ASSERT_EQ(memcmp(&decoded.power, &source.power, sizeof(float)), 0);
    return true;
}

TEST(DataBodyRejectsNull)
{
    DataBody value = {};
    uint8_t bytes[DATA_BODY_SIZE] = {};
    ASSERT_TRUE(!SerializeDataBody(NULL, bytes));
    ASSERT_TRUE(!SerializeDataBody(&value, NULL));
    ASSERT_TRUE(!DeserializeDataBody(NULL, &value));
    ASSERT_TRUE(!DeserializeDataBody(bytes, NULL));
    return true;
}

TEST(AckBodyRoundTrip)
{
    const AckBody source = { UINT64_C(0xFEDCBA9876543210) };
    uint8_t bytes[ACK_BODY_SIZE] = {};
    ASSERT_TRUE(SerializeAckBody(&source, bytes));
    AckBody decoded = {};
    ASSERT_TRUE(DeserializeAckBody(bytes, &decoded));
    ASSERT_EQ(decoded.messageId, source.messageId);
    return true;
}

TEST(AckBodyRejectsNull)
{
    AckBody value = {};
    uint8_t bytes[ACK_BODY_SIZE] = {};
    ASSERT_TRUE(!SerializeAckBody(NULL, bytes));
    ASSERT_TRUE(!SerializeAckBody(&value, NULL));
    ASSERT_TRUE(!DeserializeAckBody(NULL, &value));
    ASSERT_TRUE(!DeserializeAckBody(bytes, NULL));
    return true;
}

TEST(QueueNameBodyRoundTripAndZeroPadding)
{
    QueueNameBody source = {};
    strcpy_s(source.queueName, sizeof(source.queueName), "queue-alpha");
    uint8_t bytes[QUEUE_NAME_MAX];
    memset(bytes, 0xA5, sizeof(bytes));
    ASSERT_TRUE(SerializeQueueNameBody(&source, bytes));
    ASSERT_EQ(bytes[0], 'q');
    ASSERT_EQ(bytes[11], 0);
    ASSERT_EQ(bytes[127], 0);

    QueueNameBody decoded;
    memset(&decoded, 0xA5, sizeof(decoded));
    ASSERT_TRUE(DeserializeQueueNameBody(bytes, &decoded));
    ASSERT_EQ(strcmp(decoded.queueName, "queue-alpha"), 0);
    ASSERT_EQ(decoded.queueName[127], 0);
    return true;
}

TEST(QueueNameBodyAcceptsLongestAndEmptyNames)
{
    QueueNameBody source = {};
    memset(source.queueName, 'x', QUEUE_NAME_MAX - 1);
    source.queueName[QUEUE_NAME_MAX - 1] = '\0';
    uint8_t bytes[QUEUE_NAME_MAX];
    ASSERT_TRUE(SerializeQueueNameBody(&source, bytes));
    QueueNameBody decoded = {};
    ASSERT_TRUE(DeserializeQueueNameBody(bytes, &decoded));
    ASSERT_EQ(decoded.queueName[126], 'x');
    ASSERT_EQ(decoded.queueName[127], '\0');

    // Provisional behavior: the protocol layer currently accepts an empty queue name.
    // The contract decision is still open; ClientLib.Connect is expected to validate
    // names (Step 2). If the decision changes, only this assertion block needs updating.
    memset(&source, 0, sizeof(source));
    ASSERT_TRUE(SerializeQueueNameBody(&source, bytes));
    ASSERT_TRUE(DeserializeQueueNameBody(bytes, &decoded));
    ASSERT_EQ(decoded.queueName[0], '\0');
    return true;
}

TEST(QueueNameBodyRejectsMissingTerminatorWithoutChangingOutputs)
{
    QueueNameBody source;
    memset(source.queueName, 'x', sizeof(source.queueName));
    uint8_t bytes[QUEUE_NAME_MAX];
    memset(bytes, 0x5A, sizeof(bytes));
    ASSERT_TRUE(!SerializeQueueNameBody(&source, bytes));
    ASSERT_EQ(bytes[0], 0x5A);

    memset(bytes, 'x', sizeof(bytes));
    QueueNameBody output;
    memset(&output, 0xA5, sizeof(output));
    ASSERT_TRUE(!DeserializeQueueNameBody(bytes, &output));
    ASSERT_EQ(output.queueName[0], static_cast<char>(0xA5));
    ASSERT_TRUE(!SerializeQueueNameBody(NULL, bytes));
    ASSERT_TRUE(!SerializeQueueNameBody(&source, NULL));
    ASSERT_TRUE(!DeserializeQueueNameBody(NULL, &output));
    ASSERT_TRUE(!DeserializeQueueNameBody(bytes, NULL));
    return true;
}

TEST(PortBodyBigEndianRoundTrip)
{
    const PortBody source = { 0x1234 };
    const uint8_t expected[2] = { 0x12, 0x34 };
    uint8_t bytes[CONNECT_REPLY_BODY_SIZE] = {};
    ASSERT_TRUE(SerializePortBody(&source, bytes));
    ASSERT_EQ(memcmp(bytes, expected, sizeof(expected)), 0);
    PortBody decoded = {};
    ASSERT_TRUE(DeserializePortBody(bytes, &decoded));
    ASSERT_EQ(decoded.port, source.port);
    return true;
}

TEST(PortBodyRejectsNull)
{
    PortBody value = {};
    uint8_t bytes[CONNECT_REPLY_BODY_SIZE] = {};
    ASSERT_TRUE(!SerializePortBody(NULL, bytes));
    ASSERT_TRUE(!SerializePortBody(&value, NULL));
    ASSERT_TRUE(!DeserializePortBody(NULL, &value));
    ASSERT_TRUE(!DeserializePortBody(bytes, NULL));
    return true;
}

TEST(ResponseHeaderAcceptsMaximumAndEmptyLastBatch)
{
    const ResponseHeader maximum = { INTEGRITY_PACKET_MAX_RECORDS, 1 };
    uint8_t bytes[RESPONSE_HEADER_SIZE] = {};
    ASSERT_TRUE(SerializeResponseHeader(&maximum, bytes));
    ResponseHeader decoded = {};
    ASSERT_TRUE(DeserializeResponseHeader(bytes, &decoded));
    ASSERT_EQ(decoded.count, INTEGRITY_PACKET_MAX_RECORDS);
    ASSERT_EQ(decoded.isLast, 1);

    const ResponseHeader emptyLast = { 0, 1 };
    ASSERT_TRUE(SerializeResponseHeader(&emptyLast, bytes));
    ASSERT_TRUE(DeserializeResponseHeader(bytes, &decoded));
    ASSERT_EQ(decoded.count, 0);
    ASSERT_EQ(decoded.isLast, 1);
    return true;
}

TEST(ResponseHeaderRejectsInvalidValuesWithoutChangingOutputs)
{
    uint8_t bytes[RESPONSE_HEADER_SIZE] = { 0, 0, 0 };
    ResponseHeader output = { 17, 0 };
    ResponseHeader invalid = { INTEGRITY_PACKET_MAX_RECORDS + 1, 0 };
    ASSERT_TRUE(!SerializeResponseHeader(&invalid, bytes));
    ASSERT_EQ(bytes[0], 0);
    WriteUint16Be(bytes, INTEGRITY_PACKET_MAX_RECORDS + 1);
    ASSERT_TRUE(!DeserializeResponseHeader(bytes, &output));
    ASSERT_EQ(output.count, 17);

    invalid.count = 0;
    invalid.isLast = 2;
    ASSERT_TRUE(!SerializeResponseHeader(&invalid, bytes));
    WriteUint16Be(bytes, 0);
    bytes[2] = 2;
    ASSERT_TRUE(!DeserializeResponseHeader(bytes, &output));
    ASSERT_EQ(output.isLast, 0);
    ASSERT_TRUE(!SerializeResponseHeader(NULL, bytes));
    ASSERT_TRUE(!SerializeResponseHeader(&invalid, NULL));
    ASSERT_TRUE(!DeserializeResponseHeader(NULL, &output));
    ASSERT_TRUE(!DeserializeResponseHeader(bytes, NULL));
    return true;
}

TEST(ErrorBodyBigEndianRoundTrip)
{
    const ErrorBody source = { 0x1234 };
    const uint8_t expected[ERROR_BODY_SIZE] = { 0x12, 0x34 };
    uint8_t bytes[ERROR_BODY_SIZE] = {};
    ASSERT_TRUE(SerializeErrorBody(&source, bytes));
    ASSERT_EQ(memcmp(bytes, expected, sizeof(expected)), 0);
    ErrorBody decoded = {};
    ASSERT_TRUE(DeserializeErrorBody(bytes, &decoded));
    ASSERT_EQ(decoded.errorCode, source.errorCode);
    return true;
}
