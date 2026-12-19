# Step 1 - Repository Status (Member B: DataStructures / Storage)

Status date: 2026-12-19
Branch: `b/data-structures-and-storages`, merged into `development` with PR #10 (`c1c1254`)

This file was written after the merge. The build and test results below were run again on 2026-12-19 on
`b/step-2-copy-master` (`f461474`), which contains the same Step 1 code.

## 1. Scope

Step 1 for Member B covers the own data structures, the Copy-side storage and their real tests:

- data structures without STL: `DynamicArray`, `LinkedList`, `Queue`, `RingBuffer`, `HashMap` (`uint64_t` key)
  and `StringHashMap`;
- `AppendOnlyLog`: the Copy-side message log in the shared format from `Common/LogFormat.h`;
- `LogIndex`: the set of stored message IDs, rebuilt from the log;
- tests in `DataStructures.Tests` and `Storage.Tests`, including leak checks with an allocation counter.

Member A's Step 1 work (`Common`, `Net`) is not part of this branch.

## 2. Commits

| Commit | Description |
|---|---|
| `b821a10` | `feat(storage): implement data structures, append-only log and log index with real tests` |

## 3. Implemented Components

### 3.1 `DataStructures`

Every structure stores `void*` values. It owns only its internal memory (array, nodes, key copies), never the
stored values: the caller frees those. None of the structures is thread-safe.

| File | Content |
|---|---|
| `DynamicArray.h/.cpp` | Growable array: `Push` (doubles the capacity when full), `Pop`, `At`, `Set`, `Size`, `IsEmpty`, `Clear` (keeps the capacity). Allocates on the first `Push`. |
| `LinkedList.h/.cpp` | Singly linked list: `Append`, `Remove` (first node with the value), `PopFront`, `PeekFront`, `Size`, `IsEmpty`, `Clear`. |
| `Queue.h/.cpp` | FIFO queue: `Push`, `Pop`, `Peek`, `Size`, `IsEmpty`, `Clear`. |
| `RingBuffer.h/.cpp` | Fixed-capacity FIFO: `Push` returns `false` when full; `Pop`, `Peek`, `Size`, `IsEmpty`, `Clear`. A capacity of 0 (or a failed allocation) rejects every `Push`. |
| `HashMap.h/.cpp` | `HashMap` (`uint64_t` key) and `StringHashMap` (null-terminated key, stored as a copy): `Put` (replaces an existing value), `Get`, `Remove`, `Contains`, `Size`. Separate chaining, 16 buckets at start, doubled when the number of entries reaches the number of buckets. |

### 3.2 `Storage`

| File | Content |
|---|---|
| `AppendOnlyLog.h/.cpp` | `Open` reads the file from the start and cuts off everything after the first incomplete record or record with a wrong CRC. `AppendBatch` writes up to 64 records per `WriteFile` and does not flush. `Flush` calls `FlushFileBuffers`. `ReadAll` calls a callback for every valid record, oldest first, then returns to appending. A record is 29 B: type (1 B) + `DataBody` (24 B) + CRC-32 (4 B), using `Crc32` from `Common`. |
| `LogIndex.h/.cpp` | `Rebuild(logPath)` replaces the index with the IDs read from the log and keeps the previous content if it fails. `Add`, `Contains`, `GetMaxId` (0 when empty). The log is the source of truth; the index is never written to disk. |

No `.sln` changes. No files owned by Member A were modified.

## 4. x64 Debug Build

Command run (Git Bash):

```bash
"/c/Program Files/Microsoft Visual Studio/18/Community/MSBuild/Current/Bin/MSBuild.exe" Replication.sln -t:Rebuild -p:Configuration=Debug -p:Platform=x64 -m -v:minimal -nologo
```

Result: **Build succeeded**, **0 errors**, **0 warnings**.

## 5. Tests

| Executable | Result |
|---|---|
| `bin\x64\Debug\DataStructures.Tests.exe` | exit code `0`, **33 PASS, 0 FAIL** |
| `bin\x64\Debug\Storage.Tests.exe` | exit code `0`, **19 PASS, 0 FAIL** |

The Step 0 placeholder tests (`ASSERT_TRUE(true)`) in both projects were replaced by real tests.
Every structure and both storage classes have a `...FreesEverything` test: `tests/AllocationCounter.h` replaces
the global `operator new`/`delete` in the test executable, and the test checks that the number of live
allocations is the same before and after the object's lifetime.

| File | Count | Tests |
|---|---|---|
| `DynamicArrayTests.cpp` | 5 | `DynamicArrayEmpty`, `DynamicArrayOneElement`, `DynamicArrayGrowsTo10000AndKeepsOrder`, `DynamicArrayClearKeepsArrayUsable`, `DynamicArrayFreesEverything` |
| `LinkedListTests.cpp` | 6 | `LinkedListEmpty`, `LinkedListOneElement`, `LinkedListRemoveHeadMiddleTail`, `LinkedListRemoveOnlyElement`, `LinkedList10000InOrder`, `LinkedListFreesEverything` |
| `QueueTests.cpp` | 5 | `QueueEmpty`, `QueueOneElement`, `QueueFifo10000`, `QueueUsableAfterEmptyingAndClear`, `QueueFreesEverything` |
| `RingBufferTests.cpp` | 7 | `RingBufferEmpty`, `RingBufferZeroCapacityRejectsPush`, `RingBufferOneElement`, `RingBufferFullAndWrapAround`, `RingBuffer10000ThroughSmallBuffer`, `RingBufferClear`, `RingBufferFreesEverything` |
| `HashMapTests.cpp` | 10 | `HashMapEmpty`, `HashMapOneElementAndOverwrite`, `HashMapCollisionsInOneBucket`, `HashMap10000GrowAndRemove`, `HashMapFreesEverything`, `StringHashMapEmptyAndNullKey`, `StringHashMapCopiesKey`, `StringHashMapOverwriteAndRemove`, `StringHashMap10000GrowAndRemove`, `StringHashMapFreesKeysAndNodes` |
| `AppendOnlyLogTests.cpp` | 10 | `AppendOnlyLogNewFileIsEmpty`, `AppendOnlyLogWritesSharedFormatAndReadsBack`, `AppendOnlyLogReopenAppendsAfterExistingRecords`, `AppendOnlyLogCutsIncompleteLastRecord`, `AppendOnlyLogStopsAtWrongCrc`, `AppendOnlyLogStopsAtUnknownRecordType`, `AppendOnlyLog10000RecordsAndBatchLargerThanMax`, `AppendOnlyLogStoppedReadStillAppendsAtEnd`, `AppendOnlyLogRejectsMisuse`, `AppendOnlyLogFreesEverything` |
| `LogIndexTests.cpp` | 9 | `LogIndexEmptyLog`, `LogIndexRebuildFromLog`, `LogIndexIgnoresIncompleteLastRecord`, `LogIndexDuplicateIdsInLog`, `LogIndexAddUpdatesContainsAndMax`, `LogIndexRebuildReplacesPreviousContent`, `LogIndexFailedRebuildKeepsPreviousContent`, `LogIndex10000Records`, `LogIndexFreesEverything` |

## 6. Known Limitations

| Item | Plan |
|---|---|
| `AppendOnlyLog` and `LogIndex` are not thread-safe | The caller locks; `Copy-QueueProc` does this in Steps 3-5 (writer and integrity responder share the log). |
| `ReadAll` does not say which record is the last one | The integrity responder (Step 5) sends a full packet when the next record arrives and the rest with `isLast = 1` after `ReadAll` returns. |
| After a failed `AppendBatch`, the log must be closed and opened again so the partial record is cut off | Documented in `AppendOnlyLog.h`; the writer handles it in Step 3/4 (no ACK for that batch). |
| The allocation counter is not synchronized | Tests that use it run on one thread. |
| `StringHashMap` is not used by `CopyMaster` yet | Step 2 uses the same fixed registry table as `OriginalMaster` (see `STEP2_B_STATUS.md`). |

## 7. Next Step

Step 2: `CopyMaster` (`PAIR_HELLO` -> `PAIR_HELLO_REPLY`) and a temporary `Copy-QueueProc` that reports its port.
