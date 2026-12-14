#include "../TestFramework.h"
#include "Common/LogFormat.h"
#include "Common/Protocol.h"
#include "../../src/apps/OriginalQueueProc/LocalLog.h"
#include "../../src/apps/OriginalQueueProc/PendingQueue.h"
#include "QueueProcTestHelpers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

// Step 4 unit tests for LocalLog (src/apps/OriginalQueueProc/LocalLog.cpp is compiled into this project).
// Each test works in its own TestDataDir and writes or inspects the log file directly.

/** @brief Wide-character copy of an ASCII path (test folders live under %TEMP%, which is ASCII here). */
static bool ToWide(const char* path, wchar_t* wide, size_t capacity)
{
    size_t converted = 0;
    return mbstowcs_s(&converted, wide, capacity, path, _TRUNCATE) == 0;
}

/** @brief Open and recover a log; the pending array has PENDING_QUEUE_CAPACITY entries. */
struct RecoveredLog
{
    LocalLog log;
    DataBody pending[PENDING_QUEUE_CAPACITY];
    uint32_t pendingCount;
    uint64_t maxId;
    uint64_t discarded;

    bool OpenAndRecover(const char* path)
    {
        wchar_t wide[MAX_PATH];
        pendingCount = 0;
        maxId = 0;
        discarded = 0;
        return ToWide(path, wide, MAX_PATH) && log.Open(wide) &&
               log.Recover(pending, PENDING_QUEUE_CAPACITY, &pendingCount, &maxId, &discarded);
    }
};

/** @brief Body with this ID and values derived from it. */
static DataBody BodyWithId(uint64_t messageId)
{
    DataBody body = MakeMeasurement((uint32_t)(messageId % 7), (uint32_t)messageId);
    body.messageId = messageId;
    return body;
}

TEST(LocalLogAppendAndRecoverRoundTrip)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char path[MAX_PATH];
    ASSERT_TRUE(data.LogPath("round-trip", path, MAX_PATH));

    RecoveredLog* first = new RecoveredLog();   // ~24 KB pending array: keep it off the stack
    ASSERT_TRUE(first->OpenAndRecover(path));
    ASSERT_EQ(first->pendingCount, 0u);         // a new, empty file
    ASSERT_EQ(first->maxId, 0u);
    for (uint64_t id = 1; id <= 6; ++id)
    {
        ASSERT_TRUE(first->log.AppendData(BodyWithId(id)));
    }
    // ACKs out of order, one repeated, one for an unknown ID: only 2, 3 and 5 count.
    ASSERT_TRUE(first->log.AppendAcked(5));
    ASSERT_TRUE(first->log.AppendAcked(2));
    ASSERT_TRUE(first->log.AppendAcked(3));
    ASSERT_TRUE(first->log.AppendAcked(2));
    ASSERT_TRUE(first->log.AppendAcked(99));
    ASSERT_TRUE(!first->log.IsFailed());
    first->log.Close();
    ASSERT_TRUE(!first->log.AppendData(BodyWithId(7)));   // closed: no appends
    delete first;

    ASSERT_EQ(FileSize(path), (int64_t)(6 * LOG_DATA_RECORD_SIZE + 5 * LOG_ACKED_RECORD_SIZE));

    RecoveredLog* second = new RecoveredLog();
    ASSERT_TRUE(second->OpenAndRecover(path));
    ASSERT_EQ(second->maxId, 6u);
    ASSERT_EQ(second->discarded, 0u);
    ASSERT_EQ(second->pendingCount, 3u);   // DATA without ACKED: 1, 4, 6, in ID order, full bodies
    ASSERT_EQ(second->pending[0].messageId, 1u);
    ASSERT_EQ(second->pending[1].messageId, 4u);
    ASSERT_EQ(second->pending[2].messageId, 6u);
    ASSERT_TRUE(SameMeasurement(second->pending[1], BodyWithId(4)));

    // Appends continue after the recovered records.
    ASSERT_TRUE(second->log.AppendData(BodyWithId(7)));
    ASSERT_TRUE(second->log.AppendAcked(1));
    second->log.Close();
    delete second;

    RecoveredLog* third = new RecoveredLog();
    ASSERT_TRUE(third->OpenAndRecover(path));
    ASSERT_EQ(third->maxId, 7u);
    ASSERT_EQ(third->pendingCount, 3u);   // 4, 6, 7
    ASSERT_EQ(third->pending[0].messageId, 4u);
    ASSERT_EQ(third->pending[2].messageId, 7u);
    delete third;
    return true;
}

TEST(LocalLogRecoverRequiresOpenAndIsOnce)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char path[MAX_PATH];
    ASSERT_TRUE(data.LogPath("once", path, MAX_PATH));

    RecoveredLog* log = new RecoveredLog();
    ASSERT_TRUE(!log->log.AppendData(BodyWithId(1)));   // not open
    ASSERT_TRUE(!log->log.Recover(log->pending, PENDING_QUEUE_CAPACITY, &log->pendingCount, &log->maxId, NULL));
    wchar_t wide[MAX_PATH];
    ASSERT_TRUE(ToWide(path, wide, MAX_PATH));
    ASSERT_TRUE(log->log.Open(wide));
    ASSERT_TRUE(!log->log.Open(wide));                  // already open
    ASSERT_TRUE(!log->log.AppendAcked(1));              // not recovered yet
    ASSERT_TRUE(!log->log.Recover(NULL, PENDING_QUEUE_CAPACITY, &log->pendingCount, &log->maxId, NULL));
    ASSERT_TRUE(log->log.Recover(log->pending, PENDING_QUEUE_CAPACITY, &log->pendingCount, &log->maxId, NULL));
    ASSERT_TRUE(!log->log.Recover(log->pending, PENDING_QUEUE_CAPACITY, &log->pendingCount, &log->maxId, NULL));
    ASSERT_TRUE(log->log.AppendData(BodyWithId(1)));
    delete log;
    return true;
}

/** @brief Write DATA 1..3 and ACKED 2 as valid records, then the given tail bytes. */
static bool WriteLogWithTail(const char* path, const uint8_t* tail, uint32_t tailLength, uint32_t* validLength)
{
    uint8_t bytes[3 * LOG_DATA_RECORD_SIZE + LOG_ACKED_RECORD_SIZE + 64];
    uint32_t length = 0;
    for (uint64_t id = 1; id <= 3; ++id)
    {
        BuildDataRecord(BodyWithId(id), bytes + length);
        length += LOG_DATA_RECORD_SIZE;
    }
    BuildAckedRecord(2, bytes + length);
    length += LOG_ACKED_RECORD_SIZE;
    *validLength = length;
    if (tailLength > 64)
    {
        return false;
    }
    if (tailLength > 0)
    {
        memcpy(bytes + length, tail, tailLength);
    }
    return WriteWholeFile(path, bytes, length + tailLength);
}

TEST(LocalLogCutsTruncatedLastRecord)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char path[MAX_PATH];
    ASSERT_TRUE(data.LogPath("truncated", path, MAX_PATH));

    // DATA 4 cut in half, as after a crash in the middle of a write.
    uint8_t record[LOG_DATA_RECORD_SIZE];
    BuildDataRecord(BodyWithId(4), record);
    uint32_t validLength = 0;
    ASSERT_TRUE(WriteLogWithTail(path, record, LOG_DATA_RECORD_SIZE / 2, &validLength));

    RecoveredLog* log = new RecoveredLog();
    ASSERT_TRUE(log->OpenAndRecover(path));
    ASSERT_EQ(log->discarded, (uint64_t)(LOG_DATA_RECORD_SIZE / 2));
    ASSERT_EQ(log->maxId, 3u);             // the cut message never counted
    ASSERT_EQ(log->pendingCount, 2u);      // 1 and 3
    ASSERT_EQ(log->pending[0].messageId, 1u);
    ASSERT_EQ(log->pending[1].messageId, 3u);
    ASSERT_EQ(FileSize(path), (int64_t)validLength);   // the file itself was truncated

    // The next record directly follows the valid ones.
    ASSERT_TRUE(log->log.AppendData(BodyWithId(4)));
    delete log;
    ASSERT_EQ(FileSize(path), (int64_t)(validLength + LOG_DATA_RECORD_SIZE));
    LogFileSummary summary;
    ASSERT_TRUE(ReadLogFile(path, &summary));
    ASSERT_EQ(summary.dataRecords, 4u);
    ASSERT_EQ(summary.validBytes, summary.fileBytes);

    // A cut ACKED record (here: only its type byte) is cut off the same way.
    uint8_t acked[LOG_ACKED_RECORD_SIZE];
    BuildAckedRecord(1, acked);
    ASSERT_TRUE(WriteLogWithTail(path, acked, 1, &validLength));
    RecoveredLog* again = new RecoveredLog();
    ASSERT_TRUE(again->OpenAndRecover(path));
    ASSERT_EQ(again->discarded, 1u);
    ASSERT_EQ(again->pendingCount, 2u);    // the ACKED for 1 did not count
    delete again;
    ASSERT_EQ(FileSize(path), (int64_t)validLength);
    return true;
}

TEST(LocalLogCutsRecordWithWrongCrcAndEverythingAfter)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char path[MAX_PATH];
    ASSERT_TRUE(data.LogPath("bad-crc", path, MAX_PATH));

    // DATA 4 with one flipped payload bit, followed by a valid DATA 5: reading stops at DATA 4.
    uint8_t tail[2 * LOG_DATA_RECORD_SIZE];
    BuildDataRecord(BodyWithId(4), tail);
    tail[10] ^= 0x01;
    BuildDataRecord(BodyWithId(5), tail + LOG_DATA_RECORD_SIZE);
    uint32_t validLength = 0;
    ASSERT_TRUE(WriteLogWithTail(path, tail, sizeof(tail), &validLength));

    RecoveredLog* log = new RecoveredLog();
    ASSERT_TRUE(log->OpenAndRecover(path));
    ASSERT_EQ(log->discarded, (uint64_t)sizeof(tail));
    ASSERT_EQ(log->maxId, 3u);
    ASSERT_EQ(log->pendingCount, 2u);
    delete log;
    ASSERT_EQ(FileSize(path), (int64_t)validLength);

    // An unknown record type is an invalid tail as well.
    uint8_t unknown[4] = { 0x7F, 1, 2, 3 };
    ASSERT_TRUE(WriteLogWithTail(path, unknown, sizeof(unknown), &validLength));
    RecoveredLog* again = new RecoveredLog();
    ASSERT_TRUE(again->OpenAndRecover(path));
    ASSERT_EQ(again->discarded, (uint64_t)sizeof(unknown));
    ASSERT_EQ(again->pendingCount, 2u);
    delete again;
    return true;
}

TEST(LocalLogEmptyFileAndCorruptFirstRecord)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char path[MAX_PATH];
    ASSERT_TRUE(data.LogPath("empty", path, MAX_PATH));

    ASSERT_TRUE(WriteWholeFile(path, NULL, 0));
    RecoveredLog* log = new RecoveredLog();
    ASSERT_TRUE(log->OpenAndRecover(path));
    ASSERT_EQ(log->pendingCount, 0u);
    ASSERT_EQ(log->maxId, 0u);
    ASSERT_EQ(log->discarded, 0u);
    delete log;
    ASSERT_EQ(FileSize(path), 0);

    // Garbage from the first byte on: everything is cut, the log is empty again.
    uint8_t garbage[7] = { 0, 0, 0, 0, 0, 0, 0 };
    ASSERT_TRUE(WriteWholeFile(path, garbage, sizeof(garbage)));
    RecoveredLog* again = new RecoveredLog();
    ASSERT_TRUE(again->OpenAndRecover(path));
    ASSERT_EQ(again->pendingCount, 0u);
    ASSERT_EQ(again->maxId, 0u);
    ASSERT_EQ(again->discarded, (uint64_t)sizeof(garbage));
    delete again;
    ASSERT_EQ(FileSize(path), 0);
    return true;
}

TEST(LocalLogRejectsDecreasingIdsAndTooManyPending)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char path[MAX_PATH];
    ASSERT_TRUE(data.LogPath("out-of-order", path, MAX_PATH));

    // Valid CRCs, but DATA 2 after DATA 3: the log was not written by LocalLog; refuse to guess.
    uint8_t bytes[2 * LOG_DATA_RECORD_SIZE];
    BuildDataRecord(BodyWithId(3), bytes);
    BuildDataRecord(BodyWithId(2), bytes + LOG_DATA_RECORD_SIZE);
    ASSERT_TRUE(WriteWholeFile(path, bytes, sizeof(bytes)));
    RecoveredLog* log = new RecoveredLog();
    ASSERT_TRUE(!log->OpenAndRecover(path));
    ASSERT_TRUE(!log->log.AppendData(BodyWithId(4)));   // appends stay disabled
    delete log;
    ASSERT_EQ(FileSize(path), (int64_t)sizeof(bytes));  // nothing was cut

    // More pending messages than the work area holds: refused. With room to spare it works, and
    // holes left by ACKED records are reused (compaction), so 8 slots hold a long log of 4 pending.
    char longPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath("long", longPath, MAX_PATH));
    const uint32_t records = 200;
    uint8_t* longLog = (uint8_t*)malloc(records * (LOG_DATA_RECORD_SIZE + LOG_ACKED_RECORD_SIZE));
    ASSERT_TRUE(longLog != NULL);
    uint32_t length = 0;
    for (uint64_t id = 1; id <= records; ++id)
    {
        BuildDataRecord(BodyWithId(id), longLog + length);
        length += LOG_DATA_RECORD_SIZE;
        if (id > 4)
        {
            BuildAckedRecord(id - 4, longLog + length);   // always 4 or 5 pending
            length += LOG_ACKED_RECORD_SIZE;
        }
    }
    bool written = WriteWholeFile(longPath, longLog, length);
    free(longLog);
    ASSERT_TRUE(written);

    wchar_t wide[MAX_PATH];
    ASSERT_TRUE(ToWide(longPath, wide, MAX_PATH));
    DataBody small[8];
    uint32_t pendingCount = 0;
    uint64_t maxId = 0;
    LocalLog fits;
    ASSERT_TRUE(fits.Open(wide));
    ASSERT_TRUE(fits.Recover(small, 8, &pendingCount, &maxId, NULL));
    ASSERT_EQ(pendingCount, 4u);
    ASSERT_EQ(small[0].messageId, (uint64_t)records - 3);
    ASSERT_EQ(small[3].messageId, (uint64_t)records);
    ASSERT_EQ(maxId, (uint64_t)records);
    fits.Close();

    LocalLog tooSmall;
    ASSERT_TRUE(tooSmall.Open(wide));
    ASSERT_TRUE(!tooSmall.Recover(small, 4, &pendingCount, &maxId, NULL));   // 5 pending at one point
    tooSmall.Close();
    return true;
}

TEST(LocalLogBuildPathUsesEnvironmentFolder)
{
    TestDataDir data;   // sets REPLICATION_ORIGINAL_DATA_DIR
    ASSERT_TRUE(data.IsReady());

    wchar_t path[LOCAL_LOG_PATH_CAPACITY];
    ASSERT_TRUE(LocalLog::BuildPath("red1", path, LOCAL_LOG_PATH_CAPACITY));
    char expected[MAX_PATH];
    ASSERT_TRUE(data.LogPath("red1", expected, MAX_PATH));
    wchar_t expectedWide[MAX_PATH];
    ASSERT_TRUE(ToWide(expected, expectedWide, MAX_PATH));
    ASSERT_TRUE(wcscmp(path, expectedWide) == 0);

    ASSERT_TRUE(!LocalLog::BuildPath(NULL, path, LOCAL_LOG_PATH_CAPACITY));
    ASSERT_TRUE(!LocalLog::BuildPath("", path, LOCAL_LOG_PATH_CAPACITY));
    ASSERT_TRUE(!LocalLog::BuildPath("red1", path, 8));   // does not fit
    return true;
}

TEST(PendingQueueWritesLogBeforeQueuing)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char path[MAX_PATH];
    ASSERT_TRUE(data.LogPath("queue-log", path, MAX_PATH));

    RecoveredLog* log = new RecoveredLog();
    PendingQueue* queue = new PendingQueue();
    ASSERT_TRUE(log->OpenAndRecover(path));
    queue->AttachLog(&log->log);

    uint64_t id = 0;
    ASSERT_TRUE(queue->Enqueue(MakeMeasurement(1, 0), 0, &id));
    ASSERT_EQ(id, 1u);
    ASSERT_TRUE(queue->Enqueue(MakeMeasurement(1, 1), 0, &id));
    LogFileSummary summary;
    ASSERT_TRUE(ReadLogFile(path, &summary));
    ASSERT_EQ(summary.dataRecords, 2u);   // both records are in the file before Enqueue returned
    ASSERT_EQ(summary.maxDataId, 2u);

    // A failed append: the message is not queued and its ID is not used.
    log->log.Close();
    ASSERT_TRUE(!queue->Enqueue(MakeMeasurement(1, 2), 0, &id));
    ASSERT_EQ(queue->Size(), 2u);
    ASSERT_EQ(queue->NextMessageId(), 3u);
    delete queue;
    delete log;
    return true;
}
