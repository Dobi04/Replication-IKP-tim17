#pragma once

#ifdef SendMessage
#undef SendMessage   // The Windows macro would otherwise rename our function.
#endif

/** @brief Connect to the queue identified by queueName. */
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