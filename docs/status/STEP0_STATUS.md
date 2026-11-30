# Step 0 - Repository Status

Analysis date: 2026-11-29

## 1. Repository Structure

The `Replication.sln` solution contains 14 projects:

| Group | Projects |
|---|---|
| Libraries (A) | `Common`, `Net`, `ClientLib` |
| Libraries (B) | `DataStructures`, `Storage` |
| Applications (A) | `OriginalMaster`, `OriginalQueueProc`, `StressTests` |
| Applications (B) | `CopyMaster`, `CopyQueueProc` |
| Tests (A) | `Protocol.Tests` |
| Tests (B) | `DataStructures.Tests`, `Storage.Tests` |
| Simulator (B) | `DeviceSimulator` |

`DeviceSimulator` is assigned to B in the ownership table. It is also classified under B in the solution for clarity.

### ProjectReference Dependencies

| Project | Dependencies |
|---|---|
| `Net` | `Common` |
| `Storage` | `Common`, `DataStructures` |
| `ClientLib` | `Common`, `Net` |
| `OriginalMaster` | `Common`, `DataStructures`, `Net` |
| `CopyMaster` | `Common`, `DataStructures`, `Net` |
| `OriginalQueueProc` | `Common`, `DataStructures`, `Net`, `Storage` |
| `CopyQueueProc` | `Common`, `DataStructures`, `Net`, `Storage` |
| `DeviceSimulator` | `Common`, `ClientLib` |
| `Protocol.Tests` | `Common` |
| `DataStructures.Tests` | `DataStructures` |
| `Storage.Tests` | `Storage`, `DataStructures`, `Common` |
| `StressTests` | `ClientLib`, `Common`, `Net` |
| `Common` and `DataStructures` | no `ProjectReference` dependencies |

## 2. x64 Debug Build

Command run:

```powershell
& "C:\Program Files\Microsoft Visual Studio\18\MSBuild\Current\Bin\MSBuild.exe" Replication.sln /m /t:Build /p:Configuration=Debug /p:Platform=x64
```

Result: **Build succeeded**, 0 errors, 26 warnings.

## 3. Errors and Warnings

| Project | File | Description | Owner |
|---|---|---|---|
| `Common` | `src\lib\Common\Protocol.cpp` | C4100: 12 unused parameters in stub/prototype functions | A |
| `ClientLib` | linking `Net.lib` and `Common.lib` | LNK4006: ByteOrder and Protocol symbols were previously defined twice; automatic propagation of `Common.lib` through `Net` is now disabled, so LNK4006 no longer occurs | A |

Final result: `Build succeeded`, 0 errors, 12 C4100 warnings. Twelve stub function parameters remain in `Protocol.cpp`; C4100 will be resolved in Step 1 when Protocol is implemented.

## 4. Confirmed Known Issues

### 4.1 `ClientLib` Signatures

**Confirmed.**

`ClientLib.h` declares `Connect(const char*)`, `SendMessage(const void*, int)`, and `GetMessages(void**, int*)`, while `ClientLib.cpp` has:

- `Connect(char*)` instead of `Connect(const char*)`;
- `SendMessage(void*, int)` instead of `SendMessage(const void*, int)`;
- `GetMessages(/* TODO */)` with no implementation and incorrect output parameters.

The final public return type remains `bool` for `Connect`, `SendMessage`, and `GetMessages`. `GetMessages` allocates an array and returns it through `void** outMessages`, and returns the item count through `int* outCount`. The caller releases the result by calling `FreeMessages(void* messages)`. The `bool` return type is final for Step 0 and Phase 3; switching to more detailed error codes is outside this phase and does not change the signature without a public decision.

### 4.2 `PendingQueue`

**Confirmed.**

`PendingQueue.h` stores only `uint64_t messageId` through `Add/Remove`. It has no `DataBody` field and does not store `deviceNumber`, `current`, `voltage`, or `power`. The implementation in `PendingQueue.cpp` is a TODO placeholder.

Known limitations of the temporary implementation: the pending queue is a fixed array of 64 elements, uses linear search, does not guarantee FIFO order for `Get(index)`, and has no locking. This is a temporary implementation for Step 0. In Step 3 it will be replaced by a FIFO queue and a map keyed by `messageId`, protected by `Sync.h`. The capacity of 64 must be exceeded in Step 4 to restore pending (unacknowledged) messages from `LocalLog` after a restart.

## 5. TODOs and Placeholder Tests

- Total `.cpp` files in the repository: **49**.
- `.cpp` files containing at least one `TODO`: **49**.
- This is a broad placeholder/skeleton set because every `.cpp` file contains a TODO marker or TODO placeholder comments.
- Tests containing `ASSERT_TRUE(true)`: **11**.

### Placeholder Test Table

| File | Owner | Replaced in step |
|---|---|---|
| `tests/Protocol.Tests/ByteOrderTests.cpp` | A | Korak 1 |
| `tests/Protocol.Tests/FrameTests.cpp` | A | Korak 1 |
| `tests/DataStructures.Tests/RingBufferTests.cpp` | B | Korak 1 |
| `tests/DataStructures.Tests/DynamicArrayTests.cpp` | B | Korak 1 |
| `tests/DataStructures.Tests/QueueTests.cpp` | B | Korak 1 |
| `tests/DataStructures.Tests/LinkedListTests.cpp` | B | Korak 1 |
| `tests/DataStructures.Tests/HashMapTests.cpp` | B | Korak 1 |
| `tests/Storage.Tests/AppendOnlyLogTests.cpp` | B | Korak 1 |
| `tests/Storage.Tests/LogIndexTests.cpp` | B | Korak 1 |
| `tests/StressTests/ThroughputTest.cpp` | A | Korak 7 |
| `tests/StressTests/IntegrityUpdateTest.cpp` | A | Korak 7 |

This list includes all 11 tests with `ASSERT_TRUE(true)`. They are not changed in this phase.

## 6. Open Blockers

| Blocker | Project/file | Owner | Plan |
|---|---|---|---|
| Duplicate `ByteOrder`/`Protocol` symbols during linking | `Common`, `Net`, `ClientLib` | A | Remains a known blocker before the next phase; the latest build has no warnings and the duplicate symbols have not recurred |
| Most implementations are TODO skeletons | Components owned by both members | A and B | Do not fix outside the task scope |

## 7. Phase 3 Results

In Phase 3, fixes were applied only to files owned by Member A:

| Item | Build after change | Test | Commit |
|---|---|---|---|
| `ClientLib` signatures and stub | succeeded, 14 warnings, 0 errors | full solution build | `31078e8 fix(clientlib): align public signatures and add empty stub` |
| `PendingQueue` stores the complete `DataBody` | succeeded, 0 warnings, 0 errors | full solution build | `4927e48 fix(queueproc): store full DataBody in PendingQueue` |
| `Sync.h` and real tests | succeeded, 0 warnings, 0 errors | `Protocol.Tests`: all tests passed | `d700195 feat(common): add Win32 Sync wrappers and tests` |

Real tests run in `Protocol.Tests`:

- `SyncTwoThreadsIncrementCounter`: `PASS` with the exact result `200000`;
- `SyncEventTimeoutAndSignal`: `PASS`;
- `SyncThreadJoinWaitsForCompletion`: `PASS`.

## 8. Final Results

After Phase B, a full-solution `Clean + Rebuild` was run for x64 Debug:

- Result: **Build succeeded**;
- Errors: **0**;
- Warnings: **12**;
- All 12 warnings are C4100 warnings from stub parameters in `src/lib/Common/Protocol.cpp`;
- LNK4006 warnings did not recur after automatic propagation of `Common.lib` through `Net.vcxproj` was disabled.
- C4100 will be resolved in Step 1 together with the Protocol implementation, not in Step 0.

`Protocol.Tests` was run:

- `FrameHeaderSerialization`: PASS;
- `Uint32BigEndian`: PASS;
- `SyncTwoThreadsIncrementCounter`: PASS;
- `SyncEventTimeoutAndSignal`: PASS;
- `SyncThreadJoinWaitsForCompletion`: PASS.

The x64 Debug `Rebuild` result:

- Result: **Build succeeded**;
- Errors: **0**;
- Warnings: **12 C4100**;
- LNK4006 warnings: **did not recur**;
- `Protocol.Tests`: the final executable produced 5 `PASS` results.
