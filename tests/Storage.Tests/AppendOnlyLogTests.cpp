#include "../TestFramework.h"
#include "../AllocationCounter.h"
#include "StorageTestHelpers.h"

/** @brief What ReadAll delivered: count, first record and whether IDs went 1, 2, 3, ... */
struct ReadResult
{
    uint32_t count;
    uint64_t lastId;
    bool sequential;
    DataBody first;
    uint32_t stopAfter;
};

static bool Collect(const DataBody* record, void* context)
{
    ReadResult* result = static_cast<ReadResult*>(context);
    if (result->count == 0)
    {
        result->first = *record;
    }
    if (record->messageId != result->lastId + 1)
    {
        result->sequential = false;
    }
    result->lastId = record->messageId;
    ++result->count;
    return result->stopAfter == 0 || result->count < result->stopAfter;
}

static ReadResult EmptyResult()
{
    ReadResult result = {};
    result.sequential = true;
    return result;
}

TEST(AppendOnlyLogNewFileIsEmpty)
{
    char path[MAX_PATH];
    MakeLogPath("empty", path, sizeof(path));
    AppendOnlyLog log;
    ASSERT_TRUE(log.Open(path));
    ReadResult result = EmptyResult();
    ASSERT_TRUE(log.ReadAll(Collect, &result));
    ASSERT_EQ(result.count, 0u);
    log.Close();
    ASSERT_EQ(FileSize(path), 0);
    DeleteFileA(path);
    return true;
}

TEST(AppendOnlyLogWritesSharedFormatAndReadsBack)
{
    char path[MAX_PATH];
    MakeLogPath("write-read", path, sizeof(path));
    AppendOnlyLog log;
    ASSERT_TRUE(log.Open(path));
    DataBody batch[3] = { MakeMessage(1), MakeMessage(2), MakeMessage(3) };
    ASSERT_TRUE(log.AppendBatch(batch, 3));
    ASSERT_TRUE(log.Flush());
    ASSERT_EQ(FileSize(path), 3 * LOG_DATA_RECORD_SIZE);

    ReadResult result = EmptyResult();
    ASSERT_TRUE(log.ReadAll(Collect, &result));
    ASSERT_EQ(result.count, 3u);
    ASSERT_TRUE(result.sequential);
    ASSERT_TRUE(SameMessage(result.first, batch[0]));
    log.Close();

    // First record on disk: type, big-endian DataBody, big-endian CRC over type + body.
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_TRUE(file != INVALID_HANDLE_VALUE);
    uint8_t record[LOG_DATA_RECORD_SIZE];
    DWORD bytesRead = 0;
    BOOL read = ReadFile(file, record, LOG_DATA_RECORD_SIZE, &bytesRead, nullptr);
    CloseHandle(file);
    ASSERT_TRUE(read && bytesRead == LOG_DATA_RECORD_SIZE);
    uint8_t body[DATA_BODY_SIZE];
    ASSERT_TRUE(SerializeDataBody(&batch[0], body));
    ASSERT_EQ(record[0], LOG_RECORD_DATA);
    ASSERT_EQ(memcmp(record + 1, body, DATA_BODY_SIZE), 0);
    uint32_t crc = Crc32(record, 1 + DATA_BODY_SIZE);
    ASSERT_EQ(record[25], static_cast<uint8_t>(crc >> 24));
    ASSERT_EQ(record[28], static_cast<uint8_t>(crc));
    DeleteFileA(path);
    return true;
}

TEST(AppendOnlyLogReopenAppendsAfterExistingRecords)
{
    char path[MAX_PATH];
    MakeLogPath("reopen", path, sizeof(path));
    ASSERT_TRUE(WriteSequentialLog(path, 1, 2));
    ASSERT_TRUE(WriteSequentialLog(path, 3, 2));

    AppendOnlyLog log;
    ASSERT_TRUE(log.Open(path));
    ReadResult result = EmptyResult();
    ASSERT_TRUE(log.ReadAll(Collect, &result));
    ASSERT_EQ(result.count, 4u);
    ASSERT_TRUE(result.sequential);
    log.Close();
    DeleteFileA(path);
    return true;
}

TEST(AppendOnlyLogCutsIncompleteLastRecord)
{
    char path[MAX_PATH];
    MakeLogPath("truncated", path, sizeof(path));
    ASSERT_TRUE(WriteSequentialLog(path, 1, 3));
    // The third record stopped after 10 of its 29 bytes.
    ASSERT_TRUE(CutFile(path, 2 * LOG_DATA_RECORD_SIZE + 10));

    AppendOnlyLog log;
    ASSERT_TRUE(log.Open(path));
    ASSERT_EQ(FileSize(path), 2 * LOG_DATA_RECORD_SIZE);
    ReadResult result = EmptyResult();
    ASSERT_TRUE(log.ReadAll(Collect, &result));
    ASSERT_EQ(result.count, 2u);

    // A new record follows the last valid one and is readable after a restart.
    DataBody next = MakeMessage(3);
    ASSERT_TRUE(log.AppendBatch(&next, 1));
    ASSERT_TRUE(log.Flush());
    log.Close();
    ASSERT_TRUE(log.Open(path));
    result = EmptyResult();
    ASSERT_TRUE(log.ReadAll(Collect, &result));
    ASSERT_EQ(result.count, 3u);
    ASSERT_TRUE(result.sequential);
    log.Close();
    DeleteFileA(path);
    return true;
}

TEST(AppendOnlyLogStopsAtWrongCrc)
{
    char path[MAX_PATH];
    MakeLogPath("bad-crc", path, sizeof(path));
    ASSERT_TRUE(WriteSequentialLog(path, 1, 3));
    const uint8_t damaged = 0xFF;
    ASSERT_TRUE(WriteRawBytes(path, LOG_DATA_RECORD_SIZE + 5, &damaged, 1));

    AppendOnlyLog log;
    ASSERT_TRUE(log.Open(path));
    ReadResult result = EmptyResult();
    ASSERT_TRUE(log.ReadAll(Collect, &result));
    ASSERT_EQ(result.count, 1u);
    log.Close();
    ASSERT_EQ(FileSize(path), LOG_DATA_RECORD_SIZE);
    DeleteFileA(path);
    return true;
}

TEST(AppendOnlyLogStopsAtUnknownRecordType)
{
    char path[MAX_PATH];
    MakeLogPath("garbage", path, sizeof(path));
    ASSERT_TRUE(WriteSequentialLog(path, 1, 2));
    uint8_t garbage[LOG_DATA_RECORD_SIZE] = { 0x7F };
    ASSERT_TRUE(WriteRawBytes(path, -1, garbage, sizeof(garbage)));

    AppendOnlyLog log;
    ASSERT_TRUE(log.Open(path));
    ReadResult result = EmptyResult();
    ASSERT_TRUE(log.ReadAll(Collect, &result));
    ASSERT_EQ(result.count, 2u);
    log.Close();
    DeleteFileA(path);
    return true;
}

TEST(AppendOnlyLog10000RecordsAndBatchLargerThanMax)
{
    char path[MAX_PATH];
    MakeLogPath("10000", path, sizeof(path));
    ASSERT_TRUE(WriteSequentialLog(path, 1, 9850));

    AppendOnlyLog log;
    ASSERT_TRUE(log.Open(path));
    DataBody batch[150];
    for (uint32_t i = 0; i < 150; ++i)
    {
        batch[i] = MakeMessage(9851 + i);
    }
    ASSERT_TRUE(log.AppendBatch(batch, 150));
    ASSERT_TRUE(log.Flush());
    log.Close();

    ASSERT_TRUE(log.Open(path));
    ReadResult result = EmptyResult();
    ASSERT_TRUE(log.ReadAll(Collect, &result));
    ASSERT_EQ(result.count, 10000u);
    ASSERT_TRUE(result.sequential);
    ASSERT_EQ(result.lastId, 10000u);
    log.Close();
    DeleteFileA(path);
    return true;
}

TEST(AppendOnlyLogStoppedReadStillAppendsAtEnd)
{
    char path[MAX_PATH];
    MakeLogPath("stop", path, sizeof(path));
    ASSERT_TRUE(WriteSequentialLog(path, 1, 3));

    AppendOnlyLog log;
    ASSERT_TRUE(log.Open(path));
    ReadResult result = EmptyResult();
    result.stopAfter = 1;
    ASSERT_TRUE(!log.ReadAll(Collect, &result));
    ASSERT_EQ(result.count, 1u);

    DataBody next = MakeMessage(4);
    ASSERT_TRUE(log.AppendBatch(&next, 1));
    result = EmptyResult();
    ASSERT_TRUE(log.ReadAll(Collect, &result));
    ASSERT_EQ(result.count, 4u);
    ASSERT_TRUE(result.sequential);
    log.Close();
    DeleteFileA(path);
    return true;
}

TEST(AppendOnlyLogRejectsMisuse)
{
    char path[MAX_PATH];
    MakeLogPath("misuse", path, sizeof(path));
    AppendOnlyLog log;
    DataBody message = MakeMessage(1);
    ReadResult result = EmptyResult();
    ASSERT_TRUE(!log.AppendBatch(&message, 1));
    ASSERT_TRUE(!log.Flush());
    ASSERT_TRUE(!log.ReadAll(Collect, &result));
    ASSERT_TRUE(!log.Open(nullptr));

    ASSERT_TRUE(log.Open(path));
    ASSERT_TRUE(!log.Open(path));
    ASSERT_TRUE(!log.AppendBatch(nullptr, 1));
    ASSERT_TRUE(log.AppendBatch(nullptr, 0));
    ASSERT_TRUE(!log.ReadAll(nullptr, nullptr));
    log.Close();
    log.Close();
    ASSERT_EQ(FileSize(path), 0);
    DeleteFileA(path);
    return true;
}

TEST(AppendOnlyLogFreesEverything)
{
    char path[MAX_PATH];
    MakeLogPath("leak", path, sizeof(path));
    const long before = liveAllocationCount;
    {
        AppendOnlyLog log;
        ASSERT_TRUE(log.Open(path));
        DataBody batch[2] = { MakeMessage(1), MakeMessage(2) };
        ASSERT_TRUE(log.AppendBatch(batch, 2));
        ReadResult result = EmptyResult();
        ASSERT_TRUE(log.ReadAll(Collect, &result));
    }
    ASSERT_EQ(liveAllocationCount, before);
    DeleteFileA(path);
    return true;
}
