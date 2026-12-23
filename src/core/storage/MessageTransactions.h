#pragma once

#include <atomic>
#include "FlashStore.h"
#include "SDStore.h"
#include "WriteQueue.h"
#include "MessageRecord.h"
#include "StorageLease.h"
#include "ConversationView.h"
#include <cerrno>
#include <vector>
#include <string>
#include <utility>

namespace handheld::storage {

// Storage-only semantic executor. All record reads, revisions, counters and
// medium selection happen under one filesystem lease on the executor task.
class MessageTransactions final : public WriteQueue::Executor {
public:
    bool begin(FlashStore* flash, SDStore* sd, bool external, bool deferred);
    bool expireTemporaryMemos(); // boot owner, before queue admission; never message records
    void execute(const Request&, uint8_t*, size_t length, size_t capacity, Result&) override;
    void setExternal(bool enabled) { _external = enabled; clearSummaries(); } // owner, quiescent only
    bool external() const { return _external; }
    // BOTHY (D45): what AppendLog runs, on the worker, under its lease. Takes the SPI bus itself, briefly.
    static void setLogWriter(void (*writer)()) { _logWriter.store(writer, std::memory_order_release); }

    struct Cursor {
        File directory;
        uint8_t peer[16] = {};
        uint32_t cutoff = 0;
        uint8_t medium = 0;
        bool opened = false, includeDeleted = false, audioOnly = false, flashOnly = false;
        Error error = Error::None;
        // BOTHY: in read-only operations the flash directory is listed once (FlashStore::listNames) instead of
        // opening every entry with openNextFile (a stat and an fopen each, ~60 ms per entry on LittleFS).
        std::vector<char> listing; size_t listingAt = 0; bool listed = false, listingRefused = false;
    };
    // Caller holds an explicit filesystem lease.
    void beginRecords(Cursor&, const uint8_t peer[16], MessageDocument* scratch = nullptr);
    bool nextRecord(Cursor&, RecordKey&);
    bool nextPeer(Cursor&, char peerHex[33]); // unordered unique peers, one pass per root
    bool nextPeer(const char* afterHex, char peerHex[33], Error&);
    Error load(const RecordKey&, MessageDocument&, StoredRecordHeader&, uint8_t* selectedMedium = nullptr);
    uint32_t deletedThrough(const uint8_t peer[16]);
    uint32_t nextCounter() const { return _nextCounter; }
    uint64_t mutationEpoch() const { return _mutationEpoch; } // caller holds lease
    using RecentIds = std::vector<std::pair<uint32_t, std::string>>;
    // Shared aggregate semantics. Optional bounded startup hints
    // run on the boot owner only; ordinary queries pass no heap-owning outputs.
    Error summarize(const uint8_t peer[16], ConversationView&, ConversationSelector&,
        RecentIds* recent = nullptr, size_t recentCapacity = 0, uint32_t* latestRevision = nullptr);

private:
    struct Summary {
        ConversationView row;
        uint32_t counter = 0, revision = 0, used = 0;
        bool incoming = false;
    };
    static_assert(sizeof(Summary) == Budget::ConversationSummaryBytes, "Review summary retention budget");
    static constexpr size_t SummaryCapacity = Budget::conversationSummaryCapacity(WriteQueue::CompactProfile);
    void clearSummaries();
    void invalidateSummary(const uint8_t peer[16]);
    Summary* findSummary(const uint8_t peer[16]);
    void rememberSummary(const ConversationView&, const ConversationSelector&, uint32_t revision);
    void checkSummaryMedia();
    // BOTHY (2026-12-09): the names in one flash directory, valid for one FlashStore::generation(). A lookup on
    // LittleFS costs 15-45 ms and one message load made about ten of them, nearly all for names that do not exist
    // (.deleted markers, tombstones, .bak copies): 260 ms per message, 14 s for the boot scan of 69 records. A name
    // the listing does not hold is answered from here; a name it holds still goes to the filesystem, so a stale
    // "present" cannot hurt, and a stale "absent" cannot happen while the generation stands. Used only inside
    // read-only operations (execute()): a mutation would drop the listing at every step.
    struct NameCache {
        bool valid = false, present = false;
        uint32_t generation = 0;
        char dir[96] = {};
        std::vector<char> names;
        int lookup(FlashStore& flash, const char* path);  // 1 listed, 0 certainly absent, -1 unknown
    };
    // BOTHY (2026-12-10): the last small file read from flash, valid for one FlashStore::generation(). The RRC
    // walks ask for a file's size and then for its record: one read serves both (RrcTransactions.inc).
    struct SmallFile {
        bool valid = false;
        uint32_t generation = 0;
        int state = 0;
        size_t length = 0;
        char path[200] = {};
        uint8_t bytes[512] = {};
    };
    struct Medium {
        FlashStore* flash = nullptr;
        SDStore* sd = nullptr;
        NameCache* names = nullptr;
        bool isReady() const { return flash ? flash->isReady() : sd && sd->isReady(); }
        bool exists(const char* path) {
            if (flash && names && names->lookup(*flash, path) == 0) return false;
            return flash ? flash->exists(path) : sd && sd->exists(path);
        }
        bool remove(const char* path) { return flash ? flash->remove(path) : sd && sd->remove(path); }
        bool rename(const char* from, const char* to) { return flash ? flash->rename(from, to) : sd && sd->rename(from, to); }
        bool ensureDir(const char* path) { return flash ? flash->ensureDir(path) : sd && sd->ensureDir(path); }
        File open(const char* path, const char* mode = "r") {
            if (flash && names && mode[0] == 'r' && !mode[1] && names->lookup(*flash, path) == 0) { errno = ENOENT; return File(); }
            return flash ? flash->openFile(path, mode) : sd ? sd->openFile(path, mode) : File();
        }
        // Names in a flash directory (FlashStore::listNames): 1 listed, 0 no such directory, -1 unknown.
        int listNames(const char* dir, std::vector<char>& out) { return flash ? flash->listNames(dir, out, NameListingMax) : -1; }
        // A file of at most `capacity` (<= 512) bytes: 1 read, 0 absent, -1 error; length = capacity + 1 if longer.
        // `out` may be null to ask for the length only.
        int readSmall(const char* path, uint8_t* out, size_t capacity, size_t& length);
        Error write(const char* path, const AtomicSource& source) { return flash ? flash->writeAtomic(path, source) : sd ? sd->writeAtomic(path, source) : Error::Unavailable; }
    };
    Medium medium(unsigned index) const {
        return index == 0 ? Medium{_flash, nullptr, _namesEnabled ? &_names : nullptr} : Medium{nullptr, _external ? _sd : nullptr, nullptr};
    }
    // Static: this object lives in MessageStore's fixed inline buffer (static_assert in MessageStoreTransactions.cpp)
    // and there is one flash filesystem. Both are only touched under the storage lease.
public:
    // For read-only passes outside execute() (the boot summary): the caller holds the storage lease.
    struct ReadScope {
        ReadScope() : _previous(_namesEnabled) { _namesEnabled = true; }
        ~ReadScope() { _namesEnabled = _previous; }
        ReadScope(const ReadScope&) = delete;
        ReadScope& operator=(const ReadScope&) = delete;
    private:
        bool _previous;
    };
private:
    static NameCache _names;
    static SmallFile _small;
    static bool _namesEnabled;  // set by execute() for the duration of a read-only operation
    static constexpr size_t NameListingMax = 64 * 1024;
    void path(const RecordKey&, unsigned medium, char output[128], const char* suffix = "") const;
    void directory(const uint8_t peer[16], unsigned medium, char output[96]) const;
    Error openDirectory(unsigned medium, const char* path, bool required, File&);
    static bool filename(const char*, uint32_t&, bool&);
    Error inspect(const RecordKey&, unsigned medium, const char* suffix, MessageDocument&, StoredRecordHeader&,
                  bool* parsed = nullptr);
    Error commit(const RecordKey&, MessageDocument&, bool creating, Result&, const uint8_t* audio = nullptr,
                 uint8_t referenceOnlyMedium = UINT8_MAX, bool requireFlash = false, bool existingOnly = false);
    File openAudio(const RecordKey&, unsigned medium, const StoredRecordHeader&,
                   uint8_t* output = nullptr, size_t offset = 0, size_t length = 0);
    Error ensureAudio(const RecordKey&, unsigned medium, const StoredRecordHeader&, const uint8_t* bytes);
    bool removeAudio(const RecordKey&, unsigned medium);
    void readAudio(const Request&, uint8_t*, size_t, Result&);
    void create(const Request&, uint8_t*, Result&, uint32_t reservedCounter = 0);
    void update(const Request&, Result&);
    void markRead(const Request&, Result&);
    void erase(const Request&, Result&);
    void eraseRecord(const Request&, Result&);
    Error recordDeletion(const RecordKey&, bool&, StoredRecordHeader* = nullptr);
    void read(const Request&, uint8_t*, size_t, Result&);
    void history(const Request&, uint8_t*, size_t, Result&);
    void pending(const Request&, uint8_t*, size_t, Result&);
    void prepared(const Request&, uint8_t*, size_t length, size_t capacity, Result&);
    void purgeJournal(const Request&, uint8_t*, size_t length, size_t capacity, Result&);
    void rrcTransaction(const Request&, uint8_t*, size_t length, size_t capacity, Result&);
    void memoTransaction(const Request&, uint8_t*, size_t length, size_t capacity, Result&);
    bool memoRetains(const RecordKey&, const StoredRecordHeader&, uint32_t revision);
    void conversationPage(const Request&, uint8_t*, size_t, Result&);
    void conversation(const Request&, uint8_t*, size_t, Result&);
    void trim(const Request&, Result&);
    void retainAudio(const Request&, Result&);
    void reclaim(const Request&, Result&);
    bool removable(const RecordKey&, const StoredRecordHeader&, MessageDocument&);
    bool mirrorVerified(const RecordKey&, MessageDocument&, const StoredRecordHeader&, Result&);
    bool evictInternal(const RecordKey&, MessageDocument&, const StoredRecordHeader&, bool cached, Result&);
    bool reserveCounter(uint32_t&);
    bool reserveRrcCounter(uint32_t& counter, uint32_t minimum);
    bool retainedCopy(const RecordKey&, unsigned medium, MessageDocument&);
    bool initializeCounter();
    uint32_t deletedThrough(const uint8_t peer[16], MessageDocument&, uint8_t* markerState = nullptr,
                            Error* markerError = nullptr);
    FlashStore* _flash = nullptr;
    SDStore* _sd = nullptr;
    bool _external = false, _deferred = false;
    inline static std::atomic<void (*)()> _logWriter{nullptr};
    uint8_t _blockedMedia = 0, _preferBackup = 0;
    uint32_t _nextCounter = 1, _reservedThrough = 0;
    uint32_t _rrcNextCounter = 1, _rrcReservedThrough = 0;
    uint64_t _mutationEpoch = 1;
    uint32_t _summaryClock = 0;
    uint8_t _summaryMedia = 0;
    Summary _summaries[SummaryCapacity];
};

} // namespace handheld::storage
