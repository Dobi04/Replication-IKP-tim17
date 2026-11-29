#pragma once

#include <stdint.h>
#include "Constants.h"

/*
 * Log file format shared by Original (LocalLog) and Kopija (AppendOnlyLog).
 * Every record has a fixed size per type, so a truncated tail is easy to detect:
 *
 *   [type : 1 B][payload : N B][crc32 : 4 B, big-endian]
 *
 * The CRC covers type + payload. On open, the file is read record by record.
 * The first record that is incomplete or has a wrong CRC marks the end of valid data;
 * the rest of the file is ignored (and may be truncated).
 *
 * LOG_RECORD_DATA  - payload is a serialized DataBody (24 B).      Written by Original and Kopija.
 * LOG_RECORD_ACKED - payload is a serialized AckBody (8 B).        Written by Original only,
 *                    after the copy confirmed the message. A message is "pending" after a restart
 *                    if it has a DATA record and no ACKED record.
 *
 * The log is the source of truth. LogIndex is rebuilt from it and is never persisted.
 */

#define LOG_RECORD_DATA 1
#define LOG_RECORD_ACKED 2

#define LOG_CRC_SIZE 4
#define LOG_DATA_RECORD_SIZE (1 + DATA_BODY_SIZE + LOG_CRC_SIZE)   /* 29 B */
#define LOG_ACKED_RECORD_SIZE (1 + ACK_BODY_SIZE + LOG_CRC_SIZE)   /* 13 B */

 /** @brief CRC-32 (IEEE 802.3) over a buffer. Implemented in Common in step 1. */
uint32_t Crc32(const uint8_t* data, uint32_t length);