#pragma once

#ifdef SendMessage
#undef SendMessage   // The Windows macro would otherwise rename our function.
#endif

/** @brief Longest time Connect keeps retrying while the queue answers BUSY (integrity update). */
#define CONNECT_BUSY_TIMEOUT_MS 10000

/** @brief Longest time for one TCP connect to OriginalMaster or to the queue process. */
#define CLIENT_CONNECT_TIMEOUT_MS 5000
/**
 * @brief Longest wait for the master's reply to CONNECT. The master may have to start the queue process (up to
 * QUEUE_PROC_READY_TIMEOUT_MS), and before that finish starting the process of another queue.
 */
#define MASTER_REPLY_TIMEOUT_MS 12000
/** @brief Longest wait for the queue process's reply to CONNECT; it answers at once. */
#define HANDSHAKE_REPLY_TIMEOUT_MS 5000

/**
 * @brief Connect to the queue identified by queueName.
 * Asks OriginalMaster (host from the REPLICATION_ORIGINAL_HOST environment variable,
 * default 127.0.0.1, port 5000) for the queue process port, then opens and keeps a TCP
 * connection to that process and sends it CONNECT. While the queue process synchronizes with the Copy it
 * answers BUSY; Connect then waits BUSY_RETRY_DELAY_MS and repeats everything, for at most
 * CONNECT_BUSY_TIMEOUT_MS. A new Connect replaces the previous connection. Every step has a time limit (see
 * the constants above), so an unreachable or silent host cannot block Connect forever; the open connection
 * itself has none, because a device may be silent for a long time.
 * Valid names: 1..127 characters, lowercase ASCII letters, digits, '_' or '-', and not a reserved
 * Windows device name (con, prn, aux, nul, com0..com9, lpt0..lpt9); see PROTOCOL_CONTRACT.md.
 * @return false on an invalid name, an ERROR_MSG, a network failure, or a queue that stays BUSY
 *         (e.g. the Copy side is not running). Blocks other ClientLib calls while it waits.
 */
bool Connect(const char* queueName);
/**
 * @brief Send one measurement to the queue opened by Connect, as a DEVICE_DATA frame.
 * @param message Pointer to a DataBody (Common/Protocol.h); the caller keeps ownership.
 *        Its messageId is ignored: the queue process assigns the real ID.
 * @param messageSize Must be sizeof(DataBody) (24 bytes).
 * @return true once the frame is handed to TCP. There is no per-message reply to the device;
 *         the queue process keeps the message until the Copy has stored it.
 *         false for a NULL message, a wrong size, no open connection, or a send error
 *         (the connection is then closed; call Connect again).
 * Thread-safe: calls are serialized with each other, with Connect and with GetMessages.
 */
bool SendMessage(const void* message, int messageSize);
/**
 * @brief Retrieve all messages stored by the other replicator (the Copy) for the connected queue.
 * The queue process relays them; blocks until all packets have arrived or the transfer fails.
 * @param outMessages On success, an array of outCount DataBody (Common/Protocol.h) allocated with malloc.
 * @param outCount Receives the number of allocated messages.
 * ClientLib allocates outMessages; the caller must release it with FreeMessages().
 * On error or an empty result, outMessages is NULL and outCount is 0.
 * @return true on success, also when the Copy is empty; false for a NULL argument, no open connection,
 *         an unreachable Copy (the connection stays usable) or a network/protocol error (the connection
 *         is then closed; call Connect again). Thread-safe, see SendMessage.
 */
bool GetMessages(void** outMessages, int* outCount);
/** @brief Release memory returned in outMessages by GetMessages. */
void FreeMessages(void* messages);
