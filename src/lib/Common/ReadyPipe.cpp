#include "ReadyPipe.h"

#include "ByteOrder.h"
#include "QueueName.h"

#include <stdlib.h>
#include <string.h>

/** @brief Parse a handle passed as a plain decimal number; false for NULL text, other characters or the value 0. */
static bool ParseHandle(const char* text, HANDLE* handle)
{
    // _strtoui64 alone would also accept "-5" or leading spaces.
    if (text == NULL || text[0] < '0' || text[0] > '9')
    {
        return false;
    }
    char* end = NULL;
    unsigned long long value = _strtoui64(text, &end, 10);
    if (*end != '\0' || value == 0)
    {
        return false;   // trailing characters or a NULL handle
    }
    *handle = (HANDLE)(uintptr_t)value;
    return true;
}

bool ParseQueueProcArgs(int argc, char* argv[], char* queueName, size_t queueNameCapacity, HANDLE* readyPipe,
    HANDLE* stopEvent, HANDLE* parentProcess)
{
    // argv[0] is the program name, the rest are option/value pairs, so argc must be odd.
    if (argv == NULL || queueName == NULL || readyPipe == NULL || argc < 1 || argc % 2 == 0)
    {
        return false;
    }

    const char* name = NULL;
    const char* pipeText = NULL;
    const char* stopText = NULL;
    const char* parentText = NULL;

    for (int i = 1; i < argc; i += 2)   // start after argv[0]; argv[i + 1] exists because argc is odd
    {
        if (strcmp(argv[i], QUEUE_PROC_ARG_QUEUE) == 0 && name == NULL)
        {
            name = argv[i + 1];
        }
        else if (strcmp(argv[i], QUEUE_PROC_ARG_READY_PIPE) == 0 && pipeText == NULL)
        {
            pipeText = argv[i + 1];
        }
        else if (strcmp(argv[i], QUEUE_PROC_ARG_STOP_EVENT) == 0 && stopText == NULL && stopEvent != NULL)
        {
            stopText = argv[i + 1];
        }
        else if (strcmp(argv[i], QUEUE_PROC_ARG_PARENT_PROCESS) == 0 && parentText == NULL && parentProcess != NULL)
        {
            parentText = argv[i + 1];
        }
        else
        {
            return false;   // unknown or repeated option, or one the caller did not ask for
        }
    }

    HANDLE pipe = NULL;
    HANDLE stop = NULL;
    HANDLE parent = NULL;
    if (!IsValidQueueName(name) || strlen(name) >= queueNameCapacity || !ParseHandle(pipeText, &pipe) ||
        (stopText != NULL && !ParseHandle(stopText, &stop)) ||
        (parentText != NULL && !ParseHandle(parentText, &parent)))
    {
        return false;
    }

    // Outputs are written only after every check passed.
    strcpy_s(queueName, queueNameCapacity, name);
    *readyPipe = pipe;
    if (stopEvent != NULL)
    {
        *stopEvent = stop;
    }
    if (parentProcess != NULL)
    {
        *parentProcess = parent;
    }
    return true;
}

bool ReportReadyPort(HANDLE readyPipe, uint16_t port)
{
    if (readyPipe == 0 || readyPipe == INVALID_HANDLE_VALUE)
    {
        return false;
    }

    bool written = false;
    if (port != 0)   // port 0 is never reported: the call then only closes the pipe
    {
        uint8_t portBytes[READY_PORT_SIZE];
        WriteUint16Be(portBytes, port);
        DWORD bytesWritten = 0;
        written = WriteFile(readyPipe, portBytes, READY_PORT_SIZE, &bytesWritten, NULL) != FALSE &&
                  bytesWritten == READY_PORT_SIZE;
    }
    CloseHandle(readyPipe);   // always closed, so the master never waits for a report that cannot come
    return written;
}
