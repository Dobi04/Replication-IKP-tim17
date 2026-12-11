#include "QueueName.h"
#include "Constants.h"
#include <stddef.h>
#include <string.h>

/** @brief Return true for the characters allowed in a queue name (uppercase is not allowed). */
static bool IsQueueNameCharacter(char c)
{
    return (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') ||
           (c == '_' || c == '-');
}

/**
 * @brief Return true if name is a reserved Windows device name that cannot be a file or folder name.
 * The name has already passed the alphabet check, so it is lowercase and has no '.' or extension.
 */
static bool IsReservedDeviceName(const char* name, size_t length)
{
    static const char* const reserved[] = { "con", "prn", "aux", "nul" };
    for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); ++i)
    {
        if (strcmp(name, reserved[i]) == 0)
        {
            return true;
        }
    }

    // com0..com9 and lpt0..lpt9 (Windows also reserves the 0 variants).
    if (length == 4 && name[3] >= '0' && name[3] <= '9' &&
        (strncmp(name, "com", 3) == 0 || strncmp(name, "lpt", 3) == 0))
    {
        return true;
    }
    return false;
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
    return len > 0 && !IsReservedDeviceName(name, len);
}
