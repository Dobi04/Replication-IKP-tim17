#pragma once

/**
 * @brief Return true if queueName is a valid queue name: 1..QUEUE_NAME_MAX-1 characters,
 * only ASCII letters, digits, '_' and '-'. NULL is invalid. No memory is allocated.
 * The restricted alphabet keeps names safe on a command line and, later, as file/folder names.
 * @return false for NULL, an empty or too long name, or a name with any other character.
 */
bool IsValidQueueName(const char* queueName);
