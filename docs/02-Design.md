# PROJECT 17 · DOCUMENTATION

# System Design

*Component diagram and communication between the Original and Copy (called "Kopija" in the Serbian assignment) computers*

## Component and Communication Diagram

``` mermaid
flowchart LR
    subgraph O["COMPUTER 1 — ORIGINAL"]
        C["Device / client + ClientLib<br/>Public interface: Connect(), SendMessage(), and GetMessages()."]
        OM["OriginalMaster · TCP :5000<br/>Manages queue processes; finds an existing process or starts a new one."]
        OQ["Original-QueueProc A<br/>Receives measurements, assigns messageId, and stores pending (unacknowledged) messages in a local queue."]
        C -->|"1. CONNECT / request for a port"| OM
        OM -->|"2. connection to the queue process"| OQ
        C -->|"DEVICE_DATA"| OQ
    end

    subgraph K["COMPUTER 2 — COPY"]
        KM["CopyMaster · TCP :6000<br/>Finds or starts the paired process for the requested queue."]
        KQ["Copy-QueueProc A<br/>Detects duplicates, durably writes messages, and sends ACK."]
        KM -->|"start process / process port"| KQ
    end

    OQ <-->|"4. direct TCP connection<br/>DATA -> Copy<br/>ACK -> Original<br/>GET_MESSAGES / RESPONSE"| KQ
    OQ -->|"3. PAIR_HELLO"| KM
```

**Key rule:** Original removes a message from the queue only after an ACK
confirms that Copy has durably written the message.

------------------------------------------------------------------------

# Components and Rationale

*Component roles, initial synchronization, and connection recovery*

  -----------------------------------------------------------------------
  Component                           Description
  ----------------------------------- -----------------------------------
  **Device / client and ClientLib**   The client uses ClientLib to
                                      communicate with the system. The
                                      library provides `Connect`,
                                      `SendMessage`, and `GetMessages`.
                                      When connecting, it contacts
                                      OriginalMaster, receives the queue
                                      process port, and opens a TCP
                                      connection to that process.

  **OriginalMaster**                  The control process on the Original
                                      computer listens on port 5000 and
                                      maintains a registry of active
                                      queue processes. For a requested
                                      queue, it returns the port of an
                                      existing process or starts a new
                                      Original-QueueProc.

  **Original-QueueProc**              Each queue has a separate OS
                                      process. It receives and validates
                                      measurements, assigns messageId,
                                      and adds messages to a local
                                      pending queue. It sends messages
                                      to its paired process on Copy, but
                                      does not remove them until an ACK
                                      is received.

  **CopyMaster**                      The control process on the Copy
                                      computer listens on port 6000.
                                      When it receives PAIR_HELLO, it
                                      finds or starts the corresponding
                                      queue process and returns its port.

  **Copy-QueueProc**                  Each queue has a separate process
                                      that receives messages from its
                                      paired process on Original. It
                                      checks messageId, durably writes
                                      new messages, and sends ACK only
                                      after the write. It does not write
                                      a duplicate again, but still sends
                                      an ACK for it.

  **Connection between processes**    Master processes find and start
                                      processes; they do not route
                                      measurements. After pairing, a
                                      direct TCP connection is
                                      established between
                                      Original-QueueProc and
                                      Copy-QueueProc. DATA, ACK, and
                                      requests to retrieve messages
                                      travel over this connection.

  **Integrity update at startup**    At startup, Original-QueueProc
                                      calls GetMessages and retrieves
                                      all previously stored messages
                                      from Copy. It opens the device
                                      port only after synchronization
                                      is complete.

  **Connection loss and recovery**   If the TCP connection is lost,
                                      pending (unacknowledged) messages
                                      remain in the queue and are resent
                                      after reconnection. Copy detects
                                      previously received messages by
                                      messageId and does not write
                                      duplicates again.
  -----------------------------------------------------------------------

------------------------------------------------------------------------

# Internal Design and Protocol

*Thread organization, synchronization, recovery, message format, and
testing*

## Original-QueueProc --- Threads and Data Structures

The process uses one accept thread to receive connections, one worker
thread for each connected device, a separate sender thread to send to
Copy, and an ACK thread to receive acknowledgements. Measurements are
stored in the FIFO `pendingQueue`; a map tracks their state and IDs.
Critical sections protect the queue, map, and counter.

With 100 devices connected simultaneously, Original-QueueProc is
expected to use 103 threads: 100 workers and 3 service threads (accept,
sender, and ACK).

## Copy-QueueProc --- Receiving and Batched Writes

The receiver thread receives DATA frames and forwards them to the writer
thread. The writer checks the ID index and groups newly received
messages (up to 64, matching the send window). It writes each batch to
the append-only log and calls `FlushFileBuffers` once for the entire
batch. Only after the flush succeeds does it send an ACK for each
message in the batch.

If the write or flush fails, no ACK is sent. A duplicate is not written
again; an ACK is resent only for a message that was already durably
written. The index is rebuilt from the log at startup.

## Message ID and Recovery After Restart

`messageId` is a 64-bit increasing number for each queue. At startup,
Original loads the greatest ID from both sources:

1. Messages retrieved from Copy during the integrity update.
2. Its own local log, including pending (unacknowledged) messages that
   Copy does not yet have.

The next ID is:

`max(maxID_copy, maxID_local) + 1`

If neither source has messages, numbering starts at 1. Pending messages
from the local log are returned to the send queue. The device port is
opened only after synchronization and counter recovery are complete.

## Integrity Update in Batches

Copy returns previously stored messages in batches of at most 500
records, with a marker for the final batch. Original places them in a
recovery buffer, or in a staging file if there is not enough memory,
and updates the greatest ID.

Batches are processed in order. New measurements are not accepted until
the final batch has been received and processed. Devices that connect
during synchronization receive BUSY and retry CONNECT after a short
delay. The queue port opens only after the update is complete.

## Ports and TCP Message Format

OriginalMaster listens on TCP port 5000, and CopyMaster listens on TCP
port 6000.

The TCP frame header is:

  Field           Size
  ------------- ----------
  Version              1 B
  Type                 1 B
  Body length          4 B

Multi-byte values are big-endian.

**The DATA body contains:**

  Field          Type        Size     Unit
  -------------- --------- ---------- ----------
  messageId      uint64           8 B ---
  deviceNumber   uint32           4 B ---
  current        float32          4 B A
  voltage        float32          4 B V
  power          float32          4 B W

Total DATA body size: **24 B**.

The **ACK body** contains `messageId` (`uint64`, 8 B).

The maximum frame size is 1 MiB; the receiver reads all frame bytes.

## Send Window, Shutdown, and Tests

Original sends up to 64 messages simultaneously without an ACK. Each
ACK acknowledges one `messageId`; only the corresponding entry is
removed from `pendingQueue`.

Graceful shutdown stops accepting new clients, joins the threads, and
closes sockets and handles.

Test:

-   1, 10, and 100 devices and 10,000 messages;
-   integrity update;
-   restart;
-   connection loss;
-   duplicates and retransmission.

Measure throughput, ACK latency, CPU, RAM, network usage, thread count,
and context switches. Compare batched write/flush with a write and
flush per message; record the batch size and achieved throughput.
Check for memory and handle leaks using UMDH and performance counters.

------------------------------------------------------------------------

**Note:** Batch size, send window, and maximum TCP frame size are initial
design values and must be validated by stress tests. A batched flush
acknowledges messages only after the durable write succeeds.

**Implementation:** C/C++ on Windows, Visual Studio, and WinSock2. Data
structures are implemented from scratch, without the STL.
