#include "ReadyPipe.h"

#include "ByteOrder.h"
#include "QueueName.h"

#include <stdlib.h>
#include <string.h>

bool ParseQueueProcArgs(int argc, char* argv[], char* queueName, size_t queueNameCapacity, HANDLE* readyPipe)
{
    // argv[0] is the program name, the rest are option/value pairs, so argc must be odd.
    if (argv == NULL || queueName == NULL || readyPipe == NULL || argc < 1 || argc % 2 == 0)
    {
        return false;
    }

    const char* name = NULL;
    const char* handleText = NULL;

    for (int i = 1; i < argc; i += 2)   // start after argv[0]; argv[i + 1] exists because argc is odd
    {
        if (strcmp(argv[i], QUEUE_PROC_ARG_QUEUE) == 0 && name == NULL)
        {
            name = argv[i + 1];
        }
        else if (strcmp(argv[i], QUEUE_PROC_ARG_READY_PIPE) == 0 && handleText == NULL)
        {
            handleText = argv[i + 1];
        }
        else
        {
            return false;   // unknown or repeated option
        }
    }

    if (!IsValidQueueName(name) || strlen(name) >= queueNameCapacity)
    {
        return false;
    }

    // Accept only a plain decimal number: _strtoui64 alone would also accept "-5" or leading spaces.
    if (handleText == NULL || handleText[0] < '0' || handleText[0] > '9')
    {
        return false;
    }

    char* endPtr = NULL;
    unsigned long long handleValue = _strtoui64(handleText, &endPtr, 10);
    if (*endPtr != '\0' || handleValue == 0)
    {
        return false;   // trailing characters or a NULL handle
    }

    // Outputs are written only after every check passed.
    strcpy_s(queueName, queueNameCapacity, name);
    *readyPipe = (HANDLE)(uintptr_t)handleValue;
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
