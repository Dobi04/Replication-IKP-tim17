#pragma once

struct CopyQueueProcContext;

/**
 * @brief Answer one GET_MESSAGES: send all stored messages in log order, in RESPONSE packets of at most
 * INTEGRITY_PACKET_MAX_RECORDS records. Only the final packet has isLast = 1 (contract section 7).
 * Called only by the writer thread, which owns the log and all sends on the connection.
 * @return false if the log cannot be read or a packet cannot be sent; the connection must then be ended.
 */
bool SendStoredMessages(CopyQueueProcContext* context);