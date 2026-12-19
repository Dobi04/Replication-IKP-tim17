#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <stddef.h>
#include <stdint.h>

/** @brief Command-line option with the queue name: --queue <name>. */
#define QUEUE_PROC_ARG_QUEUE "--queue"
/** @brief Command-line option with the inherited pipe handle as a decimal number: --ready-pipe <handle>. */
#define QUEUE_PROC_ARG_READY_PIPE "--ready-pipe"
/** @brief Optional option with an inherited manual-reset event: --stop-event <handle>. Set = stop gracefully. */
#define QUEUE_PROC_ARG_STOP_EVENT "--stop-event"
/** @brief Optional option with an inherited handle to the master process: --parent-process <handle>. */
#define QUEUE_PROC_ARG_PARENT_PROCESS "--parent-process"
/** @brief Size of the ready report: the listening port, 2 bytes, big-endian. */
#define READY_PORT_SIZE 2

/**
 * @brief Parse "--queue <name> --ready-pipe <handle>" (any order) passed to a queue process by its master.
 * Copies the name into caller-owned queueName. The handle is owned by the caller; ReportReadyPort closes it.
 * @param stopEvent Receives the handle of the optional --stop-event (SYNCHRONIZE access), or NULL if it was not
 *        passed. The caller owns it. With the default NULL the option is refused as unknown.
 * @param parentProcess The same for the optional --parent-process; the handle is signaled once the master exits.
 * @return false on unknown, missing or duplicate options, an invalid queue name or an invalid handle number.
 *         Outputs are not modified on failure.
 */
bool ParseQueueProcArgs(int argc, char* argv[], char* queueName, size_t queueNameCapacity, HANDLE* readyPipe,
    HANDLE* stopEvent = NULL, HANDLE* parentProcess = NULL);

/**
 * @brief Write the listening port (2 bytes, big-endian) to the master's pipe and close the handle.
 * The handle is closed in every case, so the master also notices a failed start (broken pipe).
 * @return false if port is 0, the handle is invalid or the write fails.
 */
bool ReportReadyPort(HANDLE readyPipe, uint16_t port);
