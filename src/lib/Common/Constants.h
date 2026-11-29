#pragma once

#include <stdint.h>

/** @brief Port on which the original master listens. */
#define ORIGINAL_MASTER_PORT 5000
/** @brief Port on which the copy master listens. */
#define KOPIJA_MASTER_PORT 6000
/** @brief Protocol format version. */
#define PROTOCOL_VERSION 1
/** @brief Maximum size of one protocol frame body, in bytes. */
#define MAX_FRAME_SIZE 1048576
/** @brief Planned sending window size. */
#define SEND_WINDOW_SIZE 64
/** @brief Maximum number of records in one write batch. */
#define WRITE_BATCH_MAX 64
/** @brief Maximum record count in an integrity update packet. */
#define INTEGRITY_PACKET_MAX_RECORDS 500
/** @brief Serialized size of DataBody. */
#define DATA_BODY_SIZE 24
/** @brief Serialized size of AckBody. */
#define ACK_BODY_SIZE 8
/** @brief Serialized size of FrameHeader. */
#define FRAME_HEADER_SIZE 6
/** @brief Maximum length of a queue name including the terminating zero. */
#define QUEUE_NAME_MAX 128
/** @brief Serialized size of QueueNameBody (CONNECT and PAIR_HELLO). */
#define CONNECT_BODY_SIZE QUEUE_NAME_MAX
/** @brief Serialized size of PortBody (CONNECT_REPLY and PAIR_HELLO_REPLY). */
#define CONNECT_REPLY_BODY_SIZE 2
/** @brief Serialized size of ResponseHeader (the DataBody records follow it). */
#define RESPONSE_HEADER_SIZE 3
/** @brief Serialized size of ErrorBody. */
#define ERROR_BODY_SIZE 2
/** @brief How long a master waits for a launched queue process to report its port. */
#define QUEUE_PROC_READY_TIMEOUT_MS 5000
/** @brief Pause before a device repeats CONNECT after receiving BUSY. */
#define BUSY_RETRY_DELAY_MS 200