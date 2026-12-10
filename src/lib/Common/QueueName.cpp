#include "QueueName.h"
#include "Constants.h"
#include <stddef.h>

/** @brief Return true for the characters allowed in a queue name. */
static bool IsQueueNameCharacter(char c)
{
    return (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') ||
           (c == '_' || c == '-');
}

bool IsValidQueueName(const char* name)
{
    if (name == NULL)
    {
        return false;
    }

    size_t len = 0;
    while (name[len] != '\0')
    {
        if (!IsQueueNameCharacter(name[len]))
        {
            return false;
        }
        ++len;
        if (len >= QUEUE_NAME_MAX)
        {
            return false;   // no room for the terminator in QueueNameBody
        }
    }
    return len > 0 && len < QUEUE_NAME_MAX;
}
