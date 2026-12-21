#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <stdint.h>

/** @brief After a cancelled launch the half-started child gets this long to exit by itself. */
#define LAUNCH_ABORT_WAIT_MS 1000

/** @brief A running queue process. Both handles belong to whoever holds the struct (see QueueRegistry). */
struct LaunchedProcess
{
    uint32_t processId;
    uint16_t port;
    HANDLE process;     // signaled once the process has exited; cannot be confused by a reused process ID
    HANDLE stopEvent;   // manual reset: SetEvent asks the process to shut down gracefully
};

/** @brief Starts a queue process and waits until it reports the port it listens on. Stateless. */
class ProcessLauncher
{
public:
    /**
     * @brief Start a queue process and wait until it reports its port.
     *
     * The queue process listens on port 0 and writes its real port (2 bytes, big-endian) to an anonymous pipe.
     * The command line is "--queue <name> --ready-pipe <handle> --stop-event <handle> --parent-process <handle>".
     * The child inherits exactly these three handles and nothing else: the pipe's write end, the stop event and
     * the calling process, the last two with SYNCHRONIZE access only.
     *
     * If the child does not report in time it is terminated. If cancelEvent is set first, the child is asked to
     * stop and terminated only if it has not exited after LAUNCH_ABORT_WAIT_MS.
     *
     * @param executablePath Path of the queue process executable.
     * @param queueName Name of the queue the process serves (must pass IsValidQueueName).
     * @param timeoutMs Maximum wait for the ready report (QUEUE_PROC_READY_TIMEOUT_MS).
     * @param cancelEvent Ends the wait early (manual reset, not owned); may be NULL.
     * @param launched Receives the process (written only on success); the caller must close both handles.
     * @return false on invalid arguments, start failure, cancellation, or no report in time.
     */
    bool Launch(const char* executablePath, const char* queueName, uint32_t timeoutMs, HANDLE cancelEvent,
        LaunchedProcess* launched) const;
};
