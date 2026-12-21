#include "../TestFramework.h"

#include "Common/ByteOrder.h"
#include "Common/LogFormat.h"

#include <float.h>
#include <string.h>

TEST(Uint16BigEndianAndBoundaries)
{
    uint8_t bytes[2] = {};
    WriteUint16Be(bytes, 0x1234);
    ASSERT_EQ(bytes[0], 0x12);
    ASSERT_EQ(bytes[1], 0x34);
    ASSERT_EQ(ReadUint16Be(bytes), 0x1234);

    WriteUint16Be(bytes, 0);
    ASSERT_EQ(ReadUint16Be(bytes), 0);
    WriteUint16Be(bytes, UINT16_MAX);
    ASSERT_EQ(bytes[0], 0xFF);
    ASSERT_EQ(bytes[1], 0xFF);
    ASSERT_EQ(ReadUint16Be(bytes), UINT16_MAX);
    return true;
}

TEST(Uint32BigEndianAndBoundaries)
{
    uint8_t bytes[4] = {};
    WriteUint32Be(bytes, 0x12345678);
    ASSERT_EQ(bytes[0], 0x12);
    ASSERT_EQ(bytes[1], 0x34);
    ASSERT_EQ(bytes[2], 0x56);
    ASSERT_EQ(bytes[3], 0x78);
    ASSERT_EQ(ReadUint32Be(bytes), 0x12345678);

    WriteUint32Be(bytes, 0);
    ASSERT_EQ(ReadUint32Be(bytes), 0);
    WriteUint32Be(bytes, UINT32_MAX);
    ASSERT_EQ(ReadUint32Be(bytes), UINT32_MAX);
    return true;
}

TEST(Uint64BigEndianAndBoundaries)
{
    uint8_t bytes[8] = {};
    WriteUint64Be(bytes, UINT64_C(0x0123456789ABCDEF));
    ASSERT_EQ(bytes[0], 0x01);
    ASSERT_EQ(bytes[1], 0x23);
    ASSERT_EQ(bytes[2], 0x45);
    ASSERT_EQ(bytes[3], 0x67);
    ASSERT_EQ(bytes[4], 0x89);
    ASSERT_EQ(bytes[5], 0xAB);
    ASSERT_EQ(bytes[6], 0xCD);
    ASSERT_EQ(bytes[7], 0xEF);
    ASSERT_EQ(ReadUint64Be(bytes), UINT64_C(0x0123456789ABCDEF));

    WriteUint64Be(bytes, 0);
    ASSERT_EQ(ReadUint64Be(bytes), 0);
    WriteUint64Be(bytes, UINT64_MAX);
    ASSERT_EQ(ReadUint64Be(bytes), UINT64_MAX);
    return true;
}

TEST(Float32ExactBigEndianBytes)
{
    uint8_t bytes[4] = {};
    const uint8_t oneBytes[4] = { 0x3F, 0x80, 0x00, 0x00 };
    const uint8_t negativeTwoPointFiveBytes[4] = { 0xC0, 0x20, 0x00, 0x00 };

    WriteFloat32Be(bytes, 1.0f);
    ASSERT_EQ(memcmp(bytes, oneBytes, sizeof(bytes)), 0);
    WriteFloat32Be(bytes, -2.5f);
    ASSERT_EQ(memcmp(bytes, negativeTwoPointFiveBytes, sizeof(bytes)), 0);
    return true;
}

TEST(Float32BitExactRoundTrip)
{
    const float values[] = { 0.1f, 230.4f, -0.0f, 1.0e-30f, FLT_MIN, FLT_MAX };
    for (uint32_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i)
    {
        uint8_t bytes[4] = {};
        WriteFloat32Be(bytes, values[i]);
        const float decoded = ReadFloat32Be(bytes);
        ASSERT_EQ(memcmp(&decoded, &values[i], sizeof(float)), 0);
    }
    return true;
}

TEST(Crc32KnownVectors)
{
    const uint8_t input[] = "123456789";
    ASSERT_EQ(Crc32(input, 9), 0xCBF43926u);
    ASSERT_EQ(Crc32(NULL, 0), 0u);
    return true;
}

TEST(Crc32ChangesAfterSingleBitFlip)
{
    uint8_t bytes[25];
    for (uint32_t i = 0; i < sizeof(bytes); ++i)
    {
        bytes[i] = static_cast<uint8_t>(i * 13u);
    }
    const uint32_t original = Crc32(bytes, sizeof(bytes));
    bytes[12] ^= 0x01;
    ASSERT_TRUE(Crc32(bytes, sizeof(bytes)) != original);
    return true;
}
