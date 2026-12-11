#pragma once

#ifdef SendMessage
#undef SendMessage   // The Windows macro would otherwise rename our function.
#endif

/**
 * @brief Connect to the queue identified by queueName.
 * Asks OriginalMaster (host from the REPLICATION_ORIGINAL_HOST environment variable,
 * default 127.0.0.1, port 5000) for the queue process port, then opens and keeps a TCP
 * connection to that process. A new Connect replaces the previous connection.
 * Valid names: 1..127 characters, lowercase ASCII letters, digits, '_' or '-', and not a reserved
 * Windows device name (con, prn, aux, nul, com0..com9, lpt0..lpt9); see PROTOCOL_CONTRACT.md.
 * @return false on an invalid name, a master error (ERROR_MSG) or a network failure.
 */
bool Connect(const char* queueName);
/** @brief Send a message with the specified size. */
bool SendMessage(const void* message, int messageSize);
/**
 * @brief Retrieve all stored messages from the other replicator.
 * @param outMessages On success, ClientLib allocates an array with malloc-like allocation.
 * @param outCount Receives the number of allocated messages.
 * ClientLib allocates outMessages; the caller must release it with FreeMessages().
 * On error or an empty result, outMessages is NULL and outCount is 0.
 */
bool GetMessages(void** outMessages, int* outCount);
/** @brief Release memory returned in outMessages by GetMessages. */
void FreeMessages(void* messages);