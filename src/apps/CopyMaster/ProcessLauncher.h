#pragma once

#include <stdint.h>

/** @brief Launches a queue processor process and waits until it is ready. */
class ProcessLauncher
{
public:
    /** @brief Construct a process launcher. */
    ProcessLauncher();
    /** @brief Destroy the process launcher. */
    ~ProcessLauncher();
    /**
     * @brief Start a queue process and wait until it reports its port.
     *
     * The queue process listens on port 0 and writes its real port (2 bytes, big-endian)
     * to an anonymous pipe whose handle the launcher passes on the command line.
     * Only after that does Launch return true, so a master never hands out a port
     * of a process that is not yet accepting connections.
     *
     * @param executablePath Path of the queue process executable.
     * @param queueName Name of the queue the process serves.
     * @param timeoutMs Maximum wait for the ready report (QUEUE_PROC_READY_TIMEOUT_MS).
     * @param processId Receives the process ID.
     * @param port Receives the port the process listens on.
     * @return false if the process could not be started or did not report in time.
     */
    bool Launch(const char* executablePath, const char* queueName, uint32_t timeoutMs,
        uint32_t* processId, uint16_t* port);
private:
    void* implementation;
};