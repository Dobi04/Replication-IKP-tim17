# PROTOCOL CONTRACT — Replication IKP Team 17

Status: frozen (2026-12-21, approved by A and B)
Members: A and B
Protocol: version 1

## 1. TCP Frame

Svaki frame ima 6-bajtno zaglavlje i opcionalno telo:

| Field | Size | Encoding |
|---|---:|---|
| Version | 1 B | unsigned |
| Type | 1 B | numeric `MessageType` value |
| Body length | 4 B | big-endian |

The total header size is 6 B. Multi-byte values in the body and header are transmitted in big-endian order. `float32` is transmitted as IEEE 754 bits, without rounding.

The maximum body length is 1 MiB (`1048576` B). A frame whose body length exceeds the maximum is rejected before the body is read. An incomplete header or body terminates reception and is treated as a connection error.

## 2. Message Types

| Type | Numeric value | Direction | When sent |
|---|---:|---|---|
| CONNECT | 1 | Device/ClientLib -> OriginalMaster; ClientLib -> Original-QueueProc (Section 13.5) | Request to connect to a queue name; to the queue process as the first frame of the device connection |
| CONNECT_REPLY | 2 | OriginalMaster -> ClientLib; Original-QueueProc -> ClientLib (Section 13.5) | Master has prepared Original-QueueProc and returns its port; the queue process confirms the handshake |
| BUSY | 3 | Original-QueueProc -> ClientLib (Section 13.5) | The queue is not ready for devices during the integrity update |
| PAIR_HELLO | 4 | Original-QueueProc -> CopyMaster | Pairing the processes for the same queue |
| PAIR_HELLO_REPLY | 5 | CopyMaster -> Original-QueueProc | CopyMaster returns the ready Copy-QueueProc port |
| DEVICE_DATA | 6 | Device/ClientLib -> Original-QueueProc | Measurement before the initial `messageId` assignment |
| DATA | 7 | Original-QueueProc -> Copy-QueueProc | Transfer of a message awaiting acknowledgement to Copy |
| ACK | 8 | Copy-QueueProc -> Original-QueueProc | A durably written message or previously durably written duplicate |
| GET_MESSAGES | 9 | Original-QueueProc -> Copy-QueueProc; ClientLib -> Original-QueueProc (Section 13.5) | Integrity update when Original starts; a device's `GetMessages` |
| RESPONSE | 10 | Copy-QueueProc -> Original-QueueProc; Original-QueueProc -> ClientLib, relayed unchanged (Section 13.5) | One packet of stored messages (Section 7) |
| ERROR_MSG | 11 | Receiver -> sender | On a protocol or operational error |

## 3. Message Bodies

### DATA Body

| Field | Type | Size | Unit |
|---|---|---:|---|
| `messageId` | `uint64` | 8 B | --- |
| `deviceNumber` | `uint32` | 4 B | --- |
| `current` | `float32` | 4 B | A |
| `voltage` | `float32` | 4 B | V |
| `power` | `float32` | 4 B | W |

Total: 24 B.

### Other Messages

| Type | Format in `Protocol.h` | Notes |
|---|---|---|
| ACK | `AckBody`: `messageId uint64` (8 B) | Body and size are defined in `Protocol.h` |
| CONNECT | `QueueNameBody`: exactly 128 B; the queue name is zero-padded and must end with a null byte, so it can be at most 127 bytes long | Body is defined in `Protocol.h`; allowed names and error replies are in Section 13 |
| CONNECT_REPLY | `PortBody`: `port uint16` big-endian (2 B); no status field | Body is defined in `Protocol.h`; errors are reported with `ERROR_MSG` (Section 13.2) |
| BUSY | Empty body, length 0 | Type is defined in `Protocol.h`; sent only by `Original-QueueProc` (Section 13.5) |
| PAIR_HELLO | `QueueNameBody`: exactly 128 B; the queue name is zero-padded and must end with a null byte, so it can be at most 127 bytes long | Body is defined in `Protocol.h`; allowed names and error replies are in Section 13 |
| PAIR_HELLO_REPLY | `PortBody`: `port uint16` big-endian (2 B); no status field | Body is defined in `Protocol.h`; errors are reported with `ERROR_MSG` (Section 13.2) |
| DEVICE_DATA | `DataBody`, 24 B; `messageId` is ignored on receipt and Original assigns a new ID | Body is defined in `Protocol.h` |
| GET_MESSAGES | Empty body, length 0 | Type is defined in `Protocol.h` |
| RESPONSE | `ResponseHeader`: `count uint16` big-endian + `isLast uint8` (0 or 1), followed by exactly `count` `DataBody` records (24 B each); at most 12003 B total for 500 records | Structure and field order are defined in `Protocol.h`; packet rules are in Section 7 |
| ERROR_MSG | `ErrorBody`: `errorCode uint16` big-endian (2 B) | Body is defined in `Protocol.h` |

`PROPOSAL — AWAITING APPROVAL` is not considered a frozen format until accepted by A and B.

## 4. Handshake and Message Flow

1. `ClientLib.Connect(queueName)` calls `OriginalMaster` on port 5000.
2. `OriginalMaster` finds or starts `Original-QueueProc`.
3. Once the process is ready and its port is available, `OriginalMaster` sends `CONNECT_REPLY` with the `Original-QueueProc` port.
4. The client opens a direct TCP connection to `Original-QueueProc`.
5. `Original-QueueProc` sends `PAIR_HELLO` to its peer through `CopyMaster` on port 6000.
6. `CopyMaster` finds or starts `Copy-QueueProc`, waits for readiness, and sends `PAIR_HELLO_REPLY` with the process port.
7. A direct TCP connection is established between `Original-QueueProc` and `Copy-QueueProc`.
8. Master processes do not route `DATA`, `ACK`, `GET_MESSAGES`, or `RESPONSE`.

One message flows as follows:

`DEVICE_DATA` -> dodela `messageId` -> `DATA` -> trajni upis -> flush -> `ACK` -> uklanjanje iz Original pending reda.

## 5. QueueProc Ports

The `QueueProc` process listens on port `0`, so the operating system assigns an available port. `Master` starts the process and passes it the anonymous-pipe handle through the command line. When the listener is ready, `QueueProc` writes the assigned port to the pipe as 2 bytes, big-endian. The port is not passed as a command-line argument.

`Master` waits at most `QUEUE_PROC_READY_TIMEOUT_MS` (currently 5000 ms) for the readiness notification. It may return the port to a client or peer process only after receiving it. If the notification does not arrive before the timeout, process startup has failed.

### 5.1 Command Line and Stop Signals (Step 6)

`<QueueProc.exe> --queue <name> --ready-pipe <handle> [--stop-event <handle>] [--parent-process <handle>]`

| Option | Required | Value |
|---|---|---|
| `--queue` | yes | Queue name (Section 13.1) |
| `--ready-pipe` | yes | Write end of the anonymous pipe for the port |
| `--stop-event` | no | Manual-reset event with `SYNCHRONIZE` access. Set = shut down gracefully |
| `--parent-process` | no | Handle to the master process with `SYNCHRONIZE` access. Signaled = the master has exited, for any reason |

- Handles are plain decimal numbers. The options may come in any order, each at most once.
- The child inherits only the handles named on the command line (`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`), so no socket or other handle of the master leaks into it. The child owns its copies and closes them.
- Both new options are optional. `CopyMaster` and `Copy-QueueProc` can keep the old form and the old call `ParseQueueProcArgs(argc, argv, name, size, &pipe)`; that call refuses the new options as unknown, because it has no place to return the handles.
- `Original-QueueProc` stops gracefully when the stop event is set, when the master process exits, or on Ctrl+C, Ctrl+Break or closing the console. The processes share one console, so several of these signals can arrive together; only the first one has an effect.
- Order in `Original-QueueProc`: stop accepting devices, end the device connections, send the pending messages for at most 2 s while the Copy connection is up, then close the Copy connection. `Copy-QueueProc` sees a closed connection, at any point and also in the middle of a `RESPONSE` transfer, and must be ready for the next one. Messages without an `ACK` are sent again after the next start (Section 13.4).
- `OriginalMaster` sets the stop events of all its queue processes and waits for them together, at most 4 s after its own stop signal. It terminates only a process that has not exited by then. Exit code 0 means a graceful stop.
- A new queue process may be started while an earlier one of the same queue is still shutting down (its master was killed). `Original-QueueProc` then waits up to 3.5 s for the log file before it reports its port.

## 6. Constants

| Constant | Value |
|---|---:|
| `ORIGINAL_MASTER_PORT` | 5000 |
| `COPY_MASTER_PORT` | 6000 |
| `PROTOCOL_VERSION` | 1 |
| `MAX_FRAME_SIZE` | 1048576 B |
| `SEND_WINDOW_SIZE` | 64 |
| `WRITE_BATCH_MAX` | 64 |
| `INTEGRITY_PACKET_MAX_RECORDS` | 500 |
| `DATA_BODY_SIZE` | 24 B |
| `ACK_BODY_SIZE` | 8 B |
| `FRAME_HEADER_SIZE` | 6 B |
| `QUEUE_NAME_MAX` | 128 B |
| `RESPONSE_HEADER_SIZE` | 3 B |
| `ERROR_BODY_SIZE` | 2 B |

## 7. Integrity Update

`Original-QueueProc` runs the integrity update once per process start, on its first connection to `Copy-QueueProc`.

1. Order at startup: read `LocalLog` -> listen and report the port -> pair with `Copy-QueueProc` -> send `GET_MESSAGES` -> process the `RESPONSE` packets -> set the next `messageId` (Section 9) -> mark the queue synchronized -> only then send `DATA` (recovered pending messages first) and accept devices.
2. Copy returns its stored messages in log order, in `RESPONSE` packets of up to 500 records. Each packet contains `count` and the `isLast` marker.
3. Exactly one packet, the final one, has `isLast = 1`. No `RESPONSE` may follow it until the next `GET_MESSAGES`.
4. An empty Copy responds with one packet containing `count = 0` and `isLast = 1`.
5. Original processes the packets strictly in the order received. A packet is valid if `count` is at most 500, `isLast` is 0 or 1, and the body length is exactly `3 + 24 * count`. During the integrity update a `messageId` of 0 or 2^64 - 1 is also invalid, because no valid next ID would follow. An invalid packet breaks the connection (Section 13.4).
6. Original writes the records, packet by packet, to a staging file `<data folder>/<queue>.integrity` next to its `LocalLog`, so its memory use does not depend on the number of stored messages. The file contains only the 24 B `DataBody` records exactly as received, without a header or CRC, and is overwritten at each start. It is not a source of truth: it is not flushed and is never read back for recovery.
7. Original listens from startup, but until the queue is synchronized it answers every device handshake with `BUSY` (option (a), Section 13.5). The design's "the device port opens only after the update" therefore means that no device is accepted and no measurement is taken before the update has finished.
8. If the connection breaks, an invalid packet arrives, or no packet arrives for `RESPONSE_TIMEOUT_MS` (5000 ms, a local setting of `Original-QueueProc`), the queue stays `BUSY`. Original pairs again every 500 ms and restarts the update from the beginning with a truncated staging file.
9. After the packet with `isLast = 1` Original waits 100 ms before it marks the queue synchronized. If the connection breaks in that time, for example because of a second final packet, the update is restarted.
10. A later reconnect does not repeat the update; unacknowledged messages are resent as described in Section 13.4.

## 8. Log Record Format

Shared format for Original `LocalLog` and Copy `AppendOnlyLog`:

| Field | Size | Description |
|---|---:|---|
| Type | 1 B | `LOG_RECORD_DATA` or `LOG_RECORD_ACKED` |
| Payload | N B | Serialized body determined by the record type |
| CRC32 | 4 B | CRC-32 (IEEE 802.3), big-endian, over the type byte and entire payload |

`LOG_RECORD_DATA` has a 24 B `DataBody` payload, so the complete record is 29 B. Original and Copy write this record type. `LOG_RECORD_ACKED` has an 8 B `AckBody` payload, so the complete record is 13 B; only Original writes it, after receiving an ACK for the message. The CRC does not include its own 4 bytes.

After restart:

- the log is read sequentially from the beginning;
- the index is rebuilt exclusively from records in the log;
- at the first incomplete record or record with an invalid CRC, that record and all following content are treated as an invalid tail and discarded (the log is truncated at the start of that record);
- a message is pending if its `DATA` record exists and its corresponding `ACKED` record does not;
- the log is the source of truth; the index is derived from it.


## 9. `messageId` Assignment

`messageId` is a 64-bit increasing number for each queue.

At startup, Original calculates:

`nextId = max(maxIdCopy, maxIdLocalLog) + 1`

If neither source has records, the first `messageId` is 1. The starting number never decreases, including after a restart. Local pending (unacknowledged) records must be included when calculating the local maximum.

## 10. Meaning of ACK

`ACK` is sent only after:

- a successful durable write of the message to the log;
- a call to `FlushFileBuffers`;
- the flush operation returns successfully.

A duplicate is not written again. If the earlier record is known to have been durably written and remains intact, the duplicate receives an ACK. If the earlier record is not known to have been durably written, no ACK is sent.

Design v3 states more briefly in one place that "a duplicate also receives an ACK." This contract adopts the more precise wording from the plan: a duplicate may be acknowledged only if the earlier record has already been durably written.

## 11. Memory Ownership and Data Transfer

`ClientLib.GetMessages`:

- `outMessages` and `outCount` must be valid output pointers;
- a successful call allocates `outMessages` using a `malloc`-style allocation;
- an empty result returns `outMessages = NULL` and `outCount = 0`;
- an error returns the same empty output;
- the caller must release `outMessages` by calling `FreeMessages(outMessages)`.

`void*` in the Queue and HashMap structures is only a generic pointer to a value. Ownership must be explicitly defined at the API boundary; components must not implicitly transfer memory without a documented realloc/free protocol.

Transferring `queueName` between components must copy the name into the receiving component's own buffer. `QueueNameBody` and the proposed wire format do not replace the ownership contract between components.

## 12. Open Questions

All questions are resolved (2026-12-22, A and B).

1. **Resolved:** the formats of `CONNECT`, `PAIR_HELLO`, `CONNECT_REPLY` and `PAIR_HELLO_REPLY` in Section 3 are accepted.
2. **Resolved:** `RESPONSE` is `count uint16` followed by `isLast uint8`, as in `Protocol.h`.
3. **Resolved:** the port mechanism uses an anonymous pipe: the handle is passed to the process on the command line, and `QueueProc` writes the actual port as 2 bytes, big-endian. `Master` waits up to `QUEUE_PROC_READY_TIMEOUT_MS` (Section 5).
4. **Resolved:** the log format in Section 8 matches `LogFormat.h`; approved by A and B on 2026-12-19.
5. **Resolved with option (a):** `Original-QueueProc` listens from startup and answers every device handshake with `BUSY` until the integrity update has finished. `OriginalMaster` does not track synchronization and never sends `BUSY`. See Section 13.5 (handshake) and Section 7.
6. **Resolved:** CRC-32 (IEEE 802.3) is implemented in `Common` (`Crc32`, Step 1) and used by both logs.
7. **Resolved:** `PortBody` for `CONNECT_REPLY` and `PAIR_HELLO_REPLY` contains only the port and has no status field; errors are reported with `ERROR_MSG`. The error codes are in Section 13.2.

## 13. Queue Names, CONNECT Errors and Host Selection

These rules were introduced with the Step 2 `OriginalMaster` work (PR #4) and apply to both sides: `CopyMaster` and `Copy-QueueProc` use the same rules and can reuse `Common/QueueName`.

### 13.1 Queue Names

The queue name is used on the queue process command line and as a file/folder name for the queue logs, so it is stricter than `QueueNameBody` alone:

- length 1..127 bytes (the 128-byte `QueueNameBody` must still end with a null byte);
- only lowercase ASCII letters `a-z`, digits `0-9`, `_` and `-`;
- not a reserved Windows device name: `con`, `prn`, `aux`, `nul`, `com0`..`com9`, `lpt0`..`lpt9` (exact match only; for example `console` and `com10` are allowed).

Uppercase letters are rejected instead of being compared case-insensitively. Windows file names are case-insensitive, so `Orders` and `orders` would be two queues with two processes but one log file. With lowercase only, every component compares names with plain `strcmp`, and the name can be used as a file/folder name without conversion. `IsValidQueueName` in `Common/QueueName.h` implements this rule.

### 13.2 Error Replies to CONNECT and PAIR_HELLO

A master answers every request it can read with exactly one frame and then closes the connection:

| Request | Reply |
|---|---|
| Valid request | `CONNECT_REPLY` / `PAIR_HELLO_REPLY` with the queue process port |
| Wrong message type, body shorter than 128 B, or a name that breaks Section 13.1 | `ERROR_MSG(ERR_BAD_FRAME)` |
| Queue process cannot be started or does not report its port in time | `ERROR_MSG(ERR_QUEUE_LAUNCH_FAILED)` |
| Frame that cannot be read (bad header, body larger than the expected 128 B, closed connection) | No reply; the connection is closed |
| No complete request in time (Section 13.6), or the master is shutting down | No reply; the connection is closed |

The master checks the name itself; it does not rely on the client having checked it.

### 13.3 Host Selection

Ports are fixed (Section 6); hosts come from environment variables, so the same build runs on one or two machines:

| Variable | Read by | Meaning | Default |
|---|---|---|---|
| `REPLICATION_ORIGINAL_HOST` | `ClientLib` | Host name or IPv4 address of `OriginalMaster` | `127.0.0.1` |
| `REPLICATION_COPY_HOST` | `Original-QueueProc` | Host name or IPv4 address of `CopyMaster`, used for `PAIR_HELLO` | `127.0.0.1` |

A queue process always runs on the same machine as the master that started it, so `ClientLib` connects to the queue process on the same host as `OriginalMaster`, and `Original-QueueProc` connects to `Copy-QueueProc` on the same host as `CopyMaster` (the port comes from `PAIR_HELLO_REPLY`).

### 13.4 Direct Connection Original-QueueProc -> Copy-QueueProc (Steps 3 to 5)

- `Original-QueueProc` sends `PAIR_HELLO` at startup. While `CopyMaster` or `Copy-QueueProc` cannot be reached, or `CopyMaster` answers `ERROR_MSG`, it repeats `PAIR_HELLO` every 500 ms until pairing succeeds. Until the queue has been synchronized once, devices get `BUSY` meanwhile (Section 13.5). After that, devices are also accepted while the connection is down, and their messages wait in the pending queue.
- `Original-QueueProc` opens the connection right after `PAIR_HELLO_REPLY`; the connection belongs to the queue named in `PAIR_HELLO`. On the first connection after a process start, the first frame is `GET_MESSAGES` (integrity update, Section 7) and `DATA` follows only after the final `RESPONSE`. On a later connection `DATA` may come first.
- **`GET_MESSAGES` (Step 5):** it can arrive at any time, at startup and later when a device calls `GetMessages` (Section 13.5). `Copy-QueueProc` answers each one with all messages stored when it handles the request (written and flushed with `FlushFileBuffers`, the same records that may get an `ACK`, Section 10), in log order, in `RESPONSE` packets of at most 500 records, with `isLast = 1` in exactly one packet, the final one; an empty log gives one packet with `count = 0` and `isLast = 1`. It should read and send packet by packet, without collecting all messages in memory. If it cannot read its log while answering, it sends `ERROR_MSG(ERR_UNKNOWN)` and closes the connection, as after a failed write; `Original-QueueProc` treats this as a broken connection. `Original-QueueProc` has at most one `GET_MESSAGES` without a final `RESPONSE` on the connection.
- **Mixing frames (Step 5):** `ACK` frames may be sent between `RESPONSE` frames, but each frame must be written as a whole, so writes on the connection need a lock if two threads send. `DATA` may arrive while the answer is being sent. During a transfer `Original-QueueProc` does not check `ACK_TIMEOUT_MS`; instead, the next `RESPONSE` must arrive within `RESPONSE_TIMEOUT_MS` (5000 ms). The ACK timeout counts again from the end of the transfer.
- If a device reads slowly, `Original-QueueProc` may stop reading this connection for up to 2 s per packet, so a send in `Copy-QueueProc` can block that long.
- `Original-QueueProc` sends `DATA` (24 B `DataBody`) and reads `ACK` (8 B `AckBody`) on the same connection. **Send window (Step 4):** it keeps up to `SEND_WINDOW_SIZE` (64) `DATA` frames sent without an `ACK`, sent in increasing `messageId` order. `ACK`s may arrive in any order (for example after a batch flush); each `ACK` removes only the message with its `messageId` and frees one window slot.
- `Copy-QueueProc` answers each `DATA` with `ACK` carrying the same `messageId`, only after the durable write and `FlushFileBuffers` (Section 10).
- If `Copy-QueueProc` cannot store a message (the append or `FlushFileBuffers` fails), it does not send `ACK` for it (Section 10). It sends `ERROR_MSG(ERR_UNKNOWN)` and closes the connection. A dedicated error code can be added later by agreement.
- **Broken connection (Step 4):** `Original-QueueProc` treats the connection as broken when it is closed, a frame is invalid, a `RESPONSE` is invalid or was not requested, no `RESPONSE` arrives in time, `Copy-QueueProc` sends any `ERROR_MSG`, a send fails, or the oldest unacknowledged `DATA` gets no `ACK` within `ACK_TIMEOUT_MS` (5000 ms, a local setting of `Original-QueueProc`, not a protocol constant). It then closes the connection, waits 500 ms and pairs again with `PAIR_HELLO` (repeated every 500 ms, as at startup). It logs this once per broken connection, not per attempt.
- **Resend (Step 4):** on the new connection `Original-QueueProc` first sends every unacknowledged message again, with its original `messageId` and in `messageId` order, then continues with newer messages within the window. After a restart of `Original-QueueProc`, the messages that its local log (Section 8) still shows as pending are sent the same way on the first connection, after the integrity update.
- `Copy-QueueProc` must therefore expect duplicates: a resent `messageId` that is already stored is not written again and is answered with `ACK` if the earlier record is durable (Section 10). `ACK_TIMEOUT_MS` must stay well above the time `Copy-QueueProc` needs to write and flush a batch.
- An `ACK` for an unknown or already acknowledged `messageId` (for example a late `ACK` for a message that was already resent and acknowledged) is ignored by `Original-QueueProc`; a message is removed only once.

### 13.5 Device Connection ClientLib -> Original-QueueProc (Step 5)

This section adds three uses, also listed in the tables in Sections 2 and 3: `CONNECT` / `CONNECT_REPLY` between `ClientLib` and `Original-QueueProc`, `BUSY` sent by `Original-QueueProc`, and `GET_MESSAGES` / `RESPONSE` between `ClientLib` and `Original-QueueProc`.

Handshake. After `OriginalMaster` has returned the port, the device opens a TCP connection to `Original-QueueProc` and sends `CONNECT` (`QueueNameBody`) on it as the first frame:

| Situation | Reply | Connection |
|---|---|---|
| Right queue name, queue synchronized | `CONNECT_REPLY` with the process's own port, as a confirmation | Stays open |
| Right queue name, integrity update not finished (also while the Copy cannot be reached) | `BUSY` (empty body) | Closed |
| Wrong queue name, wrong body, or a first frame other than `CONNECT` | `ERROR_MSG(ERR_BAD_FRAME)` | Closed |

- After `BUSY`, `ClientLib.Connect` waits `BUSY_RETRY_DELAY_MS` and repeats everything, starting with `OriginalMaster`. It gives up and returns `false` after `CONNECT_BUSY_TIMEOUT_MS` (10000 ms, a setting of `ClientLib`).
- Once the queue is synchronized it stays so until the process ends: a broken connection to the Copy does not bring `BUSY` back.

After the handshake the device may send two kinds of frames; any other frame gets `ERROR_MSG(ERR_BAD_FRAME)` and the connection is closed. A frame that cannot be read (for example a body larger than 128 B) closes the connection without a reply.

**`DEVICE_DATA`.** `ClientLib.SendMessage(message, messageSize)` sends one `DEVICE_DATA` frame; `message` points to a `DataBody`, `messageSize` must be 24, and the device's `messageId` is ignored. There is no reply to the device. If `Original-QueueProc` cannot write the message durably to its local log (Step 4), the message is not accepted: the device gets `ERROR_MSG(ERR_UNKNOWN)` and the connection is closed.

**`GET_MESSAGES`** (empty body, `ClientLib.GetMessages`). Master processes do not take part.

- `Original-QueueProc` sends one `GET_MESSAGES` to `Copy-QueueProc` on the direct connection and relays each `RESPONSE` to the device as soon as it arrives, unchanged, up to the packet with `isLast = 1`. It does not collect packets.
- Only one such transfer runs at a time; requests from other devices wait for their turn.
- If `Copy-QueueProc` is not connected, or the connection breaks during the transfer, the device gets `ERROR_MSG(ERR_PEER_UNAVAILABLE)`, possibly after some `RESPONSE` packets. The device connection stays open and can be used again.
- If the device does not take a packet within 2 s, it is dropped from the transfer and the remaining packets are discarded, so it cannot stop replication. If it reads on later, it gets `ERROR_MSG(ERR_UNKNOWN)` and the connection is closed.
- `ClientLib.GetMessages` validates each packet (Section 7) and returns either all messages or `false` with the empty output (Section 11), never a part of them.

### 13.6 Time Limits (Step 6)

Connecting and the short request/reply exchanges have a time limit. These are local settings of the programs, not protocol constants:

| Who | Step | Limit |
|---|---|---:|
| `OriginalMaster` | Receiving the complete request of a client; sending the reply | 5000 ms each |
| `ClientLib` | One TCP connect (to the master, to the queue process) | 5000 ms |
| `ClientLib` | `CONNECT_REPLY` or `ERROR_MSG` from the master | 12000 ms |
| `ClientLib` | Reply of the queue process to `CONNECT` | 5000 ms |
| `Original-QueueProc` | One TCP connect (to `CopyMaster`, to `Copy-QueueProc`) | 5000 ms |
| `Original-QueueProc` | `PAIR_HELLO_REPLY` or `ERROR_MSG` from `CopyMaster`, then it pairs again | 8000 ms |

- A master may need up to `QUEUE_PROC_READY_TIMEOUT_MS` (5000 ms) to start a queue process, so the limits for its reply are longer than that. `CopyMaster` must therefore answer `PAIR_HELLO` within 8 s.
- An established connection that is idle has **no** limit: a device may be silent for a long time, and so may the connection between the queue processes. Only the waits for `ACK` and `RESPONSE` are limited (Section 13.4).

## Approvals

| Decision | A | B | Date |
|---|---|---|---|
| Frame and message-type contract | [x] | [x] | A: 2026-12-12, B: 2026-12-19 |
| Control-message body format | [x] | [x] | A: 2026-12-12, B: 2026-12-19 |
| Integrity-batch marker and ordering | [x] | [x] | A: 2026-12-12, B: 2026-12-19 |
| Log format and tail-truncation rule | [x] | [x] | A: 2026-12-12, B: 2026-12-19 |
| Queue names, CONNECT errors, host selection, direct connection (Section 13) | [x] | [x] | A: 2026-12-12, B: 2026-12-19 |
| Stop signals, shutdown and time limits (Sections 5.1 and 13.6) | [x] | [x] | A: 2026-12-21, B: 2026-12-21 |
| Freeze date | [x] | [x] | A: 2026-12-21, B: 2026-12-21 |
