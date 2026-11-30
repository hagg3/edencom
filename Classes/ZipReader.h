//
//  ZipReader.h
//  Emod — CX-10. The one zip central-directory reader: pack installs (PackInstall::installZip, the
//  zip in memory) and world imports (emod::WorldSource, a file that may pass 4 GB of .eden inside a
//  smaller archive) both parse a zip here, so a hostile zip is refused in one place.
//
//  Read only what both callers need: the end-of-central-directory record, the central directory and
//  one entry's local header. Refused: zip64 (any 0xFFFF/0xFFFFFFFF marker), multi-disk archives, a
//  central directory outside the file or overlapping the EOCD, any record that runs past its region.
//  The central directory's sizes are authoritative: the local header's are legitimately zero when the
//  archiver streamed (general-purpose bit 3). Unpacking (stored / raw deflate), names and CRCs are
//  the caller's.
//
#ifndef EMOD_ZIP_READER_H
#define EMOD_ZIP_READER_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace emod {
namespace zip {

struct Entry {
    std::string name;
    unsigned method = 0, flags = 0;          // 0 stored, 8 deflate; bit 0 of flags = encrypted
    uint32_t crc = 0, csize = 0, usize = 0;
    uint32_t local = 0;                      // the local header's offset
};

enum Status {
    OK = 0,
    NOT_ZIP,          // no end-of-central-directory record
    MULTI_PART,       // a split / multi-disk archive
    ZIP64,            // a zip64 marker anywhere
    TOO_MANY,         // more entries than the caller allows
    DAMAGED,          // a record outside its region, a wrong signature
    TRUNCATED,        // an entry's data runs past the end of the file
    READ_FAILED,      // the ReadAt callback failed
};

// Reads `n` bytes at offset `off` of the archive into `dst`; false on a short read or an error.
typedef std::function<bool(uint64_t off, void* dst, size_t n)> ReadAt;

// The central directory of an archive `fileSize` bytes long, in directory order.
Status readDirectory(uint64_t fileSize, const ReadAt& readAt, unsigned maxEntries, std::vector<Entry>* out);

// Where `e`'s compressed bytes start (past its local header); e.csize bytes from there are in the file.
Status dataStart(uint64_t fileSize, const ReadAt& readAt, const Entry& e, uint64_t* start);

}  // namespace zip
}  // namespace emod

#endif
