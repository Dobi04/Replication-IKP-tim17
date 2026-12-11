#pragma once

/**
 * @brief Return true if queueName is a valid queue name: 1..QUEUE_NAME_MAX-1 characters,
 * only lowercase ASCII letters, digits, '_' and '-', and not a reserved Windows device name
 * (con, prn, aux, nul, com0..com9, lpt0..lpt9). NULL is invalid. No memory is allocated.
 *
 * The name is used on a command line and as a file/folder name for the queue logs. Windows file
 * names are case-insensitive, so only lowercase is allowed: "Orders" and "orders" can never become
 * two queues that share one log file, and plain strcmp stays a correct comparison everywhere.
 * Device names are rejected because Windows maps "con", "nul", ... to devices, not to files.
 * @return false for NULL, an empty or too long name, a name with any other character
 *         (uppercase included), or a reserved device name.
 */
bool IsValidQueueName(const char* queueName);
