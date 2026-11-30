//
//  ZipReader.cpp — see ZipReader.h
//
#include "ZipReader.h"

#include <algorithm>

namespace emod {
namespace zip {

namespace {
const uint32_t SIG_LOCAL = 0x04034b50, SIG_CENTRAL = 0x02014b50, SIG_EOCD = 0x06054b50;
const size_t EOCD_LEN = 22, CENTRAL_LEN = 46, LOCAL_LEN = 30, MAX_COMMENT = 65535;

unsigned u16(const uint8_t* p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
uint32_t u32(const uint8_t* p) { return u16(p) | (uint32_t)u16(p + 2) << 16; }
}  // namespace

Status readDirectory(uint64_t fileSize, const ReadAt& readAt, unsigned maxEntries, std::vector<Entry>* out) {
    out->clear();
    if (fileSize < EOCD_LEN) return NOT_ZIP;
    // The EOCD is the last 22 bytes plus a comment of at most 64 KB: search that tail from the end.
    const uint64_t tailLen = std::min<uint64_t>(fileSize, EOCD_LEN + MAX_COMMENT);
    const uint64_t tailAt = fileSize - tailLen;
    std::vector<uint8_t> tail((size_t)tailLen);
    if (!readAt(tailAt, tail.data(), tail.size())) return READ_FAILED;
    size_t e = (size_t)-1;
    for (size_t i = tail.size() - EOCD_LEN + 1; i-- > 0;)
        if (u32(&tail[i]) == SIG_EOCD) { e = i; break; }
    if (e == (size_t)-1) return NOT_ZIP;
    const uint8_t* q = &tail[e];
    const unsigned count = u16(q + 10);
    const uint32_t cdSize = u32(q + 12), cdOff = u32(q + 16);
    if (u16(q + 4) != 0 || u16(q + 6) != 0 || count != u16(q + 8)) return MULTI_PART;
    if (count == 0xffff || cdSize == 0xffffffffu || cdOff == 0xffffffffu) return ZIP64;
    if (count > maxEntries) return TOO_MANY;
    const uint64_t eocdAt = tailAt + e;
    if ((uint64_t)cdOff + cdSize > eocdAt) return DAMAGED;

    std::vector<uint8_t> cd(cdSize);
    if (cdSize && !readAt(cdOff, cd.data(), cd.size())) return READ_FAILED;
    size_t at = 0;
    out->reserve(count);
    for (unsigned k = 0; k < count; ++k) {
        if (at + CENTRAL_LEN > cd.size() || u32(&cd[at]) != SIG_CENTRAL) return DAMAGED;
        const uint8_t* c = &cd[at];
        Entry en;
        en.flags = u16(c + 8);
        en.method = u16(c + 10);
        en.crc = u32(c + 16);
        en.csize = u32(c + 20);
        en.usize = u32(c + 24);
        const size_t nl = u16(c + 28), xl = u16(c + 30), cl = u16(c + 32);
        en.local = u32(c + 42);
        if (en.csize == 0xffffffffu || en.usize == 0xffffffffu || en.local == 0xffffffffu) return ZIP64;
        if (at + CENTRAL_LEN + nl + xl + cl > cd.size()) return DAMAGED;
        en.name.assign((const char*)c + CENTRAL_LEN, nl);
        at += CENTRAL_LEN + nl + xl + cl;
        out->push_back(en);
    }
    return OK;
}

Status dataStart(uint64_t fileSize, const ReadAt& readAt, const Entry& e, uint64_t* start) {
    uint8_t lh[LOCAL_LEN];
    if ((uint64_t)e.local + LOCAL_LEN > fileSize) return DAMAGED;
    if (!readAt(e.local, lh, sizeof lh)) return READ_FAILED;
    if (u32(lh) != SIG_LOCAL) return DAMAGED;
    *start = (uint64_t)e.local + LOCAL_LEN + u16(lh + 26) + u16(lh + 28);
    if (*start + e.csize > fileSize) return TRUNCATED;
    return OK;
}

}  // namespace zip
}  // namespace emod
