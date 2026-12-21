#include "ProcessTestHelpers.h"

#include <string.h>

/** @brief Build the path of a file next to the test executable (all projects build to bin\<Platform>\<Configuration>). */
bool BuildSiblingPath(const char* fileName, char* path, DWORD capacity)
{
    DWORD length = GetModuleFileNameA(NULL, path, capacity);
    if (length == 0 || length >= capacity)
    {
        return false;
    }
    char* lastSlash = strrchr(path, '\\');
    if (lastSlash == NULL)
    {
        return false;
    }
    lastSlash[1] = '\0';
    return strcat_s(path, capacity, fileName) == 0;
}

/** @brief Terminate a process by ID and wait (up to 2 s) until it has really exited. */
void TerminateById(uint32_t processId)
{
    HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, processId);
    if (process != NULL)
    {
        TerminateProcess(process, 0);
        WaitForSingleObject(process, 2000);
        CloseHandle(process);
    }
}

/** @brief Number of processes ever assigned to the job (the master and every queue process it started). */
uint32_t JobProcessCount(HANDLE job)
{
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info;
    if (!QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &info, (DWORD)sizeof(info), NULL))
    {
        return 0;
    }
    return (uint32_t)info.TotalProcesses;
}

/**
 * @brief Copy the IDs of the processes currently running in the job into ids.
 * @return the number of IDs written, or 0 on error.
 */
uint32_t JobProcessIds(HANDLE job, uint32_t* ids, uint32_t capacity)
{
    // JOBOBJECT_BASIC_PROCESS_ID_LIST ends with a variable-length array: two DWORD counters
    // share the first ULONG_PTR, the IDs follow.
    ULONG_PTR buffer[1 + MAX_JOB_PROCESSES];
    memset(buffer, 0, sizeof(buffer));
    JOBOBJECT_BASIC_PROCESS_ID_LIST* list = (JOBOBJECT_BASIC_PROCESS_ID_LIST*)buffer;
    if (!QueryInformationJobObject(job, JobObjectBasicProcessIdList, list, (DWORD)sizeof(buffer), NULL))
    {
        return 0;
    }
    uint32_t count = 0;
    for (DWORD i = 0; i < list->NumberOfProcessIdsInList && count < capacity; ++i)
    {
        ids[count++] = (uint32_t)list->ProcessIdList[i];
    }
    return count;
}

/**
 * @brief Start OriginalMaster.exe in a kill-on-close job; children it starts join the job automatically.
 * @param masterProcessId Receives the master's process ID (may be NULL).
 * @return the job handle (close it with StopJob), or NULL on failure.
 */
HANDLE StartMasterInJob(uint32_t* masterProcessId, const char* executablePath)
{
    char path[MAX_PATH];
    if (executablePath != NULL ? strcpy_s(path, MAX_PATH, executablePath) != 0
                               : !BuildSiblingPath("OriginalMaster.exe", path, MAX_PATH))
    {
        return NULL;
    }

    HANDLE job = CreateJobObjectA(NULL, NULL);
    if (job == NULL)
    {
        return NULL;
    }

    // Even if a test fails half way, the test process exit closes the last job handle and ends every process.
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    memset(&limits, 0, sizeof(limits));
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;

    STARTUPINFOA startup;
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info;
    memset(&info, 0, sizeof(info));

    // Suspended, so the master cannot start a queue process before it is in the job.
    // No CREATE_NO_WINDOW: that would make Windows start a hidden conhost.exe inside the job and
    // break the process counts. The master shares this console, so its log lines appear in the test output.
    bool ok = SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, (DWORD)sizeof(limits)) &&
              CreateProcessA(path, NULL, NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_NEW_PROCESS_GROUP,
                  NULL, NULL, &startup, &info);
    if (!ok)
    {
        CloseHandle(job);
        return NULL;
    }

    ok = AssignProcessToJobObject(job, info.hProcess) && ResumeThread(info.hThread) != (DWORD)-1;
    if (!ok)
    {
        TerminateProcess(info.hProcess, 1);
    }
    else if (masterProcessId != NULL)
    {
        *masterProcessId = info.dwProcessId;
    }
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    if (!ok)
    {
        CloseHandle(job);
        return NULL;
    }
    return job;
}

/**
 * @brief End every process in the job, wait until they have exited, then close the job handle.
 * Waiting matters: the next test needs port 5000, which is free only once the old master is gone.
 */
void StopJob(HANDLE job)
{
    uint32_t ids[MAX_JOB_PROCESSES];
    HANDLE processes[MAX_JOB_PROCESSES];
    uint32_t idCount = JobProcessIds(job, ids, MAX_JOB_PROCESSES);
    DWORD handleCount = 0;
    for (uint32_t i = 0; i < idCount; ++i)
    {
        HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, ids[i]);
        if (process != NULL)
        {
            processes[handleCount++] = process;
        }
    }

    TerminateJobObject(job, 0);
    if (handleCount > 0)
    {
        WaitForMultipleObjects(handleCount, processes, TRUE, 5000);
    }
    for (DWORD i = 0; i < handleCount; ++i)
    {
        CloseHandle(processes[i]);
    }
    CloseHandle(job);
}
