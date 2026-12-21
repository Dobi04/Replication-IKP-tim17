#include "Common/Protocol.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

#include "ClientLib/ClientLib.h"   // last: removes the Windows SendMessage macro

/** @brief How often the simulator asks the Copy side how many messages it has stored. */
#define CONFIRM_POLL_MS 200
/** @brief How many times it asks before it reports what it has (25 x 200 ms = 5 s). */
#define CONFIRM_POLL_ATTEMPTS 25

/**
 * @brief Count the messages of one device that the Copy side has stored (ClientLib.GetMessages).
 * @return the count, or -1 if GetMessages fails.
 */
static int CountStored(uint32_t deviceNumber)
{
    void* messages = NULL;
    int count = 0;
    if (!GetMessages(&messages, &count))
    {
        return -1;
    }
    const DataBody* bodies = static_cast<const DataBody*>(messages);
    int stored = 0;
    for (int i = 0; i < count; ++i)
    {
        if (bodies[i].deviceNumber == deviceNumber)
        {
            ++stored;
        }
    }
    FreeMessages(messages);   // allocated by ClientLib
    return stored;
}

/**
 * @brief DeviceSimulator entry point: "DeviceSimulator <queue> <devices> <messages> <interval ms>".
 *
 * Connects to the queue through ClientLib, sends <messages> measurements with a pause of <interval ms>
 * between them and prints how many were sent and how many the Copy side has stored ("confirmed").
 * SendMessage has no reply, so "confirmed" is the growth of this device's messages in GetMessages,
 * waited for at most CONFIRM_POLL_ATTEMPTS x CONFIRM_POLL_MS. Step 3 supports one device.
 * @return 0 if every sent message is confirmed; 1 on bad arguments, a failed Connect, or missing confirmations.
 */
int main(int argc, char* argv[])
{
    if (argc != 5)
    {
        printf("usage: DeviceSimulator <queue> <devices> <messages> <interval ms>\n");
        return 1;
    }
    const char* queueName = argv[1];
    unsigned long devices = strtoul(argv[2], NULL, 10);
    unsigned long messageCount = strtoul(argv[3], NULL, 10);
    unsigned long intervalMs = strtoul(argv[4], NULL, 10);
    if (devices != 1)
    {
        printf("Step 3: only one device is supported\n");
        return 1;
    }

    const uint32_t deviceNumber = 1;
    if (!Connect(queueName))
    {
        printf("cannot connect to queue '%s'\n", queueName);
        return 1;
    }
    int before = CountStored(deviceNumber);   // messages of this device from earlier runs
    if (before < 0)
    {
        printf("cannot read the stored messages of queue '%s'\n", queueName);
        return 1;
    }

    unsigned long sent = 0;
    for (unsigned long i = 0; i < messageCount; ++i)
    {
        DataBody body = {};
        body.deviceNumber = deviceNumber;   // messageId is assigned by Original-QueueProc
        body.current = 1.5f;
        body.voltage = 230.0f;
        body.power = body.current * body.voltage;
        if (!SendMessage(&body, (int)sizeof(body)))
        {
            printf("send failed after %lu message(s)\n", sent);
            break;
        }
        ++sent;
        Sleep(intervalMs);
    }

    // There is no reply to SendMessage: wait until the Copy side has stored every sent message.
    int confirmed = 0;
    for (int attempt = 0; attempt < CONFIRM_POLL_ATTEMPTS; ++attempt)
    {
        int stored = CountStored(deviceNumber);
        confirmed = stored < 0 ? confirmed : stored - before;
        if (confirmed >= (int)sent)
        {
            break;
        }
        Sleep(CONFIRM_POLL_MS);
    }
    printf("queue '%s': sent %lu, confirmed %d\n", queueName, sent, confirmed);
    return confirmed == (int)sent ? 0 : 1;
}
