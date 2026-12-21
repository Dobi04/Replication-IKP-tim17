#pragma once

// Helpers shared by the tests that run the real OriginalQueueProc.exe (Step 3 to Step 5 tests).

#include "Common/Protocol.h"
#include "Net/TcpConnection.h"
#include "../../src/apps/OriginalMaster/ProcessLauncher.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <stdint.h>

/** @brief Environment variable read by OriginalQueueProc.exe for its log folder (see LocalLog.h). */
#define TEST_DATA_DIR_ENV "REPLICATION_ORIGINAL_DATA_DIR"
/** @brief Default wait for messages to arrive at the fake Copy. */
#define DELIVERY_TIMEOUT_MS 15000

/** @brief Build a measurement; messageId is set to a value the queue must ignore. */
DataBody MakeMeasurement(uint32_t deviceNumber, uint32_t sequence);

/** @brief Return true if two bodies carry the same measurement (deviceNumber and the three values). */
bool SameMeasurement(const DataBody& a, const DataBody& b);

/**
 * @brief Fresh, empty log folder for one test: "%TEMP%\ikp17-<pid>-<n>".
 * The constructor creates it and points TEST_DATA_DIR_ENV at it (queue processes started afterwards
 * inherit it); the destructor restores the previous value and deletes the folder with its files.
 * Declare it before the guards that terminate the queue processes, so they end first and release
 * their log files.
 */
class TestDataDir
{
public:
    TestDataDir();
    ~TestDataDir();
    TestDataDir(const TestDataDir&) = delete;
    TestDataDir& operator=(const TestDataDir&) = delete;

    /** @brief Return true if the folder exists and the variable was set. */
    bool IsReady() const;
    /** @brief Return the folder path. */
    const char* Path() const;
    /** @brief Build "<folder>\<queueName>.log". */
    bool LogPath(const char* queueName, char* path, DWORD capacity) const;
    /** @brief Build "<folder>\<queueName>.integrity" (staging file of the integrity update). */
    bool StagingPath(const char* queueName, char* path, DWORD capacity) const;
    /** @brief Delete the folder and its files now (also done by the destructor); false if something is left. */
    bool Remove();

private:
    char path_[MAX_PATH];
    char previous_[MAX_PATH];
    bool hadPrevious_;
    bool ready_;
    bool removed_;
};

/** @brief Number of test data folders that could not be deleted (reported by main). */
uint32_t LeftoverDataDirCount();

/** @brief Terminates the queue process when the test returns, also after a failed ASSERT. */
struct QueueProcGuard
{
    uint32_t processId;
    HANDLE process;     // owned, NULL when nothing runs
    HANDLE stopEvent;   // owned

    QueueProcGuard() : processId(0), process(NULL), stopEvent(NULL) {}
    ~QueueProcGuard() { Terminate(); }
    /** @brief Terminate the process now (and wait until it has exited): a crash, not a graceful stop. */
    void Terminate();
    QueueProcGuard(const QueueProcGuard&) = delete;
    QueueProcGuard& operator=(const QueueProcGuard&) = delete;
};

/** @brief Start OriginalQueueProc.exe for queueName the same way OriginalMaster does. */
bool StartQueueProc(const char* queueName, QueueProcGuard* guard, uint16_t* port);

/**
 * @brief Send one request frame with a QueueNameBody to OriginalMaster and read the reply frame.
 * @return false if the master cannot be reached or closes the connection without a reply.
 */
bool RequestFromMaster(uint8_t type, const char* queueName, FrameHeader* reply, uint8_t* replyBody,
    uint32_t capacity);

/** @brief Send CONNECT to OriginalMaster and return the port from CONNECT_REPLY. */
bool RequestPort(const char* queueName, uint16_t* port);

/** @brief Wait until OriginalMaster.exe listens on its port. */
bool WaitForMaster();

/** @brief Send GET_MESSAGES the way ClientLib does. */
bool SendGetMessages(TcpConnection* device);

/** @brief Send one DEVICE_DATA frame, the way ClientLib.SendMessage does. */
bool SendDeviceData(TcpConnection* device, uint32_t deviceNumber, uint32_t sequence);

/** @brief How the queue process answered the CONNECT of a device. */
enum DeviceReply
{
    DEVICE_READY,          // CONNECT_REPLY with the right port
    DEVICE_BUSY,           // BUSY, then the connection was closed
    DEVICE_REJECTED,       // ERROR_MSG(ERR_BAD_FRAME), then the connection was closed
    DEVICE_NO_ANSWER       // anything else
};

/** @brief Connect to the queue process and send CONNECT once; the device stays open only for DEVICE_READY. */
DeviceReply TryConnectDevice(TcpConnection* device, const char* queueName, uint16_t port);

/**
 * @brief Connect a device the way ClientLib does: repeat while the queue process answers BUSY, at most
 * DELIVERY_TIMEOUT_MS. @return true after CONNECT_REPLY.
 */
bool ConnectDevice(TcpConnection* device, const char* queueName, uint16_t port);

/** @brief Read one ERROR_MSG from the queue process; false if anything else arrives. */
bool ReadDeviceError(TcpConnection* device, uint16_t* errorCode);

/** @brief Connect a new device and send one measurement: proves the queue process still serves devices. */
bool DeviceCanStillSend(const char* queueName, uint16_t port);

/**
 * @brief Count the threads of a process: all of them, and those started by our own code (start address
 * in the .exe image; Windows' parallel loader threads are not counted). @return false on error.
 */
bool CountThreads(uint32_t processId, uint32_t* ownThreads, uint32_t* allThreads);

/** @brief Wait until the process has exactly expected threads of its own; returns the last count seen. */
uint32_t WaitForOwnThreadCount(uint32_t processId, uint32_t expected, DWORD timeoutMs);

/** @brief Valid records found by ReadLogFile. */
struct LogFileSummary
{
    uint32_t dataRecords;
    uint32_t ackedRecords;
    uint64_t validBytes;     // length of the valid prefix
    uint64_t fileBytes;      // file size
    uint64_t maxDataId;
};

/**
 * @brief Read a LocalLog file the way LocalLog::Recover does (without changing it); also works while
 * the queue process has it open. @return false if the file cannot be opened or read.
 */
bool ReadLogFile(const char* path, LogFileSummary* summary);

/** @brief Wait until the log at path has at least dataRecords DATA and ackedRecords ACKED records. */
bool WaitForLogRecords(const char* path, uint32_t dataRecords, uint32_t ackedRecords, DWORD timeoutMs);

/** @brief Build a complete DATA log record (LOG_DATA_RECORD_SIZE bytes). */
void BuildDataRecord(const DataBody& body, uint8_t* record);
/** @brief Build a complete ACKED log record (LOG_ACKED_RECORD_SIZE bytes). */
void BuildAckedRecord(uint64_t messageId, uint8_t* record);
/** @brief Create (or replace) a file with exactly these bytes. */
bool WriteWholeFile(const char* path, const uint8_t* bytes, uint32_t length);
/** @brief Return the size of a file, or -1 on error. */
int64_t FileSize(const char* path);
