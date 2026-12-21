#include "LogIndex.h"
#include "AppendOnlyLog.h"
#include "DataStructures/HashMap.h"

#include <new>

struct LogIndexImpl
{
    HashMap* ids;
    uint64_t maxId;
};

// ReadAll callback for Rebuild: context is the LogIndexImpl being filled.
static bool AddRecord(const DataBody* record, void* context)
{
    LogIndexImpl* state = static_cast<LogIndexImpl*>(context);

    if (!state->ids->Put(record->messageId, nullptr))
        return false;

    if (record->messageId > state->maxId)
        state->maxId = record->messageId;

    return true;
}

LogIndex::LogIndex()
{
    LogIndexImpl* impl = new LogIndexImpl;

    impl->ids = new HashMap;
    impl->maxId = 0;

    implementation = impl;
}

LogIndex::~LogIndex()
{
    LogIndexImpl* impl = static_cast<LogIndexImpl*>(implementation);

    delete impl->ids;
    delete impl;
}

bool LogIndex::Rebuild(const char* logPath)
{
    LogIndexImpl* impl = static_cast<LogIndexImpl*>(implementation);

    // Fill a new map and swap it in only on success, so a failed rebuild keeps the old index.
    LogIndexImpl rebuilt;
    rebuilt.ids = new (std::nothrow) HashMap;
    rebuilt.maxId = 0;

    if (rebuilt.ids == nullptr)
        return false;

    AppendOnlyLog log;
    bool ok = log.Open(logPath) && log.ReadAll(AddRecord, &rebuilt);
    log.Close();

    if (!ok)
    {
        delete rebuilt.ids;
        return false;
    }

    delete impl->ids;
    *impl = rebuilt;

    return true;
}

bool LogIndex::Add(uint64_t messageId)
{
    LogIndexImpl* impl = static_cast<LogIndexImpl*>(implementation);

    if (!impl->ids->Put(messageId, nullptr))
        return false;

    if (messageId > impl->maxId)
        impl->maxId = messageId;

    return true;
}

bool LogIndex::Contains(uint64_t messageId) const
{
    return static_cast<LogIndexImpl*>(implementation)->ids->Contains(messageId);
}

uint64_t LogIndex::GetMaxId() const
{
    return static_cast<LogIndexImpl*>(implementation)->maxId;
}
