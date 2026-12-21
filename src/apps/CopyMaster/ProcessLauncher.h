#pragma once

#include <stdint.h>

/** @brief Starts a queue process and waits until it reports the port it listens on. Stateless. */
class ProcessLauncher
{
public:
    /**
     * @brief Start a queue process and wait until it reports its port.
     *
     * The queue process listens on port 0 and writes its real port (2 bytes, big-endian)
     * to an anonymous pipe whose handle the launcher passes on the command line
     * (--queue <name> --ready-pipe <handle>). Only the pipe's write end is inherited,
     * so no master socket leaks into the child. On failure or timeout the child is terminated.
     *
     * @param executablePath Path of the queue process executable.
     * @param queueName Name of the queue the process serves (must pass IsValidQueueName).
     * @param timeoutMs Maximum wait for the ready report (QUEUE_PROC_READY_TIMEOUT_MS).
     * @param processId Receives the process ID (written only on success).
     * @param port Receives the port the process listens on (written only on success).
     * @return false on invalid arguments, start failure, or no report in time.
     */
    bool Launch(const char* executablePath, const char* queueName, uint32_t timeoutMs,
        uint32_t* processId, uint16_t* port) const;
};
