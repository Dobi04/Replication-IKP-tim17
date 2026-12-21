#pragma once

#include <stdint.h>

/** @brief Write a 16-bit value in big-endian order to caller-owned storage; no error status is returned. */
void WriteUint16Be(uint8_t* buffer, uint16_t value);
/** @brief Read a 16-bit big-endian value from caller-owned storage; no allocation or error status. */
uint16_t ReadUint16Be(const uint8_t* buffer);
/** @brief Write a 32-bit value in big-endian order to caller-owned storage; no error status is returned. */
void WriteUint32Be(uint8_t* buffer, uint32_t value);
/** @brief Read a 32-bit big-endian value from caller-owned storage; no allocation or error status. */
uint32_t ReadUint32Be(const uint8_t* buffer);
/** @brief Write a 64-bit value in big-endian order to caller-owned storage; no error status is returned. */
void WriteUint64Be(uint8_t* buffer, uint64_t value);
/** @brief Read a 64-bit big-endian value from caller-owned storage; no allocation or error status. */
uint64_t ReadUint64Be(const uint8_t* buffer);
/** @brief Write IEEE-754 float bits in big-endian order to caller-owned storage; no error status is returned. */
void WriteFloat32Be(uint8_t* buffer, float value);
/** @brief Read IEEE-754 float bits in big-endian order from caller-owned storage; no allocation or error status. */
float ReadFloat32Be(const uint8_t* buffer);