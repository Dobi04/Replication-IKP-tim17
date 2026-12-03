#include "ByteOrder.h"

#include <string.h>

static_assert(sizeof(float) == 4, "Float32 serialization requires 32-bit float.");

void WriteUint16Be(uint8_t* buffer, uint16_t value)
{
    buffer[0] = static_cast<uint8_t>(value >> 8);
    buffer[1] = static_cast<uint8_t>(value);
}

uint16_t ReadUint16Be(const uint8_t* buffer)
{
    return static_cast<uint16_t>(
        (static_cast<uint16_t>(buffer[0]) << 8) |
        static_cast<uint16_t>(buffer[1]));
}

void WriteUint32Be(uint8_t* buffer, uint32_t value)
{
    buffer[0] = static_cast<uint8_t>(value >> 24);
    buffer[1] = static_cast<uint8_t>(value >> 16);
    buffer[2] = static_cast<uint8_t>(value >> 8);
    buffer[3] = static_cast<uint8_t>(value);
}

uint32_t ReadUint32Be(const uint8_t* buffer)
{
    return (static_cast<uint32_t>(buffer[0]) << 24) |
        (static_cast<uint32_t>(buffer[1]) << 16) |
        (static_cast<uint32_t>(buffer[2]) << 8) |
        static_cast<uint32_t>(buffer[3]);
}

void WriteUint64Be(uint8_t* buffer, uint64_t value)
{
    buffer[0] = static_cast<uint8_t>(value >> 56);
    buffer[1] = static_cast<uint8_t>(value >> 48);
    buffer[2] = static_cast<uint8_t>(value >> 40);
    buffer[3] = static_cast<uint8_t>(value >> 32);
    buffer[4] = static_cast<uint8_t>(value >> 24);
    buffer[5] = static_cast<uint8_t>(value >> 16);
    buffer[6] = static_cast<uint8_t>(value >> 8);
    buffer[7] = static_cast<uint8_t>(value);
}

uint64_t ReadUint64Be(const uint8_t* buffer)
{
    uint64_t value = 0;
    for (uint32_t i = 0; i < 8; ++i)
    {
        value = (value << 8) | static_cast<uint64_t>(buffer[i]);
    }
    return value;
}

void WriteFloat32Be(uint8_t* buffer, float value)
{
    uint32_t bits = 0;
    memcpy(&bits, &value, sizeof(bits));
    WriteUint32Be(buffer, bits);
}

float ReadFloat32Be(const uint8_t* buffer)
{
    const uint32_t bits = ReadUint32Be(buffer);
    float value = 0.0f;
    memcpy(&value, &bits, sizeof(value));
    return value;
}
