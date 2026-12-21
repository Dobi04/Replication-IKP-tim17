#include "TestChild.h"

#include "Common/Constants.h"
#include "Common/ReadyPipe.h"

#include <stdio.h>
#include <string.h>

/** @brief The child ends by itself after this time in any case. */
#define TEST_CHILD_LIFETIME_MS 60000

/** @brief Console handler that ignores every event. */
static BOOL WINAPI IgnoreConsoleEvent(DWORD)
{
    return TRUE;
}

int RunTestChild(int argc, char* argv[])
{
    char queueName[QUEUE_NAME_MAX];
    HANDLE readyPipe = NULL;
    HANDLE stopEvent = NULL;
    HANDLE parentProcess = NULL;
    if (!ParseQueueProcArgs(argc, argv, queueName, sizeof(queueName), &readyPipe, &stopEvent, &parentProcess) ||
        parentProcess == NULL || !SetConsoleCtrlHandler(IgnoreConsoleEvent, TRUE))
    {
        fprintf(stderr, "Protocol.Tests takes no arguments\n");
        return 2;
    }
    if (strcmp(queueName, TEST_CHILD_IGNORES_STOP) == 0)
    {
        (void)ReportReadyPort(readyPipe, 1);
    }
    else if (strcmp(queueName, TEST_CHILD_NEVER_READY) != 0)
    {
        return 2;
    }
    return WaitForSingleObject(parentProcess, TEST_CHILD_LIFETIME_MS) == WAIT_OBJECT_0 ? 0 : 2;
}
