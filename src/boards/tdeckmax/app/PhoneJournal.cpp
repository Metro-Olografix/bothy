#include "app/PhoneJournal.h"
#include "app/PhoneRecordCodec.h"
#include <Arduino.h>
#include <SD.h>
#include <nvs.h>
#include "config/BoardConfig.h"
#include "entropy/Entropy.h"
#include "hal/SharedSPIBus.h"
#include <algorithm>
#include <cstring>

namespace bothy::fw::phonejournal {
namespace {
constexpr size_t kMaxJournal = 128*1024;
constexpr size_t kReadTail = 32*1024;
struct Paths { const char* current; const char* previous; const char* aad; };
constexpr Paths kPaths[] = {
    {SD_PATH_SMS "/in.v1", SD_PATH_SMS "/in.old", "bothy.phone.v1.inbox"},
    {SD_PATH_SMS "/out.v1", SD_PATH_SMS "/out.old", "bothy.phone.v1.outbox"},
    {SD_PATH_SMS "/call.v1", SD_PATH_SMS "/call.old", "bothy.phone.v1.calls"}
};
const Paths& paths(Kind kind) { return kPaths[static_cast<unsigned>(kind)]; }
struct Key {
    uint8_t value[kKey]{};
    ~Key() { wipe(value,sizeof value); }
};
// SharedSPIBus is held by callers, serializing first-use key creation with journal writes.
// Never silently replace a lost key for existing encrypted media.
bool key(Key& key, bool create) {
    nvs_handle_t nvs;
    if (nvs_open("bothy_phone",create ? NVS_READWRITE : NVS_READONLY,&nvs)!=ESP_OK) return false;
    size_t size=sizeof key.value;
    esp_err_t rc=nvs_get_blob(nvs,"journalkey",key.value,&size);
    if (rc==ESP_ERR_NVS_NOT_FOUND && create) {
        bool existing=false;
        for (auto& p:kPaths) existing |= SD.exists(p.current)||SD.exists(p.previous);
        auto* rng=entropy::global();
        if (!existing && rng && rng->fill(key.value,sizeof key.value)==entropy::Entropy::Status::Ok) {
            rc=nvs_set_blob(nvs,"journalkey",key.value,sizeof key.value);
            if (rc==ESP_OK) rc=nvs_commit(nvs);
            size=sizeof key.value;
        }
    }
    nvs_close(nvs);
    return rc==ESP_OK && size==sizeof key.value;
}
template<class Visit>
bool records(const char* path, const Paths& p, const Key& k, size_t maxBytes, Visit visit) {
    if (!SD.exists(path)) return true;
    File f=SD.open(path,FILE_READ);
    if (!f) return false;
    const size_t size=f.size();
    if (size>kMaxJournal) return false; // malformed or externally enlarged file
    if (size>maxBytes) {
        if (!f.seek(size-maxBytes)) return false;
        while (f.available() && f.read()!='\n') {}
    }
    std::string line,plain;
    bool tooLong=false;
    uint8_t buffer[512];
    unsigned blocks=0;
    while (f.available()) {
        const size_t count=f.read(buffer,sizeof buffer);
        if (!count) return false;
        for (size_t i=0;i<count;++i) {
            const char c=char(buffer[i]);
            if (c=='\n') {
                if (!tooLong && open(k.value,p.aad,line,plain)) {
                    JsonDocument doc;
                    const bool valid=!deserializeJson(doc,plain) && doc.is<JsonObject>();
                    wipe(plain);
                    if (valid && !visit(doc)) return true;
                }
                line.clear();
                tooLong=false;
            } else if (!tooLong) {
                if (line.size()>=kMaxLine) { line.clear(); tooLong=true; }
                else line.push_back(c);
            }
        }
        // Keep the modem/idle watchdog schedulable during a bounded scan.
        if (++blocks % 16 == 0) vTaskDelay(1);
    }
    return true;
}
} // namespace

bool append(Kind kind, const JsonDocument& doc, const char* dedup) {
    SharedSPILock lock(pdMS_TO_TICKS(100));
    if (!lock.locked() || SD.cardType()==CARD_NONE) return false;
    if (!SD.exists(SD_PATH_SMS) && !SD.mkdir(SD_PATH_SMS)) return false;
    Key k;
    if (!key(k,true)) return false;
    const Paths& p=paths(kind);
    // Inspect only authenticated records, with a finite two-generation bound.
    if (dedup) {
        bool exists=false;
        auto visit=[&](const JsonDocument& item) {
            const char* id=item["k"]|"";
            if (std::strcmp(id,dedup)==0) { exists=true; return false; }
            return true;
        };
        if (!records(p.current,p,k,kMaxJournal,visit)) return false;
        if (exists) return true;
        if (!records(p.previous,p,k,kMaxJournal,visit)) return false;
        if (exists) return true;
    }
    const size_t n=measureJson(doc);
    if (!n || n>kMaxPlain) return false;
    std::string plain,line;
    plain.reserve(n);
    if (serializeJson(doc,plain)!=n) { wipe(plain); return false; }
    uint8_t nonce[kNonce];
    auto* rng=entropy::global();
    const bool encoded=rng && rng->fill(nonce,sizeof nonce)==entropy::Entropy::Status::Ok &&
        seal(k.value,nonce,p.aad,plain,line);
    wipe(plain);
    if (!encoded) return false;
    size_t oldSize=0;
    if (SD.exists(p.current)) {
        File old=SD.open(p.current,FILE_READ);
        if (!old) return false;
        oldSize=old.size(); old.close();
        if (oldSize>kMaxJournal) return false;
        if (oldSize+line.size()+2>kMaxJournal) {
            if (SD.exists(p.previous) && !SD.remove(p.previous)) return false;
            if (!SD.rename(p.current,p.previous)) return false;
            oldSize=0;
        }
    }
    File f=SD.open(p.current,FILE_APPEND);
    if (!f) return false;
    // A leading newline isolates a torn previous record after a power loss.
    const bool ok=f.print('\n')==1 && f.write(reinterpret_cast<const uint8_t*>(line.data()),line.size())==line.size() &&
        f.print('\n')==1;
    f.flush(); f.close();
    if (!ok) return false;
    // Verify exact bytes from a newly opened handle before acknowledging a durable SMS.
    f=SD.open(p.current,FILE_READ);
    if (!f || f.size()!=oldSize+line.size()+2 || !f.seek(oldSize+1)) return false;
    uint8_t verify[512];
    for (size_t pos=0;pos<line.size();) {
        const size_t n=std::min(sizeof verify,line.size()-pos);
        if (f.read(verify,n)!=n || std::memcmp(verify,line.data()+pos,n)!=0) return false;
        pos+=n;
    }
    return f.read()=='\n';
}
void read(Kind kind, const std::function<void(const JsonDocument&)>& visit) {
    SharedSPILock lock(pdMS_TO_TICKS(100));
    if (!lock.locked() || SD.cardType()==CARD_NONE) return;
    Key k;
    if (!key(k,false)) return;
    const Paths& p=paths(kind);
    auto each=[&](const JsonDocument& doc) { visit(doc); return true; };
    (void)records(p.previous,p,k,kReadTail,each);
    (void)records(p.current,p,k,kReadTail,each);
}
} // namespace bothy::fw::phonejournal
