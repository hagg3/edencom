//
//  EdenWorldStore.h
//  Eden — Stage S / S.3: the `.emod` world container (docs/emod-file-format.md is normative).
//
//  Standalone on purpose: C++ only, no ObjC, no engine globals, no FileManager. S.4 routes
//  FileManager to it behind g_world_format; until then nothing in the game calls it, and the
//  only callers are its self-test (EdenWorldStoreSelftest.cpp: `eden_native --emod-selftest`,
//  web-port-final:web/tools/headless-emod-store-test.js). The reference it is checked against is
//  port/tools/emod.py, which shares no code with this file on purpose.
//
//  Two classes:
//    EdenWorldStore     open / scan / recover a `.emod`; read columns (with the spec's
//                       damaged-record fallback) and singletons; append a batch + COMMIT + fsync;
//                       compact; verify.
//    EdenEmodConverter  `.eden` -> `.emod` as a FORWARD-ONLY byte sink (plan §4 "Downloads and
//                       imports"): feed() it the bytes of a raw `.eden` in any chunking, in order,
//                       once, then finish(). Never seeks the source, so the same converter serves
//                       a local file, an inflating download and a browser import. Output is
//                       byte-identical to `emod.py convert` (and to `emod.py convert --stream`).
//
//  Threading: one owner at a time, like FileManager (plan §1). Nothing here is thread-safe and
//  nothing here needs to be.
//
#ifndef Eden_EdenWorldStore_h
#define Eden_EdenWorldStore_h

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace emod {

// ---- format constants (docs/emod-file-format.md) ------------------------------------------
enum : uint32_t {
    FILE_HEADER = 64,
    REC_HEADER = 32,
    MAX_PAYLOAD = 16u << 20,
    RESYNC_BUDGET_BASE = 64u << 20,   // QA.13: resync budget = 4 x file size + this (spec "Reading" rule 2)
    BAND = 8192,                 // 4,096 type bytes + 4,096 paint bytes, CC(x,z,y) order
    EDEN_HEADER = 192,           // WorldFileHeader
    EDEN_DIR_ROW = 16,           // ColumnIndex
    EDEN_ENT = 60,               // EntityData
    EDEN_MAX_SLOTS = 400,
    TRAILER_MAX = 1u << 20,
    GENERATOR_LEN = 28,          // H.4: the GENERATOR record (TerrainGenerator.h CLASSIC_RECORD_BYTES)
    SKY_CLOCK_LEN = 16,          // DN.2: the SKY_CLOCK record (Classes/SkyCycle.h)
    WEATHER_LEN = 32,            // AT.1b: the WEATHER record (Classes/Weather.h)
    LIGHTING_LEN = 8,            // LM.2: the LIGHTING record (Lighting.h light_recordDecode)
    // K.1-2: FileHeader flags bit 0 = type bytes 128-255 are defined by the live BLOCK_PALETTE. MB.1: bit 1 = a type
    // byte 80 is a small-block host whose cells are in its column's live SMALL_BLOCKS. Any other bit is still "written
    // by a newer build".
    FH_FLAG_BLOCK_PALETTE = 1,
    FH_FLAG_SMALL_BLOCKS = 2,
    PALETTE_VERSION = 1,
    PALETTE_HEAD = 8,            // u32 version, u32 count
    PALETTE_ENTRY = 68,          // u8 id, u8 fallback_type, u8 fallback_paint, u8 flags, char name[64]
    PALETTE_MAX = 128,
    PALETTE_PAINT_MAX = 54,
    PALETTE_UNKNOWN_FALLBACK = 2,   // TYPE_STONE: the fallback of an `emod:unknown_<id>` reservation (D13)
    // K.6-5: MOD_DATA (docs/emod-file-format.md "MOD_DATA"): u32 version, u32 count, then per pack char id[24]
    // (NUL padded), u32 len, len opaque bytes (the scripting runtime's encoding; the format checks the framing only).
    MOD_DATA_VERSION = 1,
    MOD_DATA_HEAD = 8,
    MOD_DATA_ID = 24,
    MOD_DATA_ENTRY_HEAD = 28,    // id + len
    MOD_DATA_MAX_PACKS = 64,
    MOD_DATA_ENTRY_MAX = 64u << 10,
    MOD_DATA_MAX = 1u << 20,     // decoded, the whole record
    // MB.1: SMALL_BLOCKS (docs/emod-file-format.md "SMALL_BLOCKS"): u16 version, u16 count, then `count` entries
    // ascending by pos: u16 pos (lx << 12 | lz << 8 | y), u8 n (2 or 4), u8 flags 0, n^3 cell types, n^3 cell paints.
    SMALL_VERSION = 1,
    SMALL_HEAD = 4,
    SMALL_HOST_TYPE = 80,        // the host voxel's type byte (TYPE_CUSTOM); its paint byte is 0
    SMALL_MAX_HOSTS = 4096,      // per column record
    SMALL_MAX_PER_CHUNK = 256,   // per 16^3 chunk (the mesher's vertex budget)
    SMALL_RAW_MAX = 64,          // a payload up to this many bytes is stored codec 0, a larger one compressed
    SMALL_DECODED_MAX = SMALL_HEAD + SMALL_MAX_HOSTS * (4 + 2 * 64),   // 540,676
    // BLD.8: PLACES (docs/emod-file-format.md "PLACES"): u32 version, u32 count, then per place f32 x, y, z, yaw, pitch,
    // u8 kind, u8[3] 0, char name[48].
    PLACES_VERSION = 1,
    PLACES_HEAD = 8,
    PLACES_ENTRY = 72,
    PLACES_NAME = 48,            // with at least one NUL
    PLACES_MAX = 64,
};
enum RecordType : uint8_t {
    T_COLUMN = 1, T_WORLD_HEADER = 2, T_CREATURES = 3, T_SIGN_TRAILER = 4,
    T_PROVENANCE = 5, T_SUMMARY = 6, T_COMMIT = 7, T_INDEX = 8,
    T_GENERATOR = 9,             // H.4: Classic generator settings, 28 B, written once (TerrainGenerator.h)
    T_BLOCK_PALETTE = 10,        // K.1-2: the world's palette for type bytes 128-255, codec 0 (needs flags bit 0)
    T_SKY_CLOCK = 11,            // DN.2: the day/night clock, 16 B, codec 0 (Classes/SkyCycle.h)
    T_WEATHER = 12,              // AT.1b: the weather state, 32 B, codec 0 (Classes/Weather.h)
    T_MOD_DATA = 13,             // K.6-5: per-pack saved script data (eden.store), any codec, <= 1 MiB decoded
    T_LIGHTING = 14,             // LM.2: the lamp light mode (Legacy / New Dawn), 8 B, codec 0 (Lighting.h)
    // MB.1: a column's small-block hosts, keyed by (x, z) like COLUMN (needs flags bit 1). 16, not 15: 15 stays the
    // fixtures' and the self-tests' example of a reserved type a newer build might write.
    T_SMALL_BLOCKS = 16,
    T_PLACES = 17,               // BLD.8: the player's saved places, any codec, <= 4,616 B decoded (Classes/Places.h)
};
// A type this build reads (15 and 18..255 are reserved: a member of its batch, otherwise ignored).
inline bool known_record_type(int t) { return (t >= 1 && t <= T_LIGHTING) || t == T_SMALL_BLOCKS || t == T_PLACES; }
enum Codec : uint8_t { C_NONE = 0, C_ZSTD = 1, C_ZLIB = 2 };
// QA.4 (A3-03): the most a record of `type` may declare it decodes to (RecordHeader `aux`; a COLUMN's
// is popcount(mask) x BAND <= 128 KiB). A reader refuses a larger one as "does not decode" (damage)
// BEFORE allocating, so a small file cannot ask for a GiB. Mirrors putRecord's limits; emod.py
// DECODED_MAX and docs/emod-file-format.md "Reading" carry the same table.
inline uint32_t record_decoded_max(int type) {
    switch (type) {
    case T_COLUMN: return 16 * BAND;
    case T_WORLD_HEADER: return EDEN_HEADER;
    case T_CREATURES: return EDEN_MAX_SLOTS * EDEN_ENT;
    case T_SIGN_TRAILER: return TRAILER_MAX;
    case T_SUMMARY: return 16;
    case T_COMMIT: return 24;
    case T_GENERATOR: return GENERATOR_LEN;
    case T_BLOCK_PALETTE: return PALETTE_HEAD + PALETTE_MAX * PALETTE_ENTRY;
    case T_SKY_CLOCK: return SKY_CLOCK_LEN;
    case T_WEATHER: return WEATHER_LEN;
    case T_MOD_DATA: return MOD_DATA_MAX;
    case T_LIGHTING: return LIGHTING_LEN;
    case T_SMALL_BLOCKS: return SMALL_DECODED_MAX;
    case T_PLACES: return PLACES_HEAD + PLACES_MAX * PLACES_ENTRY;
    default: return MAX_PAYLOAD;   // PROVENANCE (its lists grow with the source's directory), INDEX, reserved
    }
}

uint32_t crc32_of(const void* p, size_t n, uint32_t crc = 0);

// SHA-256 (PROVENANCE's source hash; the self-test's state digest). Small and local: nothing in
// the tree links one on every target.
struct Sha256 {
    uint32_t h[8]; uint64_t len; uint8_t buf[64]; size_t fill;
    Sha256();
    void update(const void* p, size_t n);
    void final(uint8_t out[32]);
};

// Encoder/decoder with a reusable zstd context each (created lazily, freed in the destructor).
// Encoding is what conversion, compaction and saves share, so all three produce the same bytes.
class Codecs {
public:
    Codecs();
    ~Codecs();
    // (codec, stored bytes) for `n` decoded bytes. Empty input, `compress == false` or
    // `codec == C_NONE` -> C_NONE and the bytes themselves. zstd: level 3, content checksum on,
    // content size on, no dictionary id (the spec's byte-identical writer).
    bool encode(int codec, const uint8_t* p, size_t n, bool compress, uint8_t* outCodec,
                std::vector<uint8_t>& out);
    // Strict decode: exactly one frame/stream, no trailing bytes, decoded length == `expect`,
    // zstd frames must carry the content checksum and content size. False on any violation.
    bool decode(int codec, const uint8_t* p, size_t n, size_t expect, uint8_t* out);
private:
    void* cctx_; void* dctx_;
    Codecs(const Codecs&); Codecs& operator=(const Codecs&);
};

// ---- BLOCK_PALETTE (K.1-2; docs/emod-file-format.md "BLOCK_PALETTE"; emod.py parse_palette) ----------
struct PaletteEntry {
    uint8_t id, fallbackType, fallbackPaint, flags;
    std::string name;            // D15 `namespace:path`, without the NUL padding
};
// D15: `[a-z0-9_]{1,24}:[a-z0-9_/]{1,48}`, <= 63 bytes, never the stock namespace `eden:`.
bool palette_name_ok(const std::string& name);
// Parses and checks every rule of one record (version, count, length, ascending distinct ids 128-255,
// fallback type 1-127 but not 66-70/75-79/80, paint 0-54, flags 0, NUL-padded name, distinct names).
// Entries that break a rule are reported in `errs` and left out of `out` (both may be null).
bool palette_parse(const uint8_t* p, size_t n, std::vector<PaletteEntry>* out, std::vector<std::string>* errs);
// The record's bytes for `entries` (sorted by id here; not checked: palette_parse the result).
void palette_build(std::vector<PaletteEntry> entries, std::vector<uint8_t>& out);
// D8/D16: the ids `newer` dropped or changed relative to `older` (empty == a valid successor).
std::vector<int> palette_lost_ids(const std::vector<uint8_t>& older, const std::vector<uint8_t>& newer);

// ---- MOD_DATA (K.6-5; docs/emod-file-format.md "MOD_DATA"; emod.py parse_mod_data) ----------------------------
struct ModDataEntry {
    std::string id;              // a pack id, `[a-z0-9_]{1,24}`, without the NUL padding
    std::vector<uint8_t> data;   // <= 64 KiB, opaque here
};
// `[a-z0-9_]{1,24}` (the pack id rule, ContentPack).
bool mod_data_id_ok(const std::string& id);
// Checks every rule of one record (version 1, count <= 64, each id NUL padded and valid, strictly ascending,
// each len <= 64 KiB, the payload ending exactly after the last entry, <= 1 MiB). False: the first broken rule in
// `why` (may be null) and `out` cleared. A reader ignores a record that breaks any rule, whole.
bool mod_data_parse(const uint8_t* p, size_t n, std::vector<ModDataEntry>* out, std::string* why);
// The record's bytes for `entries` (sorted by id here; not checked: mod_data_parse the result).
void mod_data_build(std::vector<ModDataEntry> entries, std::vector<uint8_t>& out);

// ---- PLACES (BLD.8; docs/emod-file-format.md "PLACES"; emod.py parse_places) ---------------------------------
struct PlaceEntry {
    float x = 0, y = 0, z = 0;   // the player's feet, y up
    float yaw = 0, pitch = 0;    // degrees, as Player's
    uint8_t kind = 0;            // 0 = a place; any other is a later build's and is kept
    std::string name;            // UTF-8, 1 to 47 bytes, no control characters
};
bool place_name_ok(const std::string& name);
// Checks every rule of one record. False: the first broken rule in `why` (may be null) and `out` cleared. A reader
// ignores such a record, whole.
bool places_parse(const uint8_t* p, size_t n, std::vector<PlaceEntry>* out, std::string* why);
// The record's bytes for `entries`, in their order (not checked: places_parse the result).
void places_build(const std::vector<PlaceEntry>& entries, std::vector<uint8_t>& out);

// ---- SMALL_BLOCKS (MB.1; docs/emod-file-format.md "SMALL_BLOCKS"; emod.py parse_small_blocks) ------------------
struct SmallBlockEntry {
    uint16_t pos;                // lx << 12 | lz << 8 | y (lx, lz 0-15 in the column; y absolute)
    uint8_t n;                   // 2 (1/2 blocks) or 4 (1/4 blocks)
    std::vector<uint8_t> cells;  // n^3 types then n^3 paints, index (cx * n + cz) * n + cy (y fastest, like CC)
    int lx() const { return pos >> 12; }
    int lz() const { return (pos >> 8) & 15; }
    int y() const { return pos & 255; }
};
// The structural rules of one record (S3): version 1, count <= 4,096, entries strictly ascending by pos, y below
// `bands` x 16, n 2 or 4, flags 0, <= 256 entries per 16^3 chunk, the payload ending exactly after the last entry.
// False: the first broken rule in `why` (may be null), `out` cleared. A reader treats such a record as one that does
// not decode. Cell contents are verify's (small_cells_problem).
bool small_blocks_parse(const uint8_t* p, size_t n, int bands, std::vector<SmallBlockEntry>* out, std::string* why);
// The record's bytes for `entries` (sorted by pos here; not checked: small_blocks_parse the result).
void small_blocks_build(std::vector<SmallBlockEntry> entries, std::vector<uint8_t>& out);
// D9, stock ids: what a cell may hold besides air and any byte >= 128 (whose meaning only the pack knows): the plain
// cubes and grasses. Not TNT, fireworks, block TNT, vines, algae, objects, lamps, ramps, sides, liquids or 80.
bool small_cell_type_ok(int type);
// S5 for one entry: empty when its cells are legal; else the first problem. `warn` (may be null) gets a
// non-canonical form's description (every cell the same, or a 1/4 host that could be stored as 1/2).
std::string small_cells_problem(const SmallBlockEntry& e, std::string* warn);

// ---- the `.eden` trailer section BPL1 (K.1-4; docs/eden-file-format.md "BPL1"; emod.py trailer_find_palette) ----
// A section like SGN1/CMB1: `BPL1 | u32 inner_len | u32 w3`, then `BPL1` + a BLOCK_PALETTE record's bytes
// (`u32 version | u32 count | count x 68 B`), so inner_len = 12 + 68 * count. Read by the trailer model's walk
// (rows tagged ff ff ff ff, sections until a zero magic, an all-zero tail); SGN1/CMB1 are not checked here.
// The record bytes of the trailer's one well-formed BPL1. False: the trailer cannot be walked, has no BPL1,
// has more than one, or it is malformed. The bytes are not checked: palette_parse them.
bool trailer_find_palette(const uint8_t* t, size_t n, std::vector<uint8_t>* record);
// `t` with its BPL1 replaced by one holding `record` (in the first BPL1's slot, keeping its w3; appended after
// the last section when there is none) or removed (`record` null); every other section as it was. The zero
// tail is kept only when the sections' total size is unchanged (so an equal replacement is byte-identical);
// otherwise the payload is re-padded to a whole row. No section left -> empty. False (`out` untouched): the
// trailer cannot be walked.
bool trailer_put_palette(const std::vector<uint8_t>& t, const std::vector<uint8_t>* record, std::vector<uint8_t>& out);
// The palette a `.eden` conversion writes (docs/emod-file-format.md "Conversion from .eden"): `bpl1` must
// palette_parse clean and name no `emod:unknown_*` but its own id's; then every type byte >= 128 in `seen`
// (null: none) without an entry gets `emod:unknown_<id>` (D13). False (no record, no flag): `bpl1` is not
// such a palette. The answer does not depend on `seen`, so a converter can decide the flag first.
bool converted_palette(const std::vector<uint8_t>& bpl1, const bool seen[256], std::vector<uint8_t>& out);
// Marks every type byte >= 128 of `bands` bands at `col` (a full column, or a COLUMN payload of `bands`
// stored bands) in `seen`.
void mark_high_type_bytes(const uint8_t* col, int bands, bool seen[256]);

// (band_mask, payload) for one full-stride column: a band is stored iff any of its 8,192 bytes
// is non-zero (type plane OR paint plane — paint-only bands are real).
uint16_t split_bands(const uint8_t* col, int bands, std::vector<uint8_t>& payload);
void join_bands(uint16_t mask, const uint8_t* payload, int bands, uint8_t* col);

// ---- a `.eden`'s height (S.3b) ----------------------------------------------------------------
// 4 (64z) or 16 (256z) bands, decided from the FILE: the header `version` is not a height marker
// (the 2026 game stamps v2 on some 256z worlds). The sibling editor's rule, VuencEdit
// `detect_chunk_size_by_creature_gap`: version 5/6 -> 16; otherwise the stride (131,072 tried
// first, then 32,768) for which `directory_offset - (highest live offset + stride)` is 0 or a
// whole number of 60-byte slots <= 24,000; when neither is, the smallest gap between distinct
// live offsets (>= 131,072 -> 16); with fewer than two columns, 4. `offsets` are the LIVE rows'
// chunk_offsets (last row wins per key, unaddressable rows skipped), in any order.
// FileManager::probeWorldHeight, convertWorldTo64 and the converter all call this one function;
// emod.py and eden-convert.js restate it.
int eden_detect_bands(int32_t version, uint64_t dirOff, const uint64_t* offsets, size_t n);
// Same, over the raw header and directory region (`directory_offset`..EOF) of a file.
int eden_detect_bands_raw(const uint8_t header[EDEN_HEADER], const uint8_t* dir, size_t dirLen);

// ---- a `.eden`'s layout, as the engine reads it (S.5: shared with EdenWorldExport) ------------
// FileManager::readDirectory + deriveColumnSpans over the header, the file size and the directory
// region: the converter's own parser, exposed. `cols` are in OFFSET order (= an `.emod`'s ord),
// `dirOrder` is the live keys in directory-row order, `trailer` the post-directory sign/command-
// block rows verbatim (empty when none or over 1 MiB). False: the creature block would start
// inside the header.
struct EdenLayoutCol { int32_t x, z; uint64_t off, span; };
struct EdenLayout {
    int32_t version;
    int bands;
    uint32_t slots, flags;
    uint64_t dirOff, blockEnd;
    std::vector<EdenLayoutCol> cols;
    std::vector<std::pair<int32_t, int32_t> > dirOrder;
    std::vector<uint8_t> trailer;
};
bool eden_read_layout(const uint8_t header[EDEN_HEADER], uint64_t fileSize, const std::vector<uint8_t>& dirRegion,
                      EdenLayout& out);

// The store's portable file primitives (UTF-8 paths on Windows, 64-bit offsets, fsync, atomic
// replace), for the S.5 exporter so the two never disagree about durability. Since CX-10 each is a
// thin forward to eden_fs (port/src/shim/foundation/eden_fs.h), the one file-I/O layer.
namespace io {
FILE* fopen_utf8(const char* path, const char* mode);
bool seek_to(FILE* f, uint64_t off);
uint64_t file_size(FILE* f);
bool sync_file(FILE* f);
bool replace_file(const std::string& from, const std::string& to);
void remove_file(const std::string& path);
}

// ---- the store ------------------------------------------------------------------------------
class EdenWorldStore {
public:
    enum ReadResult {
        READ_OK = 0,          // the newest committed version decoded
        READ_FALLBACK,        // it did not; an earlier committed version did (damage)
        READ_AIR_DAMAGED,     // no version decodes: air, and the caller must NOT mark it modified
        READ_ABSENT,          // no such key
    };
    struct Summary { uint32_t liveColumns, nextOrd; uint16_t bandOr; };

    EdenWorldStore();
    ~EdenWorldStore();

    // K.1-2: whether open() accepts FileHeader flags bit 0 (a world with a block palette). Off, the refusal
    // is word for word a pre-K.1 build's (D3). ON since K.1-3 (BlockRegistry resolves the palette and
    // rebuild2() keeps every byte >= 128); --emod-selftest turns it off for its old-reader case.
    // Process-wide; set it before any store is opened.
    static bool acceptPaletteFlag;
    // MB.1: the same for FileHeader flags bit 1 (small blocks). ON since MB.2 (the engine loads and saves hosts);
    // --emod-selftest turns it off for its old-reader case.
    static bool acceptSmallFlag;

    // Open and scan per the spec's reading rules. Returns false (and error()) when the file must
    // be refused: unreadable, bad file header, or no valid commit. `writable` opens r+b; nothing
    // is written until commitBatch(). `checkCrc = false` exists ONLY for the corrupt gate's
    // control run (it must then fail). `headerOnly` (X.12, read-only previews such as World
    // Properties) scans record headers only: payloads are neither read nor CRC-checked and padding
    // is not inspected, so opening costs one 32-byte read per record, not the file. Records read
    // afterwards still have to decode, but their CRCs are not checked: for display only.
    bool open(const char* path, bool writable, bool checkCrc = true, bool headerOnly = false);
    // A brand-new world: writes a 64-byte file header to `path`.creating. The first
    // commitBatch() (which must carry WORLD_HEADER and CREATURES) fsyncs and renames it to
    // `path`, so a world never appears on disk without a committed batch. If that rename fails, the
    // store stays open on `path`.creating (creating() true) and every later commit retries it (FX-9).
    bool create(const char* path, int bands, uint64_t createdUnix);
    void close();
    bool isOpen() const { return f_ != nullptr; }
    bool creating() const { return creating_; }

    const std::string& error() const { return error_; }
    const std::string& path() const { return path_; }
    int bands() const { return bands_; }
    uint32_t fileFlags() const { return fileFlags_; }
    bool paletteFlag() const { return (fileFlags_ & FH_FLAG_BLOCK_PALETTE) != 0; }
    bool smallFlag() const { return (fileFlags_ & FH_FLAG_SMALL_BLOCKS) != 0; }
    uint64_t createdUnix() const { return created_; }
    uint64_t fileSize() const { return size_; }
    uint32_t lastSeq() const { return lastSeq_; }
    // The spec's per-session damaged flag: media damage inside committed data, or a live record
    // that failed to decode. Blocks compaction. A torn last batch / a tail is NOT damage.
    bool damaged() const { return !damage_.empty(); }
    bool torn() const { return torn_; }
    uint64_t tailBytes() const { return tailBytes_; }
    uint64_t truncationPoint() const { return truncateAt_; }
    const std::vector<std::string>& damage() const { return damage_; }
    const std::vector<std::string>& warnings() const { return warnings_; }
    double openMs() const { return openMs_; }
    // QA.13: what the scan's resync spent of its per-open budget (spec "Reading" rule 2): the bytes
    // charged (32 + payload_len per attempt), the attempts, and whether the budget ran out.
    uint64_t resyncCharged() const { return resyncCharged_; }
    uint64_t resyncAttempts() const { return resyncAttempts_; }
    bool resyncExhausted() const { return resyncOut_; }
    static uint64_t resyncBudget(uint64_t fileSize) { return 4 * fileSize + RESYNC_BUDGET_BASE; }

    // ---- live view
    size_t columnCount() const { return colIndex_.size(); }
    std::vector<std::pair<int32_t, int32_t> > columnKeys() const;   // ord order
    bool hasColumn(int32_t x, int32_t z) const;
    // Mask of the newest committed version (what SUMMARY counts); 0 if absent.
    uint16_t columnMask(int32_t x, int32_t z) const;
    // The CRC of the column's newest record, read from the file: another number means other bytes. 0 = no column.
    uint32_t columnCrc(int32_t x, int32_t z);
    // `out` receives bands() * 8192 bytes (cleared bands zero). `maskOut` (may be null) gets the
    // mask of the version actually used.
    ReadResult readColumn(int32_t x, int32_t z, uint8_t* out, uint16_t* maskOut = nullptr);
    bool hasRecord(int type) const { return type > 0 && type < 256 && latestT_[type] >= 0; }
    // Newest decodable committed version of a singleton type (WORLD_HEADER, CREATURES, ...).
    ReadResult readRecord(int type, std::vector<uint8_t>& out);
    // MB.1: the live SMALL_BLOCKS of (x, z): the newest applied version that decodes AND small_blocks_parse()s (an
    // earlier one is READ_FALLBACK, none READ_AIR_DAMAGED: both damage). READ_ABSENT without flags bit 1 (a type-16
    // record in an unflagged file is ignored) or without a record. A count-0 record reads as READ_OK, no entries.
    ReadResult readSmallBlocks(int32_t x, int32_t z, std::vector<SmallBlockEntry>& out);
    // Keys with a live SMALL_BLOCKS of any count, ascending (x, z); empty without flags bit 1.
    std::vector<std::pair<int32_t, int32_t> > smallBlockKeys() const;
    // The entries in the live records (the export report's count). -1 if one does not decode.
    int64_t smallHostCount();
    // MB.2: does (x, z) have a live SMALL_BLOCKS that is not count 0 (by its decoded length; nothing is decoded)? The
    // save writes a column's record when the column has hosts or this is true, so a removed last host is recorded.
    bool hasSmallHosts(int32_t x, int32_t z) const;
    Summary summary() const;
    // Bytes no live record uses (superseded versions + record overhead of dead ones); the
    // compaction policy's input.
    uint64_t deadBytes() const;
    // The plan's policy (§6): at open/close only, when dead > max(50% of the file, 4 MB).
    bool shouldCompact() const;

    // ---- writing (append-only; docs/emod-file-format.md "Batches and commits")
    // Columns are full-stride (bands() * 8192 bytes). A rewritten column keeps its ord; a new one
    // takes SUMMARY.next_ord. Singletons: WORLD_HEADER, GENERATOR, SKY_CLOCK, WEATHER, LIGHTING, BLOCK_PALETTE and
    // SUMMARY are stored raw, the rest compressed with the store's codec. Nothing reaches the file
    // until commitBatch(). A BLOCK_PALETTE is refused unless the file is flagged (compact(true)
    // first: D14), it obeys palette_parse, and it keeps every entry of the live one (D8). A MOD_DATA
    // must obey mod_data_parse, a PLACES places_parse.
    void beginBatch();
    bool putColumn(int32_t x, int32_t z, const uint8_t* column);
    bool putRecord(int type, const void* data, size_t len);
    // MB.1: SMALL_BLOCKS (x, z) with `entries` (sorted here; empty = the column has no hosts now). Refused without
    // flags bit 1 (compact(..., setSmallFlag) first) and for entries small_blocks_parse would refuse. Stored codec 0 up
    // to 64 B, else with the store's codec. The caller writes it in the batch of the COLUMN whose hosts it describes.
    bool putSmallBlocks(int32_t x, int32_t z, const std::vector<SmallBlockEntry>& entries);
    size_t batchRecords() const { return batchRecs_.size(); }
    // Truncates to the truncation point, appends the batch + SUMMARY + COMMIT in ONE write,
    // flushes and fsyncs. On failure the file is truncated back to the last commit and the
    // in-memory state is unchanged (the caller keeps its modified flags: today's "save skipped,
    // flags survive" contract).
    bool commitBatch();
    void abortBatch() { batch_.clear(); batchRecs_.clear(); }
    void setCodec(int codec) { codec_ = codec; }

    // Rewrites the live state as one batch into `path`.compact, fsyncs, renames over `path` and
    // reopens. Refused when damaged() (the bad bytes must never be the only copy destroyed),
    // when read-only, or mid-batch. zstd payloads are copied verbatim after a successful decode;
    // other codecs are re-encoded with the store's codec. Order: WORLD_HEADER, CREATURES,
    // SIGN_TRAILER (if non-empty), PROVENANCE, GENERATOR, SKY_CLOCK, WEATHER, then MOD_DATA and the newest
    // record of each reserved type (15, 17-255, ascending; K.6-5a), COLUMNs by ord, SMALL_BLOCKS (MB.1), BLOCK_PALETTE, SUMMARY,
    // COMMIT — conversion's order, so compacting a fresh conversion reproduces it byte for byte.
    // MOD_DATA, LIGHTING (LM.2, a malformed one included) and a reserved-type record are copied verbatim (codec, band_mask, x, z, aux and the stored
    // bytes) after they decode (a MOD_DATA that breaks its framing rules too: the game ignores it, never rewrites it): a world a newer build saved keeps that build's records through this one's
    // compaction. emod.py `compact` is the reference, byte for byte.
    //
    // K.1-2, the flag compaction (`setPaletteFlag` on an unflagged file; plan D13/D14): the new file
    // has FileHeader flags bit 0 and a BLOCK_PALETTE holding `palette` (record bytes; null = no
    // entries) plus an `emod:unknown_<id>` entry (fallback stone) for every type byte >= 128 a live
    // column holds with no entry, so a later allocation can never give old garbage a meaning. A
    // supplied entry whose id is such a latent byte is refused with nothing replaced (latentIds()
    // says which). On a flagged file the flag is kept and the palette copied; `palette` must be null.
    // There is no instant at which the path holds a flagged file without its record: the rename is
    // the commit point.
    //
    // MB.1, the small-blocks flag compaction (`setSmallFlag` on a file without bit 1): the same, with bit 1 set in the
    // new header. A type-16 record in a file without bit 1 (no conforming writer makes one) is dropped. With bit 1, the
    // live SMALL_BLOCKS whose key has a live COLUMN and whose count is not 0 follow the COLUMNs in the same (ord, x, z)
    // order, before BLOCK_PALETTE: zstd copied verbatim after it decodes and parses, anything else re-encoded by
    // putSmallBlocks' rule.
    bool compact(bool setPaletteFlag = false, const std::vector<uint8_t>* palette = nullptr, bool setSmallFlag = false);
    // K.6-5b (U1 "Leave out"): compact() with the MOD_DATA record left out of the new file; everything else is
    // copied as compact() does. For a scratch copy only: never call it on a player's world.
    bool compactWithoutModData() { dropModData_ = true; const bool ok = compact(); dropModData_ = false; return ok; }
    // compact() into a world with no mod blocks and no small blocks: every type byte >= 128 and every host (type 80)
    // becomes air, no SMALL_BLOCKS or BLOCK_PALETTE is written and the FileHeader flags are clear; every other
    // record is copied as compact() does. Destructive: only ever on a copy of a player's world.
    bool compactPlain() { plain_ = true; const bool ok = compact(); plain_ = false; return ok; }
    // The type bytes >= 128 the last flag compaction found in live columns (ascending).
    const std::vector<uint8_t>& latentIds() const { return latent_; }

    // The full semantic check `emod.py verify` makes: every live record decodes, the invariants
    // hold, SUMMARY is exact. Returns damage + errors (empty == clean). Sets damaged() when it
    // finds a live record that does not decode.
    std::vector<std::string> verify();

    // SHA-256 of the live state, hex — identical to `emod.py digest` (state_digest_store).
    std::string stateDigest();

    // ---- test hooks (the crash-injection gate). Not for game code.
    // commitBatch() writes only the first `n` bytes of the batch, flushes, and returns false
    // WITHOUT truncating back — a process killed mid-write. SIZE_MAX disables.
    size_t testCrashAfter;
    // ... and, when true, extends the file with zeros to the batch's full length (a filesystem
    // that persisted the size but not the data).
    bool testCrashZeroFill;
    // ... and, when true, putRecord() skips its per-type length checks and putSmallBlocks() its record rules (the
    // corrupt-length cases: a record a buggy or foreign writer produced).
    bool testUncheckedPut;
    // compact() writes only the first `n` bytes of `path`.compact, closes the store and returns
    // false: the process died mid-compaction (the rename never happened). SIZE_MAX disables.
    size_t testCompactCrashAfter;
    // K.6-5a: `--emod-mutate=dropunknown` puts C-4 back: compact() drops the reserved types again,
    // as builds up to 0.5 did. Process-wide; the self-test's old-build leg must FAIL with it.
    static bool testDropUnknown;
    // FX-3: `--emod-mutate=createover` puts the bug back: create() does not check its target and the first
    // commit replaces whatever is at the final name. Process-wide; the create-over section must FAIL with it.
    static bool testCreateOver;
    // FX-9: the first commit's rename fails this many more times (each one decrements it); the batch is
    // committed in `.creating` and the next commit retries. `--emod-mutate=norenameretry` (testNoRenameRetry)
    // puts the bug back: a failed rename leaves the store closed, so every later save fails.
    size_t testRenameFails;
    static bool testNoRenameRetry;
    // MB.1: `--emod-mutate=smallnewest`: compaction treats type 16 as a reserved type again (keeps only the newest
    // record of the type, so every other column loses its hosts). `--emod-mutate=smallnoflag`: putSmallBlocks skips
    // its flag check and compact() ignores setSmallFlag (the first host written without the flag compaction).
    static bool testSmallNewest;
    static bool testSmallNoFlag;

private:
    bool dropModData_ = false;   // K.6-5b: compactWithoutModData's switch
    bool plain_ = false;         // compactPlain's switch
    struct Rec {               // a framed record
        uint64_t off, end;
        uint32_t aux, plen, seq, crc;
        int32_t x, z;
        uint16_t mask;
        uint8_t type, codec;
        bool padOk;
    };
    struct Entry {             // an applied record (history), newest last per key
        uint64_t off;          // record start
        uint32_t aux, plen;
        int32_t x, z;
        int32_t prev;          // previous applied version of the same key, -1 if none
        uint16_t mask;
        uint8_t type, codec;
    };
    static uint64_t colKey(int32_t x, int32_t z) { return ((uint64_t)(uint32_t)x << 32) | (uint32_t)z; }

    bool fail(const std::string& e) { error_ = e; return false; }
    bool readAt(uint64_t off, void* dst, size_t n);
    bool frame(uint64_t p, Rec* r, std::vector<uint8_t>& scratch, bool resync = false);
    void scan();
    void evaluate();
    void apply(const Rec& r);
    bool decodeEntry(const Entry& e, std::vector<uint8_t>& out);
    int decodeNewest(int32_t idx, std::vector<uint8_t>& out, int* back);
    void addRecord(uint8_t type, uint8_t codec, uint16_t mask, int32_t x, int32_t z, uint32_t aux,
                   const uint8_t* data, size_t n);
    bool fsyncFile();
    bool truncateTo(uint64_t n);

    FILE* f_;
    std::string path_, error_, finalPath_;
    bool writable_, checkCrc_, headerOnly_, creating_;
    int bands_;
    uint32_t fileFlags_;
    uint64_t created_, size_;
    std::vector<uint8_t> latent_;
    std::vector<Rec> recs_;                                    // scan output (cleared after open)
    std::vector<std::pair<uint64_t, uint64_t> > spans_;        // damaged spans [p, q)
    std::vector<Entry> entries_;
    std::unordered_map<uint64_t, int32_t> colIndex_;           // key -> newest entry
    std::unordered_map<uint64_t, int32_t> smallIndex_;         // MB.1: SMALL_BLOCKS key -> newest entry
    int decodeSmall(int32_t idx, std::vector<uint8_t>& raw, std::vector<SmallBlockEntry>* out, int* back);
    int32_t latestT_[256];
    std::vector<std::string> damage_, warnings_, errors_;
    bool torn_;
    uint64_t tailBytes_, truncateAt_, lastCommitOff_;
    uint32_t lastSeq_;
    uint32_t maxOrd_; bool anyOrd_;
    uint32_t bandCount_[16];
    uint64_t liveRecordBytes_;
    double openMs_;
    uint64_t resyncLeft_, resyncCharged_, resyncAttempts_;
    bool resyncOut_;
    int codec_;
    Codecs codecs_;
    // the open batch
    struct Pending { uint64_t rel; uint8_t type, codec; uint16_t mask; int32_t x, z; uint32_t aux, plen, crc; };
    std::vector<uint8_t> batch_;
    std::vector<Pending> batchRecs_;
    std::vector<uint8_t> scratch_, scratch2_, payloadBuf_;
};

// ---- the streaming converter ------------------------------------------------------------------
class EdenEmodConverter {
public:
    enum Err {
        OK = 0,
        E_LEGACY,          // version field outside 1..1000: a 1.x file (the engine's own upgrade path)
        E_NEWER,           // version > 6
        E_V6,              // version 6 over columns that are not fixed-stride (saved by a newer Eden): not readable here
        E_DIR_OFFSET,      // directory_offset < 192, or past the end of the stream
        E_SHORT,           // fewer than 192 bytes
        E_LAYOUT,          // creature block would start inside the header
        E_DIRECTORY_SIZE,  // directory region over 256 MiB (a garbage header; not a world)
        E_IO,              // spill / output write failed (disk full lands here)
        E_CAP,             // the temp-bytes cap was exceeded (S.5's 500 MB ceiling)
        E_VERIFY,          // the written file did not read back as the source (a bug: report it)
        E_STATE,           // feed() after finish()/failure
    };
    struct Options {
        int codec;                 // C_ZSTD (the live default), C_ZLIB, C_NONE
        int64_t createdUnix;       // FileHeader.created_unix and PROVENANCE.source_mtime
        std::string sourceName;    // PROVENANCE's file name (UTF-8, no path)
        uint64_t maxTempBytes;     // spill + output cap; 0 = none
        // S.5e: a 64z source becomes a 256z `.emod` (bands 0-3 verbatim, 4-15 air; header version
        // < 5 -> 5, a v3 header getting the loader's v3 -> v4 fields first; creature block padded
        // with empty slots to 400; PROVENANCE flag 256). Policy, not format: off, the output is
        // emod.py's byte for byte. A 256z source is unaffected either way.
        bool upgradeTo256z;
        Options() : codec(C_ZSTD), createdUnix(0), maxTempBytes(0), upgradeTo256z(false) {}
    };
    struct Stats {
        uint64_t bytesIn, spillBytes, outBytes, columns, copied, rebuilt, slots;
        uint64_t peakHeldBytes;    // slot buffer + directory + slot index + decode cache (no zstd ctx)
        uint32_t creatureSlots, trailerBytes, flags;
        int bandsIn, bandsOut;     // the source's height and the `.emod`'s (S.5e: 4 -> 16 when upgraded)
        bool palette;              // K.1-4: a BPL1 gave the world a BLOCK_PALETTE (+ flags bit 0)
        uint32_t paletteEntries;   // its entries, `emod:unknown_<id>` reservations included
        // X.5: where the conversion's own time went, in ms (steady_clock; feed() side then finish()).
        double msSpillEncode;      // feed: band split + codec (zstd) of each 2 MB source slot
        double msSpillWrite;       // feed: fwrite of the encoded slot to the spill file
        double msBuild;            // finish: slot read-back + decode + re-encode + .converting writes (all of it up to the fsync)
        double msSync;             // finish: fsync of .converting
        double msVerify;           // finish: the re-open + read-back-every-column check
        double msRename;           // finish: replace_file onto the final name
    };

    EdenEmodConverter();
    ~EdenEmodConverter();
    // `outPath` is the final `.emod`; temps are `outPath`.spill and `outPath`.converting.
    bool begin(const char* outPath, const Options& opt);
    bool feed(const void* data, size_t n);
    // Parses the directory, writes `.converting`, re-reads and compares every column, fsyncs,
    // renames to `outPath`, deletes the spill. On failure every temp is deleted.
    bool finish();
    void abort();
    Err err() const { return err_; }
    const std::string& error() const { return error_; }
    const Stats& stats() const { return st_; }

private:
    struct Slot { uint64_t spillOff; uint32_t stored, len, crc; uint16_t mask; uint8_t codec; };
    bool fail(Err e, const std::string& msg);
    bool spillSlot();
    bool slotRaw(uint64_t k, const uint8_t** raw, uint32_t* len);
    bool readSource(uint64_t o, uint64_t n, std::vector<uint8_t>& out);
    void hold();

    Options opt_;
    std::string out_, spillPath_, convPath_;
    FILE* spill_;
    Err err_;
    std::string error_;
    bool begun_, done_;
    uint8_t hdr_[EDEN_HEADER];
    uint32_t hdrFill_;
    int bands_;
    uint64_t col_, dirOff_, pos_;
    std::vector<uint8_t> slot_, dir_;
    std::vector<Slot> slots_;
    std::vector<uint8_t> payload_, enc_;
    // two-entry decoded-slot cache for finish()
    uint64_t cacheK_[2]; std::vector<uint8_t> cache_[2]; int cacheNext_;
    Codecs codecs_;
    Stats st_;
};

}  // namespace emod

#endif
