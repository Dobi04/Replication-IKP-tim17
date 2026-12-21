#include "../TestFramework.h"
#include "../AllocationCounter.h"
#include "StorageTestHelpers.h"

#include "Storage/LogIndex.h"

TEST(LogIndexEmptyLog)
{
    char path[MAX_PATH];
    MakeLogPath("index-empty", path, sizeof(path));
    LogIndex index;
    ASSERT_TRUE(index.Rebuild(path));
    ASSERT_EQ(index.GetMaxId(), 0u);
    ASSERT_TRUE(!index.Contains(1));
    DeleteFileA(path);
    return true;
}

TEST(LogIndexRebuildFromLog)
{
    char path[MAX_PATH];
    MakeLogPath("index-rebuild", path, sizeof(path));
    ASSERT_TRUE(WriteSequentialLog(path, 1, 5));
    LogIndex index;
    ASSERT_TRUE(index.Rebuild(path));
    for (uint64_t id = 1; id <= 5; ++id)
    {
        ASSERT_TRUE(index.Contains(id));
    }
    ASSERT_TRUE(!index.Contains(0));
    ASSERT_TRUE(!index.Contains(6));
    ASSERT_EQ(index.GetMaxId(), 5u);
    DeleteFileA(path);
    return true;
}

TEST(LogIndexIgnoresIncompleteLastRecord)
{
    char path[MAX_PATH];
    MakeLogPath("index-truncated", path, sizeof(path));
    ASSERT_TRUE(WriteSequentialLog(path, 1, 4));
    ASSERT_TRUE(CutFile(path, 3 * LOG_DATA_RECORD_SIZE + 20));
    LogIndex index;
    ASSERT_TRUE(index.Rebuild(path));
    ASSERT_TRUE(index.Contains(3));
    ASSERT_TRUE(!index.Contains(4));
    ASSERT_EQ(index.GetMaxId(), 3u);
    DeleteFileA(path);
    return true;
}

TEST(LogIndexDuplicateIdsInLog)
{
    char path[MAX_PATH];
    MakeLogPath("index-duplicates", path, sizeof(path));
    {
        AppendOnlyLog log;
        ASSERT_TRUE(log.Open(path));
        DataBody batch[3] = { MakeMessage(5), MakeMessage(7), MakeMessage(5) };
        ASSERT_TRUE(log.AppendBatch(batch, 3));
        ASSERT_TRUE(log.Flush());
    }
    LogIndex index;
    ASSERT_TRUE(index.Rebuild(path));
    ASSERT_TRUE(index.Contains(5));
    ASSERT_TRUE(index.Contains(7));
    ASSERT_TRUE(!index.Contains(6));
    ASSERT_EQ(index.GetMaxId(), 7u);
    DeleteFileA(path);
    return true;
}

TEST(LogIndexAddUpdatesContainsAndMax)
{
    LogIndex index;
    ASSERT_TRUE(index.Add(10));
    ASSERT_TRUE(index.Add(3));
    ASSERT_TRUE(index.Add(10));
    ASSERT_TRUE(index.Contains(10));
    ASSERT_TRUE(index.Contains(3));
    ASSERT_TRUE(!index.Contains(4));
    ASSERT_EQ(index.GetMaxId(), 10u);
    return true;
}

TEST(LogIndexRebuildReplacesPreviousContent)
{
    char path[MAX_PATH];
    MakeLogPath("index-replace", path, sizeof(path));
    ASSERT_TRUE(WriteSequentialLog(path, 1, 2));
    LogIndex index;
    ASSERT_TRUE(index.Add(99));
    ASSERT_TRUE(index.Rebuild(path));
    ASSERT_TRUE(!index.Contains(99));
    ASSERT_TRUE(index.Contains(2));
    ASSERT_EQ(index.GetMaxId(), 2u);
    DeleteFileA(path);
    return true;
}

TEST(LogIndexFailedRebuildKeepsPreviousContent)
{
    LogIndex index;
    ASSERT_TRUE(index.Add(8));
    ASSERT_TRUE(!index.Rebuild("Z:\\ikp17-missing-folder\\nothing\\log.bin"));
    ASSERT_TRUE(!index.Rebuild(nullptr));
    ASSERT_TRUE(index.Contains(8));
    ASSERT_EQ(index.GetMaxId(), 8u);
    return true;
}

TEST(LogIndex10000Records)
{
    char path[MAX_PATH];
    MakeLogPath("index-10000", path, sizeof(path));
    ASSERT_TRUE(WriteSequentialLog(path, 1, 10000));
    LogIndex index;
    ASSERT_TRUE(index.Rebuild(path));
    for (uint64_t id = 1; id <= 10000; ++id)
    {
        ASSERT_TRUE(index.Contains(id));
    }
    ASSERT_TRUE(!index.Contains(10001));
    ASSERT_EQ(index.GetMaxId(), 10000u);
    DeleteFileA(path);
    return true;
}

TEST(LogIndexFreesEverything)
{
    char path[MAX_PATH];
    MakeLogPath("index-leak", path, sizeof(path));
    ASSERT_TRUE(WriteSequentialLog(path, 1, 1000));
    const long before = liveAllocationCount;
    {
        LogIndex index;
        ASSERT_TRUE(index.Rebuild(path));
        ASSERT_TRUE(index.Rebuild(path));
        ASSERT_TRUE(index.Add(5000));
    }
    ASSERT_EQ(liveAllocationCount, before);
    DeleteFileA(path);
    return true;
}
