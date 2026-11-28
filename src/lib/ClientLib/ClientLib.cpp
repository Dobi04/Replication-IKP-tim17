#include "ClientLib.h"

#include <stdlib.h>

// TODO: Implement the public client library interface.
bool Connect(const char* queueName) { (void)queueName; return false; }
bool SendMessage(const void* message, int messageSize) { (void)message; (void)messageSize; return false; }
bool GetMessages(void** outMessages, int* outCount)
{
    if (outMessages == NULL || outCount == NULL)
    {
        return false;
    }

    *outMessages = NULL;
    *outCount = 0;
    return true;
}

void FreeMessages(void* messages)
{
    free(messages);
}