#pragma once

// Helpers shared by the tests that start the real OriginalMaster.exe / OriginalQueueProc.exe.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <stdint.h>

/** @brief Upper bound on processes in one test job (master + queue processes). */
#define MAX_JOB_PROCESSES 32

/** @brief Build the path of a file next to the test executable (all projects build to bin\<Platform>\<Configuration>). */
bool BuildSiblingPath(const char* fileName, char* path, DWORD capacity);

/** @brief Terminate a process by ID and wait (up to 2 s) until it has really exited. */
void TerminateById(uint32_t processId);

/** @brief Number of processes ever assigned to the job (the master and every queue process it started). */
uint32_t JobProcessCount(HANDLE job);

/**
 * @brief Copy the IDs of the processes currently running in the job into ids.
 * @return the number of IDs written, or 0 on error.
 */
uint32_t JobProcessIds(HANDLE job, uint32_t* ids, uint32_t capacity);

/**
 * @brief Start OriginalMaster.exe in a kill-on-close job; children it starts join the job automatically.
 * The master gets a process group of its own (its ID is the process ID), so a test can send it Ctrl+Break
 * without reaching the test process.
 * @param masterProcessId Receives the master's process ID (may be NULL).
 * @param executablePath Another path of the master; NULL means next to the test executable.
 * @return the job handle (close it with StopJob), or NULL on failure.
 */
HANDLE StartMasterInJob(uint32_t* masterProcessId, const char* executablePath = NULL);

/**
 * @brief End every process in the job, wait until they have exited, then close the job handle.
 * Waiting matters: the next test needs port 5000, which is free only once the old master is gone.
 */
void StopJob(HANDLE job);

/** @brief Stops the job when the test returns, also when an ASSERT fails half way (port 5000 must be freed). */
struct JobGuard
{
    HANDLE job;

    explicit JobGuard(HANDLE handle) : job(handle) {}
    ~JobGuard()
    {
        if (job != NULL)
        {
            StopJob(job);
        }
    }
    JobGuard(const JobGuard&) = delete;
    JobGuard& operator=(const JobGuard&) = delete;
};
