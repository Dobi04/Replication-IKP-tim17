#include "QueueProcTestHelpers.h"

#include "Common/ByteOrder.h"
#include "Common/Constants.h"
#include "Common/LogFormat.h"
#include "Common/MessageTypes.h"
#include "Net/FrameIO.h"
#include "ProcessTestHelpers.h"

#include <TlHelp32.h>
#include <stdio.h>
#include <string.h>

DataBody MakeMeasurement(uint32_t deviceNumber, uint32_t sequence)
{
    DataBody body;
    body.messageId = 999999;   // devices cannot choose the ID
    body.deviceNumber = deviceNumber;
    body.current = 1.5f + (float)sequence;
    body.voltage = 230.25f;
    body.power = 0.125f * (float)sequence;
    return body;
}

bool SameMeasurement(const DataBody& a, const DataBody& b)
{
    return a.deviceNumber == b.deviceNumber && a.current == b.current && a.voltage == b.voltage &&
           a.power == b.power;
}

// ---------------------------------------------------------------------------------------------
// TestDataDir
// ---------------------------------------------------------------------------------------------

static volatile LONG dataDirCounter = 0;
static volatile LONG leftoverDataDirs = 0;

TestDataDir::TestDataDir()
    : hadPrevious_(false),
      ready_(false),
      removed_(false)
{
    path_[0] = '\0';
    previous_[0] = '\0';

    DWORD length = GetEnvironmentVariableA(TEST_DATA_DIR_ENV, previous_, MAX_PATH);
    hadPrevious_ = length > 0 && length < MAX_PATH;

    char temp[MAX_PATH];
    length = GetTempPathA(MAX_PATH, temp);
    if (length == 0 || length >= MAX_PATH)
    {
        return;
    }
    LONG number = InterlockedIncrement(&dataDirCounter);
    if (sprintf_s(path_, MAX_PATH, "%sikp17-%lu-%ld", temp, GetCurrentProcessId(), number) < 0)
    {
        path_[0] = '\0';
        return;
    }
    ready_ = CreateDirectoryA(path_, NULL) != FALSE && SetEnvironmentVariableA(TEST_DATA_DIR_ENV, path_) != FALSE;
    if (!ready_)
    {
        printf("  cannot prepare test data folder %s: %lu\n", path_, GetLastError());
    }
}

TestDataDir::~TestDataDir()
{
    if (!SetEnvironmentVariableA(TEST_DATA_DIR_ENV, hadPrevious_ ? previous_ : NULL))
    {
        printf("  cannot restore %s: %lu\n", TEST_DATA_DIR_ENV, GetLastError());
    }
    (void)Remove();
}

bool TestDataDir::IsReady() const
{
    return ready_;
}

const char* TestDataDir::Path() const
{
    return path_;
}

bool TestDataDir::LogPath(const char* queueName, char* path, DWORD capacity) const
{
    return sprintf_s(path, capacity, "%s\\%s.log", path_, queueName) > 0;
}

bool TestDataDir::StagingPath(const char* queueName, char* path, DWORD capacity) const
{
    return sprintf_s(path, capacity, "%s\\%s.integrity", path_, queueName) > 0;
}

bool TestDataDir::Remove()
{
    if (removed_ || path_[0] == '\0')
    {
        return true;
    }

    char pattern[MAX_PATH];
    if (sprintf_s(pattern, MAX_PATH, "%s\\*", path_) < 0)
    {
        return false;
    }
    WIN32_FIND_DATAA found;
    HANDLE search = FindFirstFileA(pattern, &found);
    if (search != INVALID_HANDLE_VALUE)
    {
        do
        {
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
            {
                continue;   // "." and ".."; the queue process creates no sub-folders
            }
            char file[MAX_PATH];
            if (sprintf_s(file, MAX_PATH, "%s\\%s", path_, found.cFileName) > 0)
            {
                // A just-terminated process may hold the file for a moment longer.
                bool deleted = false;
                for (int attempt = 0; attempt < 20 && !deleted; ++attempt)
                {
                    deleted = DeleteFileA(file) != FALSE;
                    if (!deleted)
                    {
                        Sleep(50);
                    }
                }
            }
        } while (FindNextFileA(search, &found));
        FindClose(search);
    }

    removed_ = RemoveDirectoryA(path_) != FALSE;
    if (!removed_)
    {
        printf("  could not remove test data folder %s: %lu\n", path_, GetLastError());
        InterlockedIncrement(&leftoverDataDirs);
        removed_ = true;   // report it once
        return false;
    }
    return true;
}

uint32_t LeftoverDataDirCount()
{
    return (uint32_t)InterlockedCompareExchange(&leftoverDataDirs, 0, 0);
}

// ---------------------------------------------------------------------------------------------
// Queue process and devices
// ---------------------------------------------------------------------------------------------

void QueueProcGuard::Terminate()
{
    if (processId != 0)
    {
        TerminateById(processId);
        processId = 0;
    }
    if (process != NULL)
    {
        CloseHandle(process);
        CloseHandle(stopEvent);
        process = NULL;
        stopEvent = NULL;
    }
}

bool StartQueueProc(const char* queueName, QueueProcGuard* guard, uint16_t* port)
{
    char path[MAX_PATH];
    ProcessLauncher launcher;
    LaunchedProcess launched;
    if (!BuildSiblingPath("OriginalQueueProc.exe", path, MAX_PATH) ||
        !launcher.Launch(path, queueName, QUEUE_PROC_READY_TIMEOUT_MS, NULL, &launched))
    {
        return false;
    }
    guard->Terminate();   // normally unused; never lose the handles of an earlier process
    guard->processId = launched.processId;
    guard->process = launched.process;
    guard->stopEvent = launched.stopEvent;
    *port = launched.port;
    return true;
}

bool RequestFromMaster(uint8_t type, const char* queueName, FrameHeader* reply,
    uint8_t* replyBody, uint32_t capacity)
{
    TcpConnection master;
    if (!master.Connect("127.0.0.1", ORIGINAL_MASTER_PORT))
    {
        return false;
    }

    QueueNameBody body;
    memset(&body, 0, sizeof(body));
    if (strcpy_s(body.queueName, sizeof(body.queueName), queueName) != 0)
    {
        return false;
    }
    uint8_t bytes[CONNECT_BODY_SIZE];
    return SerializeQueueNameBody(&body, bytes) &&
           WriteFrame(&master, type, bytes, sizeof(bytes)) &&
           ReadFrame(&master, reply, replyBody, capacity);
}

bool RequestPort(const char* queueName, uint16_t* port)
{
    FrameHeader reply;
    uint8_t body[CONNECT_REPLY_BODY_SIZE];
    PortBody portBody;
    if (!RequestFromMaster((uint8_t)MessageType::CONNECT, queueName, &reply, body, sizeof(body)) ||
        reply.type != (uint8_t)MessageType::CONNECT_REPLY ||
        reply.bodyLength != CONNECT_REPLY_BODY_SIZE ||
        !DeserializePortBody(body, &portBody))
    {
        return false;
    }
    *port = portBody.port;
    return true;
}

bool WaitForMaster()
{
    for (int attempt = 0; attempt < 100; ++attempt)
    {
        TcpConnection probe;
        if (probe.Connect("127.0.0.1", ORIGINAL_MASTER_PORT))
        {
            return true;
        }
        Sleep(50);
    }
    return false;
}

bool SendGetMessages(TcpConnection* device)
{
    return WriteFrame(device, (uint8_t)MessageType::GET_MESSAGES, NULL, 0);
}

bool SendDeviceData(TcpConnection* device, uint32_t deviceNumber, uint32_t sequence)
{
    DataBody body = MakeMeasurement(deviceNumber, sequence);
    uint8_t bytes[DATA_BODY_SIZE];
    return SerializeDataBody(&body, bytes) &&
           WriteFrame(device, (uint8_t)MessageType::DEVICE_DATA, bytes, sizeof(bytes));
}

DeviceReply TryConnectDevice(TcpConnection* device, const char* queueName, uint16_t port)
{
    QueueNameBody request;
    memset(&request, 0, sizeof(request));
    uint8_t bytes[CONNECT_BODY_SIZE];
    FrameHeader header;
    uint8_t reply[CONNECT_REPLY_BODY_SIZE];
    if (strcpy_s(request.queueName, sizeof(request.queueName), queueName) != 0 ||
        !SerializeQueueNameBody(&request, bytes) || !device->Connect("127.0.0.1", port) ||
        !WriteFrame(device, (uint8_t)MessageType::CONNECT, bytes, sizeof(bytes)) ||
        !ReadFrame(device, &header, reply, sizeof(reply)))
    {
        device->Close();
        return DEVICE_NO_ANSWER;
    }

    if (header.type == (uint8_t)MessageType::CONNECT_REPLY && header.bodyLength == CONNECT_REPLY_BODY_SIZE)
    {
        PortBody portBody;
        if (DeserializePortBody(reply, &portBody) && portBody.port == port)
        {
            return DEVICE_READY;
        }
        device->Close();
        return DEVICE_NO_ANSWER;
    }

    DeviceReply result = DEVICE_NO_ANSWER;
    ErrorBody error;
    if (header.type == (uint8_t)MessageType::BUSY && header.bodyLength == 0)
    {
        result = DEVICE_BUSY;
    }
    else if (header.type == (uint8_t)MessageType::ERROR_MSG && header.bodyLength == ERROR_BODY_SIZE &&
             DeserializeErrorBody(reply, &error) && error.errorCode == ERR_BAD_FRAME)
    {
        result = DEVICE_REJECTED;
    }
    if (ReadFrame(device, &header, reply, sizeof(reply)))
    {
        result = DEVICE_NO_ANSWER;   // the queue process must close the connection after BUSY or ERROR_MSG
    }
    device->Close();
    return result;
}

bool ConnectDevice(TcpConnection* device, const char* queueName, uint16_t port)
{
    ULONGLONG deadline = GetTickCount64() + DELIVERY_TIMEOUT_MS;
    for (;;)
    {
        DeviceReply reply = TryConnectDevice(device, queueName, port);
        if (reply != DEVICE_BUSY || GetTickCount64() >= deadline)
        {
            return reply == DEVICE_READY;
        }
        Sleep(20);
    }
}

bool ReadDeviceError(TcpConnection* device, uint16_t* errorCode)
{
    FrameHeader header;
    uint8_t bytes[ERROR_BODY_SIZE];
    ErrorBody error;
    if (!ReadFrame(device, &header, bytes, sizeof(bytes)) || header.type != (uint8_t)MessageType::ERROR_MSG ||
        header.bodyLength != ERROR_BODY_SIZE || !DeserializeErrorBody(bytes, &error))
    {
        return false;
    }
    *errorCode = error.errorCode;
    return true;
}

bool DeviceCanStillSend(const char* queueName, uint16_t port)
{
    TcpConnection device;
    return ConnectDevice(&device, queueName, port) && SendDeviceData(&device, 9, 0);
}

// ---------------------------------------------------------------------------------------------
// Thread counting (moved from the Step 3 tests, unchanged)
// ---------------------------------------------------------------------------------------------

/** @brief NtQueryInformationThread from ntdll (no import library is needed for one call). */
typedef LONG (NTAPI* NtQueryInformationThreadFunction)(HANDLE, ULONG, PVOID, ULONG, PULONG);
/** @brief THREADINFOCLASS value that returns the thread's start address. */
#define THREAD_QUERY_WIN32_START_ADDRESS 9

/** @brief Find the address range of the process's .exe image (its first module); false on error. */
static bool GetExeImageRange(uint32_t processId, uintptr_t* base, uintptr_t* end)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, processId);
    if (snapshot == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    MODULEENTRY32 module;
    module.dwSize = sizeof(module);
    bool ok = Module32First(snapshot, &module) != FALSE;
    if (ok)
    {
        *base = (uintptr_t)module.modBaseAddr;
        *end = *base + module.modBaseSize;
    }
    CloseHandle(snapshot);
    return ok;
}

bool CountThreads(uint32_t processId, uint32_t* ownThreads, uint32_t* allThreads)
{
    NtQueryInformationThreadFunction query = (NtQueryInformationThreadFunction)(void*)
        GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread");
    uintptr_t imageBase = 0;
    uintptr_t imageEnd = 0;
    if (query == NULL || !GetExeImageRange(processId, &imageBase, &imageEnd))
    {
        return false;
    }

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    *ownThreads = 0;
    *allThreads = 0;
    bool ok = true;
    THREADENTRY32 entry;
    entry.dwSize = sizeof(entry);
    if (Thread32First(snapshot, &entry))
    {
        do
        {
            if (entry.th32OwnerProcessID != processId)
            {
                continue;
            }
            ++*allThreads;
            HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID);
            if (thread == NULL)
            {
                continue;   // the thread has just exited
            }
            uintptr_t startAddress = 0;
            if (query(thread, THREAD_QUERY_WIN32_START_ADDRESS, &startAddress, sizeof(startAddress), NULL) != 0)
            {
                ok = false;
            }
            else if (startAddress >= imageBase && startAddress < imageEnd)
            {
                ++*ownThreads;
            }
            CloseHandle(thread);
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return ok;
}

uint32_t WaitForOwnThreadCount(uint32_t processId, uint32_t expected, DWORD timeoutMs)
{
    ULONGLONG deadline = GetTickCount64() + timeoutMs;
    uint32_t own = 0;
    uint32_t all = 0;
    for (;;)
    {
        if (!CountThreads(processId, &own, &all))
        {
            own = 0;
        }
        if (own == expected || GetTickCount64() >= deadline)
        {
            break;
        }
        Sleep(50);
    }
    printf("  OriginalQueueProc threads: %u own (expected %u), %u in total\n",
        (unsigned int)own, (unsigned int)expected, (unsigned int)all);
    return own;
}

// ---------------------------------------------------------------------------------------------
// LocalLog files
// ---------------------------------------------------------------------------------------------

bool ReadLogFile(const char* path, LogFileSummary* summary)
{
    memset(summary, 0, sizeof(*summary));
    // FILE_SHARE_WRITE: the queue process may have the file open for writing.
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(file, &size))
    {
        CloseHandle(file);
        return false;
    }
    summary->fileBytes = (uint64_t)size.QuadPart;

    bool ok = true;
    for (;;)
    {
        uint8_t record[LOG_DATA_RECORD_SIZE];
        DWORD read = 0;
        if (!ReadFile(file, record, 1, &read, NULL))
        {
            ok = false;
            break;
        }
        if (read == 0)
        {
            break;
        }
        uint32_t recordSize = record[0] == LOG_RECORD_DATA ? LOG_DATA_RECORD_SIZE
                            : record[0] == LOG_RECORD_ACKED ? LOG_ACKED_RECORD_SIZE : 0;
        if (recordSize == 0)
        {
            break;
        }
        if (!ReadFile(file, record + 1, recordSize - 1, &read, NULL))
        {
            ok = false;
            break;
        }
        if (read != recordSize - 1 ||
            Crc32(record, recordSize - LOG_CRC_SIZE) != ReadUint32Be(record + recordSize - LOG_CRC_SIZE))
        {
            break;
        }
        if (record[0] == LOG_RECORD_DATA)
        {
            ++summary->dataRecords;
            uint64_t id = ReadUint64Be(record + 1);
            if (id > summary->maxDataId)
            {
                summary->maxDataId = id;
            }
        }
        else
        {
            ++summary->ackedRecords;
        }
        summary->validBytes += recordSize;
    }
    CloseHandle(file);
    return ok;
}

bool WaitForLogRecords(const char* path, uint32_t dataRecords, uint32_t ackedRecords, DWORD timeoutMs)
{
    ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;)
    {
        LogFileSummary summary;
        if (ReadLogFile(path, &summary) && summary.dataRecords >= dataRecords && summary.ackedRecords >= ackedRecords)
        {
            return true;
        }
        if (GetTickCount64() >= deadline)
        {
            printf("  log %s: %u DATA / %u ACKED, expected %u / %u\n", path, (unsigned int)summary.dataRecords,
                (unsigned int)summary.ackedRecords, (unsigned int)dataRecords, (unsigned int)ackedRecords);
            return false;
        }
        Sleep(20);
    }
}

void BuildDataRecord(const DataBody& body, uint8_t* record)
{
    record[0] = LOG_RECORD_DATA;
    (void)SerializeDataBody(&body, record + 1);
    WriteUint32Be(record + 1 + DATA_BODY_SIZE, Crc32(record, 1 + DATA_BODY_SIZE));
}

void BuildAckedRecord(uint64_t messageId, uint8_t* record)
{
    AckBody ack;
    ack.messageId = messageId;
    record[0] = LOG_RECORD_ACKED;
    (void)SerializeAckBody(&ack, record + 1);
    WriteUint32Be(record + 1 + ACK_BODY_SIZE, Crc32(record, 1 + ACK_BODY_SIZE));
}

bool WriteWholeFile(const char* path, const uint8_t* bytes, uint32_t length)
{
    HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    DWORD written = 0;
    bool ok = (length == 0 || (WriteFile(file, bytes, length, &written, NULL) && written == length));
    return CloseHandle(file) != FALSE && ok;
}

int64_t FileSize(const char* path)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &data))
    {
        return -1;
    }
    return ((int64_t)data.nFileSizeHigh << 32) | (int64_t)data.nFileSizeLow;
}
