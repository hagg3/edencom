#!/usr/bin/env python3
"""emod.py -- reference reader/writer for the `.emod` world container (WORKING/ROADMAP.md Stage S, row S.1).

The normative spec is docs/emod-file-format.md; where this file and the spec disagree, the spec wins
and this file has a bug. Independent of engine code on purpose: it is what S.3's EdenWorldStore is
checked against, so it must not share that code's mistakes.

Parsing of `.eden` mirrors FileManager::readDirectory / deriveColumnSpans exactly (last row wins for a
duplicate key, interior gate-failing rows dropped, the contiguous gate-failing run at the end kept
verbatim as the sign trailer up to 1 MiB, creature slots derived from the gap, short spans derived
from the next-higher offset and zero-filled). Needs `pip install zstandard` (pinned 0.25.0, which
bundles libzstd 1.5.7 -- the version S.0(c) measured and S.2 vendors); zlib is stdlib.

  python3 emod.py convert   WORLD.eden [-o OUT.emod] [--codec zstd|zlib|none] [--epoch N]
  python3 emod.py convert --stream WORLD.eden|WORLD.eden.gz|- [-o OUT.emod] [--name SRC.eden] [--epoch N] [--chunk B]
                                                          forward-only (S.3): the reference for the engine's
                                                          EdenEmodConverter; byte-identical to `convert`
  python3 emod.py bake-horizon Eden.eden [-o media/horizon/eden-4.png]
  python3 emod.py verify-horizon Eden.eden media/horizon/eden-4.png
  python3 emod.py bake-default Eden.eden [-o Eden.emod] [--level 19] [--epoch N]
                                                          S.6: the bundled RLE map -> Eden.emod (RLE decoded,
                                                          un-transposed to CC(x,z,y), zstd-19, file-offset order)
  python3 emod.py verify-default Eden.eden Eden.emod      S.6: every column of the .emod == an independent RLE decode
  python3 emod.py digest    WORLD.emod                    SHA-256 of the live state (what EdenWorldStore checks)
  python3 emod.py export    WORLD.emod [-o OUT.eden] [--force]   own format; a block palette goes in a BPL1 section
  python3 emod.py verify    WORLD.emod [--no-crc]          exit 0 clean, 3 clean + uncommitted tail, 1 damaged/invalid
  python3 emod.py dump      WORLD.emod [--records]
  python3 emod.py compact   WORLD.emod [--set-palette-flag] [--palette-entry ID:TYPE:PAINT:NAME ...] [--set-small-flag]
                                                          the engine's compaction (EdenWorldStore::compact), byte for
                                                          byte; --set-palette-flag is K.1's flag compaction (FileHeader
                                                          flags bit 0 + a BLOCK_PALETTE; latent bytes >= 128 reserved);
                                                          --set-small-flag is MB.1's (flags bit 1: SMALL_BLOCKS allowed)
  python3 emod.py trailer   WORLD.eden|WORLD.emod [--records] [--check] [--diff OTHER]
                                                          D.3a: the trailer's sections; --check = parse ->
                                                          serialise byte-identical; --diff = per-record and
                                                          per-column differences against another world
  python3 emod.py roundtrip WORLD.eden [--work DIR] [--keep] [--no-determinism]
  python3 emod.py measure-order WORLD.eden [--stride N]   native vs transposed band order under zstd-3
  python3 emod.py fixtures  DIR                           write the synthetic .eden fixtures
  python3 emod.py fixtures-pack DIR                       S.3's checked-in pack + expected.txt (port/tools/fixtures/emod)
  python3 emod.py selftest  [--work DIR]                  fixtures round trip + corrupt gate
  python3 emod.py corrupt-gate [--no-crc] [--work DIR]    (also spelled --corrupt-gate)

--epoch N   write N as both FileHeader.created_unix and PROVENANCE.source_mtime instead of the source's
            mtime, so the output is a pure function of the source bytes (for cross-machine fixtures).
--name      the source file name PROVENANCE records for --stream (default: the input's basename minus .gz;
            'stdin.eden' for '-'). `convert X.eden --epoch N` == `convert --stream X.eden.gz --epoch N`.
"""
import argparse, hashlib, mmap, os, random, re, struct, sys, time, types, zlib

try:
    import zstandard
except ImportError:
    zstandard = None

# ------------------------------------------------------------------ .eden constants
EDEN_HEADER = 192
BAND = 8192                      # 4096 type bytes + 4096 paint bytes, CC(x,z,y) order
DIR_ROW = 16                     # ColumnIndex {i32 x, i32 z, u64 chunk_offset}
ENT = 60                         # EntityData
MAX_SLOTS = 400                  # MAX_CREATURES_SAVED_MAX
TRAILER_MAX = 1 << 20            # DIR_TRAILER_MAX
SPILL_BANDS = 16                 # StreamConverter's fixed spill grid (S.3b)
SPILL_GRID = SPILL_BANDS * BAND

# ------------------------------------------------------------------ .emod constants
MAGIC = b'EMODWLD\0'
FMT_VERSION = 1
FILE_HEADER = 64
TAG = b'EmR1'
REC_HEADER = 32
MAX_PAYLOAD = 16 << 20
T_COLUMN, T_WORLD_HEADER, T_CREATURES, T_SIGN_TRAILER, T_PROVENANCE, T_SUMMARY, T_COMMIT, T_INDEX = range(1, 9)
T_GENERATOR = 9                  # H.4: Classic generator settings (docs/emod-file-format.md "GENERATOR")
T_BLOCK_PALETTE = 10             # K.1-2: the world's block palette (docs/emod-file-format.md "BLOCK_PALETTE")
T_SKY_CLOCK = 11                 # DN.2: the day/night clock (docs/emod-file-format.md "SKY_CLOCK")
T_WEATHER = 12                   # AT.1b: the weather state (docs/emod-file-format.md "WEATHER")
T_MOD_DATA = 13                  # K.6-5: per-pack saved script data, eden.store (docs/emod-file-format.md "MOD_DATA")
T_LIGHTING = 14                  # LM.2: the lamp light mode (docs/emod-file-format.md "LIGHTING")
T_SMALL_BLOCKS = 16              # MB.1: a column's small-block hosts, keyed (x, z) (docs/emod-file-format.md "SMALL_BLOCKS");
                                 # 16, not 15: 15 stays the fixtures' example of a reserved type
T_PLACES = 17                    # BLD.8: the player's saved places (docs/emod-file-format.md "PLACES")
TYPE_NAMES = {1: 'COLUMN', 2: 'WORLD_HEADER', 3: 'CREATURES', 4: 'SIGN_TRAILER', 5: 'PROVENANCE',
              6: 'SUMMARY', 7: 'COMMIT', 8: 'INDEX', 9: 'GENERATOR', 10: 'BLOCK_PALETTE', 11: 'SKY_CLOCK',
              12: 'WEATHER', 13: 'MOD_DATA', 14: 'LIGHTING', 16: 'SMALL_BLOCKS', 17: 'PLACES'}
GENERATOR_LEN = 28
SKY_CLOCK_LEN = 16
WEATHER_LEN = 32
LIGHTING_LEN = 8
MOD_DATA_VERSION = 1
MOD_DATA_ID = 24
MOD_DATA_MAX_PACKS = 64
MOD_DATA_ENTRY_MAX = 64 << 10
MOD_DATA_MAX = 1 << 20           # decoded, the whole record
PLACES_VERSION = 1
PLACES_ENTRY = '<fffffB3s48s'     # x, y (feet), z, yaw, pitch, kind, 0, name (72 B)
PLACES_MAX = 64
RAW_TYPES = (2, 9, 10, 11, 12, 14)   # WORLD_HEADER, GENERATOR, BLOCK_PALETTE, SKY_CLOCK, WEATHER, LIGHTING: codec 0 by spec
# K.1-2: FileHeader.flags bit 0 -- type bytes 128-255 are defined by the live BLOCK_PALETTE. MB.1: bit 1 -- a type
# byte 80 is a small-block host whose cells are in its column's live SMALL_BLOCKS. Any other bit is still "written by a
# newer build".
FH_FLAG_BLOCK_PALETTE = 1
FH_FLAG_SMALL_BLOCKS = 2
SMALL_VERSION = 1
SMALL_HOST_TYPE = 80             # TYPE_CUSTOM; the host voxel's paint is 0
SMALL_MAX_HOSTS = 4096           # per column record
SMALL_MAX_PER_CHUNK = 256        # per 16^3 chunk
SMALL_RAW_MAX = 64               # a payload up to this many bytes is stored codec 0, a larger one compressed
SMALL_DECODED_MAX = 4 + SMALL_MAX_HOSTS * (4 + 2 * 64)   # 540,676
PALETTE_VERSION = 1
PALETTE_ENTRY = 68               # u8 id, u8 fallback_type, u8 fallback_paint, u8 flags, char name[64]
PALETTE_MAX = 128
PALETTE_UNKNOWN_FALLBACK = 2     # TYPE_STONE: the fallback of an `emod:unknown_<id>` reservation (D13)
PALETTE_PAINT_MAX = 54
GEN_MIRROR_MAGIC = b'EMG1'       # the .eden mirror in WorldFileHeader.reserved[] (@152, 36 of its 40 B)
GEN_MIRROR_OFF = 152
C_NONE, C_ZSTD, C_ZLIB = 0, 1, 2
CODEC_NAMES = {0: 'none', 1: 'zstd', 2: 'zlib'}
FH_FMT = '<8sHHIQ36sI'           # 64 B
RH28_FMT = '<4sBBHiiIII'         # first 28 B of a record header; crc32 follows
COMMIT_FMT = '<IIIIQ'            # seq, count, crc_of_crcs, reserved, prev_commit_offset (24 B)
SUMMARY_FMT = '<IIHHI'           # live_columns, next_ord, band_or, reserved, reserved (16 B)
# QA.4 (A3-03): the most a record of each type may declare it decodes to (RecordHeader aux; a COLUMN's
# is popcount(mask) x BAND). Larger = "does not decode" (damage), checked before decoding. Mirrors
# Classes/EdenWorldStore.h record_decoded_max() and docs/emod-file-format.md "Reading"; others MAX_PAYLOAD.
DECODED_MAX = {T_COLUMN: 16 * BAND, T_WORLD_HEADER: EDEN_HEADER, T_CREATURES: MAX_SLOTS * ENT,
               T_SIGN_TRAILER: TRAILER_MAX, T_SUMMARY: 16, T_COMMIT: 24, T_GENERATOR: GENERATOR_LEN,
               T_BLOCK_PALETTE: 8 + PALETTE_MAX * PALETTE_ENTRY, T_SKY_CLOCK: SKY_CLOCK_LEN, T_WEATHER: WEATHER_LEN,
               T_MOD_DATA: MOD_DATA_MAX, T_LIGHTING: LIGHTING_LEN, T_SMALL_BLOCKS: SMALL_DECODED_MAX,
               T_PLACES: 8 + PLACES_MAX * 72}

# PROVENANCE flags: each names one reason an export cannot be byte-identical to the source.
PF_NONCANONICAL_LAYOUT = 1       # columns not packed from offset 192 at full stride, or dead bytes
PF_SHORT_SPANS = 2
PF_DROPPED_ROWS = 4              # interior gate-failing directory rows (the engine drops them too)
PF_DUPLICATE_KEYS = 8
PF_DUPLICATE_OFFSETS = 16
PF_PARTIAL_DIR_ROW = 32          # directory region not a multiple of 16 bytes
PF_CREATURE_GAP_INVALID = 64
PF_TRAILER_DROPPED = 128         # gate-failing tail over 1 MiB (the engine drops it too)
PF_UPGRADED_256Z = 256           # S.5e: the engine promoted a 64z source to 256z (emod.py never sets it)
PF_NAMES = {1: 'non-canonical layout / dead bytes', 2: 'short spans', 4: 'dropped interior rows',
            8: 'duplicate keys', 16: 'duplicate offsets', 32: 'partial directory row',
            64: 'creature gap invalid', 128: 'sign trailer over 1 MiB dropped',
            256: 'upgraded 64z -> 256z at conversion'}


def die(msg, code=1):
    print('emod.py: ' + msg, file=sys.stderr)
    sys.exit(code)


def need_zstd():
    if zstandard is None:
        die('python zstandard is not installed (pip install zstandard==0.25.0)')


def crc32(*parts):
    c = 0
    for p in parts:
        c = zlib.crc32(p, c)
    return c & 0xffffffff


def popcount(m):
    return bin(m).count('1')


def pad8(n):
    return (-n) % 8


# ================================================================== .eden reader
def detect_bands(version, dir_off, offsets):
    """S.3b: a .eden's height (4 or 16 bands) from the FILE -- the header `version` is not a height
    marker (the 2026 game stamps v2 on some 256z worlds). VuencEdit's rule
    (`detect_chunk_size_by_creature_gap`): version >= 5 -> 16; otherwise the stride (131,072 first,
    then 32,768) for which dir_off - (highest live offset + stride) is 0 or a whole number of 60-byte
    slots <= 24,000; when neither is, the smallest gap between distinct live offsets (>= 131,072 ->
    16); fewer than two columns -> 4. `offsets` are the live rows' offsets. The engine's twin is
    emod::eden_detect_bands (EdenWorldStore.cpp)."""
    if version >= 5:
        return 16
    if not offsets:
        return 4
    mo = max(offsets)
    for bands in (16, 4):
        gap = dir_off - (mo + bands * BAND)
        if gap >= 0 and gap % ENT == 0 and gap <= ENT * MAX_SLOTS:
            return bands
    s = sorted(set(offsets))
    gaps = [b - a for a, b in zip(s, s[1:])]
    return 16 if gaps and min(gaps) >= 16 * BAND else 4


class Layout:
    """The engine's reading of a .eden from its 192-byte header, its total size and its directory
    region (`directory_offset`..EOF): live columns, spans, creature slots, trailer, PROVENANCE facts.
    Shared by the random-access reader (Eden) and the forward-only StreamConverter, so the two
    cannot drift: it never touches the column region."""

    def __init__(self, path, h, size, raw):
        self.path, self.header, self.size = path, h, size
        self.version = struct.unpack_from('<i', h, 92)[0]
        self.dir_off = struct.unpack_from('<Q', h, 32)[0]
        self.flags = 0
        self.notes = []
        nrows = len(raw) // DIR_ROW
        self.dir_rows = nrows
        if len(raw) % DIR_ROW:
            self.flags |= PF_PARTIAL_DIR_ROW
            self.notes.append('%d stray bytes after the last whole directory row' % (len(raw) % DIR_ROW))
        live = {}                                   # key -> (x, z, off, row index)
        pending = []
        dropped = dups = 0
        for i in range(nrows):
            x, z, o = struct.unpack_from('<iiQ', raw, i * DIR_ROW)
            if 0 <= x < 32768 and 0 <= z < 32768 and ((x << 15) + z) != 0:
                dropped += len(pending)
                pending = []
                k = (x, z)
                if k in live:
                    dups += 1
                live[k] = (x, z, o, i)
            else:
                pending.append(raw[i * DIR_ROW:(i + 1) * DIR_ROW])
        self.trailer = b''.join(pending)
        if len(self.trailer) > TRAILER_MAX:
            self.flags |= PF_TRAILER_DROPPED
            self.notes.append('%d B of trailing unaddressable rows exceed 1 MiB: dropped, as the engine does' % len(self.trailer))
            self.trailer = b''
        if dropped:
            self.flags |= PF_DROPPED_ROWS
            self.notes.append('%d interior gate-failing directory rows dropped' % dropped)
        if dups:
            self.flags |= PF_DUPLICATE_KEYS
            self.notes.append('%d duplicate directory keys (last row wins)' % dups)
        ents = sorted(live.values(), key=lambda e: e[3])
        self.dir_order = [(e[0], e[1]) for e in ents]
        offsets = sorted(e[2] for e in ents)
        if len(set(offsets)) != len(offsets):
            self.flags |= PF_DUPLICATE_OFFSETS
            self.notes.append('%d directory rows share an offset' % (len(offsets) - len(set(offsets))))
        n = len(offsets)
        self.bands = detect_bands(self.version, self.dir_off, offsets)
        self.col = self.bands * BAND
        default_slots = 400 if self.bands == 16 else 200
        slots = default_slots
        if n:
            last_end = offsets[-1] + self.col
            gap = self.dir_off - last_end if self.dir_off >= last_end else None
            if gap is not None and gap % ENT == 0 and gap // ENT <= MAX_SLOTS:
                slots = gap // ENT
            else:
                self.flags |= PF_CREATURE_GAP_INVALID
                self.notes.append('creature gap is not a whole number of slots: assumed %d, as the engine does' % slots)
        self.slots = slots
        self.block_end = self.dir_off - ENT * slots
        if self.block_end < EDEN_HEADER:
            die('%s: creature block (%d slots) would start inside the header' % (path, slots))
        # spans: a port of deriveColumnSpans' assignSpan (binary search, then next offset)
        self.cols = []                               # (x, z, off, span) in ord order
        short = []
        for x, z, o, _ in ents:
            lo, hi, at = 0, n - 1, -1
            while lo <= hi:
                mid = (lo + hi) // 2
                if offsets[mid] == o:
                    at = mid
                    break
                if offsets[mid] < o:
                    lo = mid + 1
                else:
                    hi = mid - 1
            span = self.col
            if at >= 0:
                nxt = offsets[at + 1] if at + 1 < n else self.block_end
                if nxt > o and nxt - o < self.col:
                    span = nxt - o
            if span < self.col:
                short.append((x, z, span))
            self.cols.append((x, z, o, span))
        self.cols.sort(key=lambda c: c[2])           # ord = rank by file offset (stable on ties)
        self.short = short
        if short:
            self.flags |= PF_SHORT_SPANS
            self.notes.append('%d short column spans (zero-filled, exported at full stride)' % len(short))
        canon = [EDEN_HEADER + i * self.col for i in range(n)]
        referenced = sum(min(c[3], max(0, self.size - c[2])) for c in self.cols)
        self.dead_bytes = max(0, (self.block_end - EDEN_HEADER) - referenced)
        if offsets != canon or self.dir_off != EDEN_HEADER + n * self.col + ENT * slots:
            self.flags |= PF_NONCANONICAL_LAYOUT
            self.notes.append('columns are not packed from offset 192 at full stride (%d dead bytes)' % self.dead_bytes)
        if not shape_ok(self.bands, self.version, slots):
            self.notes.append('version %d with %d creature slots: exported as version %d with %d' % (
                self.version, slots, 5 if self.bands == 16 else self.version, 400 if self.bands == 16 else 200))
        hs = hashlib.sha256()
        hs.update(h)
        hs.update(raw)
        self.source_hash = hs.digest()

    def fixed_stride(self):
        """EdenWorldStore.cpp fixed_stride: do fewer than half of the columns miss the fixed stride?"""
        o = sorted(set(c[2] for c in self.cols))
        if not o:
            return True
        misses = sum((b - a) % self.col != 0 for a, b in zip(o, o[1:]))
        gap = self.dir_off - o[-1] - self.col
        misses += gap < 0 or gap % ENT != 0 or gap // ENT > MAX_SLOTS
        return misses * 2 < len(o)

    def identical_expected(self):
        return self.flags == 0 and shape_ok(self.bands, self.version, self.slots)


V6_MSG = ('this world was saved by a newer version of Eden that Emod '
          "does not open. Share it from Eden instead.")


def check_eden_header(path, h, size=None):
    """The header checks both readers make before trusting directory_offset."""
    if len(h) != EDEN_HEADER:
        die('%s: shorter than a 192-byte header' % path)
    version = struct.unpack_from('<i', h, 92)[0]
    if not (1 <= version <= 1000):
        die('%s: legacy 1.x file (version field %d) -- open it in the game once to convert it' % (path, version))
    if version > 6:
        die('%s: version %d is newer than any known .eden (the engine refuses > 6 too)' % (path, version))
    dir_off = struct.unpack_from('<Q', h, 32)[0]
    if dir_off < EDEN_HEADER or (size is not None and dir_off > size):
        die('%s: directory offset %d outside the file' % (path, dir_off))
    return version, dir_off


class Eden(Layout):
    """A parsed .eden, with the engine's view of every column (see the module docstring)."""

    def __init__(self, path):
        self.f = open(path, 'rb')
        size = os.fstat(self.f.fileno()).st_size
        self.mtime = int(os.stat(path).st_mtime)
        h = self.f.read(EDEN_HEADER)
        _, dir_off = check_eden_header(path, h, size)
        self.f.seek(dir_off)
        Layout.__init__(self, path, h, size, self.f.read(size - dir_off))
        if self.version == 6 and not self.fixed_stride():
            die('%s: %s' % (path, V6_MSG))
        self.f.seek(self.block_end)
        self.creatures = self.f.read(ENT * self.slots)
        if len(self.creatures) != ENT * self.slots:
            die('%s: creature block runs past EOF' % path)

    def column(self, c):
        """The engine's view of one column: `span` bytes from the record, zero-filled to full stride."""
        x, z, o, span = c
        self.f.seek(o)
        b = self.f.read(span)
        return b + bytes(self.col - len(b))


def split_bands(col, bands):
    """(band_mask, payload): a band is stored iff any of its 8,192 bytes is non-zero (types OR paint)."""
    mask = 0
    parts = []
    for b in range(bands):
        seg = col[b * BAND:(b + 1) * BAND]
        if seg.count(0) != BAND:
            mask |= 1 << b
            parts.append(seg)
    return mask, b''.join(parts)


def join_bands(mask, payload, bands):
    out = bytearray(bands * BAND)
    p = 0
    for b in range(bands):
        if mask >> b & 1:
            out[b * BAND:(b + 1) * BAND] = payload[p:p + BAND]
            p += BAND
    return bytes(out)


# ================================================================== .emod writer
class Writer:
    """Appends one batch. The caller positions `f` at the batch start (an 8-aligned offset)."""

    def __init__(self, f, seq, prev_commit_off, codec=C_ZSTD, level=3):
        self.f, self.seq, self.prev = f, seq, prev_commit_off
        self.codec, self.level = codec, level
        self.crcs = []
        if codec == C_ZSTD:
            need_zstd()
            self.zc = zstandard.ZstdCompressor(level=level, write_checksum=True, write_content_size=True,
                                               write_dict_id=False)

    def encode(self, data, compress):
        if not data or not compress or self.codec == C_NONE:
            return C_NONE, data
        if self.codec == C_ZSTD:
            return C_ZSTD, self.zc.compress(data)
        return C_ZLIB, zlib.compress(data, 6)

    def _emit(self, rtype, codec, data, mask, x, z, aux):
        if len(data) > MAX_PAYLOAD:
            die('record payload %d B exceeds the 16 MiB limit' % len(data))
        off = self.f.tell()
        assert off % 8 == 0
        h28 = struct.pack(RH28_FMT, TAG, rtype, codec, mask, x, z, aux, len(data), self.seq)
        c = crc32(h28, data)
        self.f.write(h28 + struct.pack('<I', c) + data + bytes(pad8(REC_HEADER + len(data))))
        return off, c

    def rec(self, rtype, payload, mask=0, x=0, z=0, aux=None, compress=True):
        codec, data = self.encode(payload, compress)
        off, c = self._emit(rtype, codec, data, mask, x, z, len(payload) if aux is None else aux)
        self.crcs.append(c)
        return off

    def rec_encoded(self, rtype, codec, data, mask, x, z, aux):
        off, c = self._emit(rtype, codec, data, mask, x, z, aux)
        self.crcs.append(c)
        return off

    def commit(self):
        p = struct.pack(COMMIT_FMT, self.seq, len(self.crcs),
                        crc32(b''.join(struct.pack('<I', c) for c in self.crcs)), 0, self.prev)
        off, _ = self._emit(T_COMMIT, C_NONE, p, 0, 0, 0, len(p))
        return off


def file_header(bands, created, flags=0):
    body = struct.pack('<8sHHIQ36s', MAGIC, FMT_VERSION, bands, flags, created, bytes(36))
    return body + struct.pack('<I', crc32(body))


def summary_payload(live_cols, next_ord, band_or):
    return struct.pack(SUMMARY_FMT, live_cols, next_ord, band_or, 0, 0)


# ================================================================== SMALL_BLOCKS (MB.1)
# docs/emod-file-format.md "SMALL_BLOCKS"; EdenWorldStore.cpp small_blocks_parse / small_cells_problem, the same messages.
# An entry is (pos, n, cells): pos = lx << 12 | lz << 8 | y, n 2 or 4, cells = n^3 types then n^3 paints, index
# (cx * n + cz) * n + cy (y fastest, like CC).
def small_blocks_payload(entries):
    out = struct.pack('<HH', SMALL_VERSION, len(entries))
    for pos, n, cells in sorted(entries):
        out += struct.pack('<HBB', pos, n, 0) + bytes(cells)
    return out


def parse_small_blocks(p, bands):
    """(entries, None), or ([], the first broken rule) -- a reader treats such a record as one that does not decode."""
    n = len(p)
    if n < 4:
        return [], 'SMALL_BLOCKS is %d B, shorter than its 4-byte head' % n
    ver, count = struct.unpack_from('<HH', p, 0)
    if ver != SMALL_VERSION:
        return [], 'SMALL_BLOCKS version %d (this reader knows %d)' % (ver, SMALL_VERSION)
    if count > SMALL_MAX_HOSTS:
        return [], 'SMALL_BLOCKS count %d > %d' % (count, SMALL_MAX_HOSTS)
    per_chunk = [0] * 16
    o, last, out = 4, 0, []
    for i in range(count):
        if n - o < 4:
            return [], 'SMALL_BLOCKS entry %d: the record ends inside its head' % i
        pos, k, fl = struct.unpack_from('<HBB', p, o)
        if i and pos <= last:
            return [], 'SMALL_BLOCKS entry %d: pos %d not after %d (ascending, distinct)' % (i, pos, last)
        if k not in (2, 4):
            return [], 'SMALL_BLOCKS entry %d: n %d is neither 2 nor 4' % (i, k)
        if fl:
            return [], 'SMALL_BLOCKS entry %d: flags %d (must be 0)' % (i, fl)
        if (pos & 255) >= bands * 16:
            return [], 'SMALL_BLOCKS entry %d: y %d is above a %d-band world' % (i, pos & 255, bands)
        per_chunk[(pos & 255) >> 4] += 1
        if per_chunk[(pos & 255) >> 4] > SMALL_MAX_PER_CHUNK:
            return [], 'SMALL_BLOCKS entry %d: over %d hosts in the chunk at y %d' % (i, SMALL_MAX_PER_CHUNK, (pos & 255) & ~15)
        cells = 2 * k * k * k
        if n - o - 4 < cells:
            return [], 'SMALL_BLOCKS entry %d: its cells run past the record' % i
        out.append((pos, k, bytes(p[o + 4:o + 4 + cells])))
        o += 4 + cells
        last = pos
    if o != n:
        return [], 'SMALL_BLOCKS has %d trailing byte(s) after entry %d' % (n - o, count)
    return out, None


# D9, stock ids: the plain cubes and grasses (not TNT, fireworks, block TNT, vines, algae, objects, lamps, ramps, sides,
# liquids or 80); any byte >= 128 too, whose meaning only the pack knows. EdenWorldStore.cpp small_cell_type_ok.
SMALL_CELL_TYPES = frozenset(list(range(1, 9)) + list(range(10, 20)) + [21, 56, 57, 58, 74] + list(range(112, 127)))


def small_cells_problem(n, cells):
    """S5 for one entry: (problem or '', non-canonical warning or '')."""
    m = n * n * n
    if len(cells) != 2 * m:
        return '%d cell bytes, not %d' % (len(cells), 2 * m), ''
    ty, pa = cells[:m], cells[m:]
    for i in range(m):
        if ty[i] and ty[i] < 128 and ty[i] not in SMALL_CELL_TYPES:
            return 'cell %d has type %d, which a small block cannot hold' % (i, ty[i]), ''
        if pa[i] > PALETTE_PAINT_MAX:
            return 'cell %d has paint %d (over %d)' % (i, pa[i], PALETTE_PAINT_MAX), ''
    if not any(ty):
        return 'every cell is air', ''
    if all(ty[i] == ty[0] and pa[i] == pa[0] for i in range(m)):
        return '', 'every cell is the same (a full block, not a host)'
    if n == 4:
        def base(c):
            cx, cz, cy = c >> 4, (c >> 2) & 3, c & 3
            return ((cx & ~1) * 4 + (cz & ~1)) * 4 + (cy & ~1)
        if all(ty[c] == ty[base(c)] and pa[c] == pa[base(c)] for c in range(64)):
            return '', 'a 1/4 host that could be stored as 1/2'
    return '', ''


def small_pairing_errors(x, z, data, mask, bands, ents):
    """S4: every entry's voxel in the column (`data` = its stored bands) is 80 paint 0, and every 80 has an entry."""
    errs = []
    slot, k = {}, 0
    for b in range(bands):
        if mask >> b & 1:
            slot[b] = k
            k += 1
    at = set()
    for pos, n, cells in ents:
        at.add(pos)
        lx, lz, y = pos >> 12, (pos >> 8) & 15, pos & 255
        i = lx * 256 + lz * 16 + (y & 15)
        sb = slot.get(y >> 4)
        t, pt = (0, 0) if sb is None else (data[sb * BAND + i], data[sb * BAND + 4096 + i])
        if t != SMALL_HOST_TYPE or pt:
            errs.append('SMALL_BLOCKS (%d,%d) host (%d,%d,%d): its voxel is type %d paint %d, not 80 paint 0'
                        % (x, z, lx, lz, y, t, pt))
    for b, sb in sorted(slot.items()):
        plane = data[sb * BAND:sb * BAND + 4096]
        i = plane.find(SMALL_HOST_TYPE)
        while i != -1:
            lx, lz, y = i >> 8, (i >> 4) & 15, b * 16 + (i & 15)
            if (lx << 12 | lz << 8 | y) not in at:
                errs.append('COLUMN (%d,%d): type 80 at (%d,%d,%d) has no SMALL_BLOCKS entry' % (x, z, lx, lz, y))
            i = plane.find(SMALL_HOST_TYPE, i + 1)
    return errs


def small_hosts(cells_by_pos):
    """Sugar for fixtures and tests: {(lx, lz, y): (n, types, paints)} -> entries."""
    return [((lx << 12) | (lz << 8) | y, n, bytes(t) + bytes(p)) for (lx, lz, y), (n, t, p) in cells_by_pos.items()]


# ================================================================== BLOCK_PALETTE (K.1-2)
# docs/emod-file-format.md "BLOCK_PALETTE"; plan WORKING/block-registry-plan-2026-10-31.md §3 (D8, D13-D16).
PALETTE_NAME_RE = re.compile(rb'[a-z0-9_]{1,24}:[a-z0-9_/]{1,48}')
PALETTE_BAD_FALLBACKS = set(range(66, 71)) | set(range(75, 80)) | {80}   # door/portal halves, TYPE_CUSTOM


MOD_DATA_ID_RE = re.compile(rb'[a-z0-9_]{1,24}')


def mod_data_payload(entries):
    """K.6-5: [(pack id, bytes)] in any order -> the MOD_DATA record's bytes, ascending id (Classes/EdenWorldStore.cpp
    mod_data_build). The entries' bytes are opaque here (the scripting runtime's encoding)."""
    es = sorted(entries, key=lambda e: e[0])
    out = struct.pack('<II', MOD_DATA_VERSION, len(es))
    for pid, data in es:
        if isinstance(pid, str):
            pid = pid.encode('ascii')
        out += struct.pack('<24sI', pid, len(data)) + data
    return out


def parse_mod_data(p):
    """K.6-5 (EdenWorldStore.cpp mod_data_parse): -> ([(id, bytes)], None), or (None, the first broken rule).
    A reader ignores a record that breaks any rule, whole; the messages are the engine's, word for word."""
    n = len(p)
    if n > MOD_DATA_MAX:
        return None, 'MOD_DATA is %d B, over %d' % (n, MOD_DATA_MAX)
    if n < 8:
        return None, 'MOD_DATA is %d B, shorter than its 8-byte head' % n
    version, count = struct.unpack_from('<II', p, 0)
    if version != MOD_DATA_VERSION:
        return None, 'MOD_DATA version %d (this reader knows %d)' % (version, MOD_DATA_VERSION)
    if count > MOD_DATA_MAX_PACKS:
        return None, 'MOD_DATA count %d > %d' % (count, MOD_DATA_MAX_PACKS)
    o, out, last = 8, [], None
    for i in range(count):
        if n - o < MOD_DATA_ID + 4:
            return None, 'MOD_DATA entry %d: the record ends inside its head' % i
        raw = bytes(p[o:o + MOD_DATA_ID])
        pid = raw.split(b'\0', 1)[0]
        if any(raw[len(pid):]):
            return None, 'MOD_DATA entry %d: id not NUL-padded' % i
        name = pid.decode('latin-1')
        if MOD_DATA_ID_RE.fullmatch(pid) is None:
            return None, "MOD_DATA entry %d: id '%s' breaks [a-z0-9_]{1,24}" % (i, name)
        if last is not None and not last < pid:
            return None, "MOD_DATA entry %d: id '%s' not after '%s' (ascending, distinct)" % (i, name, last.decode('latin-1'))
        dl = struct.unpack_from('<I', p, o + MOD_DATA_ID)[0]
        if dl > MOD_DATA_ENTRY_MAX:
            return None, "MOD_DATA entry %d ('%s'): %d B > %d" % (i, name, dl, MOD_DATA_ENTRY_MAX)
        o += MOD_DATA_ID + 4
        if n - o < dl:
            return None, "MOD_DATA entry %d ('%s'): %d B run past the record" % (i, name, dl)
        out.append((name, bytes(p[o:o + dl])))
        o += dl
        last = pid
    if o != n:
        return None, 'MOD_DATA has %d trailing byte(s) after entry %d' % (n - o, count)
    return out, None


def places_payload(entries):
    """BLD.8: [(name, x, y, z, yaw, pitch, kind)] -> the PLACES record's bytes, in that order (EdenWorldStore.cpp places_build)."""
    return struct.pack('<II', PLACES_VERSION, len(entries)) + b''.join(
        struct.pack(PLACES_ENTRY, x, y, z, yaw, pitch, kind, b'', name if isinstance(name, bytes) else name.encode('utf-8'))
        for name, x, y, z, yaw, pitch, kind in entries)


def parse_places(p):
    """BLD.8 (EdenWorldStore.cpp places_parse): -> ([(name, x, y, z, yaw, pitch, kind)], None), or (None, the first
    broken rule). The game ignores a record that breaks one, whole."""
    n = len(p)
    if n < 8:
        return None, 'PLACES is %d B, shorter than its 8-byte head' % n
    version, count = struct.unpack_from('<II', p, 0)
    if version != PLACES_VERSION:
        return None, 'PLACES version %d (this reader knows %d)' % (version, PLACES_VERSION)
    if count > PLACES_MAX:
        return None, 'PLACES count %d > %d' % (count, PLACES_MAX)
    if n != 8 + count * 72:
        return None, 'PLACES is %d B; count %d needs %d' % (n, count, 8 + count * 72)
    out = []
    for i in range(count):
        x, y, z, yaw, pitch, kind, zero, raw = struct.unpack_from(PLACES_ENTRY, p, 8 + i * 72)
        if not (0 <= x < 524288 and 0 <= z < 524288 and -1024 <= y <= 1024):
            return None, 'PLACES entry %d: the position is outside any world' % i
        if not (-360 <= yaw <= 360 and -90 <= pitch <= 90):
            return None, 'PLACES entry %d: the view is not two angles' % i
        if zero != bytes(3):
            return None, 'PLACES entry %d: reserved bytes are not 0' % i
        name = raw.split(b'\0')[0]
        if raw[len(name):].count(0) != len(raw) - len(name):
            return None, 'PLACES entry %d: name not NUL-padded' % i
        try:
            text = name.decode('utf-8')
        except UnicodeDecodeError:
            text = ''
        if not text or len(name) > 47 or any(c < 32 or c == 127 for c in name):
            return None, 'PLACES entry %d: the name is empty, too long or not plain UTF-8' % i
        out.append((text, x, y, z, yaw, pitch, kind))
    return out, None


def palette_name_ok(name):
    """D15: `namespace:path`, ASCII lowercase, <= 63 bytes; `eden:` names the stock ids, never a palette entry."""
    return len(name) <= 63 and PALETTE_NAME_RE.fullmatch(name) is not None and not name.startswith(b'eden:')


def palette_entry(pid, ftype, fpaint, name, flags=0):
    if isinstance(name, str):
        name = name.encode('ascii')
    return struct.pack('<BBBB64s', pid, ftype, fpaint, flags, name)


def palette_payload(entries):
    """[(id, fallback_type, fallback_paint, name)] in any order -> the record's bytes, ascending id."""
    es = sorted(entries, key=lambda e: e[0])
    return struct.pack('<II', PALETTE_VERSION, len(es)) + b''.join(palette_entry(*e) for e in es)


def parse_palette(p):
    """-> ({id: (fallback_type, fallback_paint, name, raw 68 B)}, [errors]). Entries that break a rule are
    reported and left out of the dict; the rest are still returned."""
    out, errs = {}, []
    if len(p) < 8:
        return out, ['BLOCK_PALETTE is %d B, shorter than its 8-byte head' % len(p)]
    ver, n = struct.unpack_from('<II', p, 0)
    if ver != PALETTE_VERSION:
        return out, ['BLOCK_PALETTE version %d (this reader knows %d)' % (ver, PALETTE_VERSION)]
    if n > PALETTE_MAX:
        errs.append('BLOCK_PALETTE count %d > %d' % (n, PALETTE_MAX))
    if len(p) != 8 + n * PALETTE_ENTRY:
        return out, errs + ['BLOCK_PALETTE is %d B; count %d needs %d' % (len(p), n, 8 + n * PALETTE_ENTRY)]
    names, last = set(), -1
    for i in range(n):
        raw = p[8 + i * PALETTE_ENTRY:8 + (i + 1) * PALETTE_ENTRY]
        pid, ft, fp, fl, nm = struct.unpack('<BBBB64s', raw)
        name = nm.split(b'\0', 1)[0]
        bad = []
        if pid < 128:
            bad.append('id %d < 128' % pid)
        if pid <= last:
            bad.append('id %d not ascending' % pid)
        if not 1 <= ft <= 127 or ft in PALETTE_BAD_FALLBACKS:
            bad.append('fallback type %d' % ft)
        if fp > PALETTE_PAINT_MAX:
            bad.append('fallback paint %d' % fp)
        if fl:
            bad.append('flags %#x' % fl)
        if b'\0' not in nm or nm[len(name):].count(0) != 64 - len(name):
            bad.append('name not NUL-padded')
        elif not palette_name_ok(name):
            bad.append('name %r breaks namespace:path' % name)
        if name in names:
            bad.append('name %r repeated' % name)
        names.add(name)
        last = max(last, pid)
        if bad:
            errs.append('BLOCK_PALETTE entry %d: %s' % (i, '; '.join(bad)))
        else:
            out[pid] = (ft, fp, name, raw)
    return out, errs


def palette_superset_errors(old, new):
    """D8/D16: a newer version keeps every entry of the older one, byte for byte."""
    o, _ = parse_palette(old)
    n, _ = parse_palette(new)
    return ['id %d %s' % (pid, 'dropped' if pid not in n else 'changed') for pid in sorted(o)
            if pid not in n or n[pid][3] != o[pid][3]]


def high_type_bytes(data, mask):
    """The type bytes >= 128 in a decoded COLUMN payload (each stored band: 4,096 types, then paint)."""
    ids = set()
    for i in range(popcount(mask)):
        t = data[i * BAND:i * BAND + 4096]
        if t and max(t) >= 128:
            ids.update(b for b in t if b >= 128)
    return ids


# ================================================================== BPL1 (K.1-4)
# docs/eden-file-format.md "BPL1": a trailer section like SGN1/CMB1, `BPL1 | u32 inner_len | u32 w3`, then
# `BPL1` + a BLOCK_PALETTE record's bytes. EdenWorldStore.cpp trailer_find_palette / trailer_put_palette /
# converted_palette restate these three functions.
def _walk_trailer(t):
    """The trailer model's walk without SGN1/CMB1's own checks -> (payload, [(start, end)], tail start), or None."""
    if len(t) % DIR_ROW:
        return None
    p = bytearray()
    for i in range(0, len(t), DIR_ROW):
        if t[i:i + 4] != b'\xff\xff\xff\xff':
            return None
        p += t[i + 4:i + DIR_ROW]
    secs, i = [], 0
    while i + 12 <= len(p):
        if p[i:i + 4] == b'\0\0\0\0':
            break
        end = i + 12 + struct.unpack_from('<I', p, i + 4)[0]
        if end > len(p):
            return None
        secs.append((i, end))
        i = end
    if any(p[i:]):
        return None
    return bytes(p), secs, i


def trailer_find_palette(t):
    """The record bytes of the trailer's one well-formed BPL1, else None (unwalkable, none, two, malformed)."""
    w = _walk_trailer(t) if t else None
    if w is None:
        return None
    p, secs, _ = w
    b = [(a, e) for a, e in secs if p[a:a + 4] == b'BPL1']
    if len(b) != 1 or b[0][1] - b[0][0] < 16 or p[b[0][0] + 12:b[0][0] + 16] != b'BPL1':
        return None
    return p[b[0][0] + 16:b[0][1]]


def trailer_put_palette(t, record):
    """`t` with its BPL1 replaced by one holding `record` (first BPL1's slot and w3, else appended after the
    last section) or removed (record None); every other section as it was. The zero tail is kept only when the
    sections' total size is unchanged; otherwise the payload is re-padded to a whole row. None: the trailer
    cannot be walked."""
    p, secs, tail = b'', [], 0
    if t:
        w = _walk_trailer(t)
        if w is None:
            return None
        p, secs, tail = w
    sec = None if record is None else b'BPL1' + struct.pack('<II', 4 + len(record), 0) + b'BPL1' + record
    out, placed = b'', False
    for a, e in secs:
        if p[a:a + 4] != b'BPL1':
            out += p[a:e]
        elif sec is not None and not placed:
            out += sec[:8] + p[a + 8:a + 12] + sec[12:]
            placed = True
    if sec is not None and not placed:
        out += sec
    if not out:
        return b''
    if len(out) == tail:                              # same section sizes: the tail as it was (byte-identical)
        out += p[tail:]
    out += bytes((-len(out)) % 12)
    return b''.join(TRAILER_TAG + out[i:i + 12] for i in range(0, len(out), 12))


def converted_palette(bpl1, seen=()):
    """The BLOCK_PALETTE a .eden conversion writes, or None: `bpl1` must parse clean and name no
    `emod:unknown_*` but its own id's; every type byte >= 128 in `seen` without an entry is reserved (D13)."""
    if bpl1 is None:
        return None
    es, errs = parse_palette(bpl1)
    if errs:
        return None
    for pid, e in es.items():
        if e[2].startswith(b'emod:unknown_') and e[2] != b'emod:unknown_%d' % pid:
            return None
    entries = [(pid, e[0], e[1], e[2]) for pid, e in es.items()]
    entries += [(pid, PALETTE_UNKNOWN_FALLBACK, 0, 'emod:unknown_%d' % pid) for pid in sorted(seen) if pid not in es]
    return palette_payload(entries)


def provenance_payload(e, mtime):
    name = os.path.basename(e.path).encode('utf8')
    out = [struct.pack('<IIQq32sIIQI', 1, e.flags, e.size, mtime, e.source_hash, e.version, e.dir_rows,
                       e.dead_bytes, e.slots),
           struct.pack('<I', len(name)), name,
           struct.pack('<I', len(e.short))] + [struct.pack('<iiI', x, z, s) for x, z, s in e.short]
    out.append(struct.pack('<I', len(e.dir_order)))
    out += [struct.pack('<ii', x, z) for x, z in e.dir_order]
    return b''.join(out)


def parse_provenance(p):
    (ver, flags, size, mtime, h, sver, rows, dead, slots) = struct.unpack_from('<IIQq32sIIQI', p, 0)
    o = struct.calcsize('<IIQq32sIIQI')
    nl = struct.unpack_from('<I', p, o)[0]; o += 4
    name = p[o:o + nl].decode('utf8', 'replace'); o += nl
    ns = struct.unpack_from('<I', p, o)[0]; o += 4
    short = [struct.unpack_from('<iiI', p, o + 12 * i) for i in range(ns)]; o += 12 * ns
    nd = struct.unpack_from('<I', p, o)[0]; o += 4
    order = [struct.unpack_from('<ii', p, o + 8 * i) for i in range(nd)]; o += 8 * nd
    # bytes after the three lists are another writer's counters: tolerated, kept verbatim
    return dict(version=ver, flags=flags, size=size, mtime=mtime, hash=h, source_version=sver, dir_rows=rows,
                dead_bytes=dead, slots=slots, name=name, short=short, dir_order=order)


def write_converted(out, L, creatures, created, codec, column, quiet_label=None, level=3):
    """The one conversion batch (spec "Conversion from .eden"), shared by convert and the stream
    converter. `column(ordn, c, w)` returns (mask, payload, sha256 of the engine view) for each live
    column in offset order. Writes `out`.converting, re-reads and compares, fsyncs, renames."""
    tmp = out + '.converting'
    digests = {}
    band_or = 0
    # K.1-4: a clean BPL1 in the trailer -> BLOCK_PALETTE after the COLUMNs + flags bit 0 (latent bytes reserved)
    bpl1 = trailer_find_palette(L.trailer)
    palette = converted_palette(bpl1) is not None
    seen = set()
    with open(tmp, 'wb') as f:
        f.write(file_header(L.bands, created, FH_FLAG_BLOCK_PALETTE if palette else 0))
        w = Writer(f, 1, 0, codec, level)
        hdr = bytearray(L.header)
        if struct.unpack_from('<i', hdr, 92)[0] == 6:   # a 6 stamp over fixed-stride columns is stored as 5
            struct.pack_into('<i', hdr, 92, 5)
        w.rec(T_WORLD_HEADER, bytes(hdr), compress=False)
        w.rec(T_CREATURES, creatures)
        if L.trailer:
            w.rec(T_SIGN_TRAILER, L.trailer)
        w.rec(T_PROVENANCE, provenance_payload(L, created))
        for ordn, c in enumerate(L.cols):
            mask, payload, digest = column(ordn, c, w)
            digests[(c[0], c[1])] = digest
            band_or |= mask
            if isinstance(payload, tuple):                 # (codec, stored bytes), already encoded
                w.rec_encoded(T_COLUMN, payload[0], payload[1], mask=mask, x=c[0], z=c[1], aux=ordn)
                if palette:
                    seen |= high_type_bytes(Store.decode_payload(payload[0], payload[1], popcount(mask) * BAND), mask)
            else:
                w.rec(T_COLUMN, payload, mask=mask, x=c[0], z=c[1], aux=ordn)
                if palette:
                    seen |= high_type_bytes(payload, mask)
        if palette:
            w.rec(T_BLOCK_PALETTE, converted_palette(bpl1, seen), compress=False)
        w.rec(T_SUMMARY, summary_payload(len(L.cols), len(L.cols), band_or), compress=False)
        w.commit()
        f.flush()
        os.fsync(f.fileno())
    # convert-on-open step 3: re-read every record and compare it to the source before the rename
    st = open_emod(tmp)
    if st.problems() or st.torn or st.tail_bytes:
        die('freshly written %s does not verify: %s' % (tmp, '; '.join(st.problems()) or 'torn/tail'))
    for k, r in st.columns().items():
        if hashlib.sha256(join_bands(r.mask, st.decode(r), st.bands)).digest() != digests.get(k):
            die('freshly written column %s does not decode to the source bytes' % (k,))
    if len(st.columns()) != len(digests):
        die('freshly written file has %d columns, source %d' % (len(st.columns()), len(digests)))
    st.close()
    os.replace(tmp, out)


def convert(src, out, codec=C_ZSTD, epoch=None, quiet=False):
    e = Eden(src)
    created = e.mtime if epoch is None else epoch
    t0 = time.time()

    def column(ordn, c, w):
        data = e.column(c)
        mask, payload = split_bands(data, e.bands)
        return mask, payload, hashlib.sha256(data).digest()

    write_converted(out, e, e.creatures, created, codec, column)
    if not quiet:
        print('converted %s -> %s: %d columns, %d bands, %d creature slots, trailer %d B, %.1f MB -> %.2f MB (%.1fs)' % (
            src, out, len(e.cols), e.bands, e.slots, len(e.trailer), e.size / 1048576.0, os.path.getsize(out) / 1048576.0,
            time.time() - t0))
        print('  export byte-identical to source: %s' % ('expected' if e.identical_expected() else
                                                         'NO -- ' + '; '.join(e.notes)))
    return e


# ================================================================== streaming conversion
class StreamConverter:
    """Forward-only `.eden` -> `.emod` (plan section 4 "Downloads and imports"; S.3 gate 6). The
    reference for the engine's EdenEmodConverter: same algorithm, same output, byte for byte.

    The source arrives as a byte stream and is never seeked. Directory facts (which offsets are live,
    their keys, the creature slot count, the trailer) only exist at EOF, so:
      1. the first 192 bytes are the header; it gives `directory_offset`;
      2. [192, directory_offset) is cut into SLOTS of one fixed grid, 131,072 B (16 bands), at
         192 + k*131072 -- whatever the world's height, which is only known at EOF (S.3b: the header
         `version` does not decide it). Each slot is split
         into bands and encoded exactly as a COLUMN payload would be, then appended to a SPILL file
         (`<out>.spill`) with an index entry {spill offset, mask, codec, stored length, slot length,
         sha256 of the slot}. All-zero slots spill as mask 0, i.e. nothing;
      3. [directory_offset, EOF) is the directory (and any sign trailer), held in RAM;
      4. at EOF the directory is parsed by the same Layout as `convert`. A live column on a slot
         boundary with a full-stride span inside the region IS that slot (256z only): its spilled payload is
         copied; a 64z column is a quarter of a slot and is rebuilt. Anything else (a short span, an off-grid offset, an offset past the region) is
         rebuilt byte-exactly from the spill (+ header / directory / zeros, as `Eden.column` reads
         it) and re-encoded. The creature block is read back the same way.
    RAM: one slot buffer + the directory + O(slots) index entries -- never the world. Disk: the spill
    (about the size of the .emod) + the .converting file."""

    def __init__(self, out, name, created, codec=C_ZSTD):
        self.out, self.name, self.created, self.codec = out, name, created, codec
        self.spill_path = out + '.spill'
        self.spill = open(self.spill_path, 'w+b')
        self.enc = Writer(None, 0, 0, codec)              # only its encoder is used
        self.hdr = bytearray()
        self.dir = bytearray()
        self.slot = bytearray()
        self.pos = 0                                       # source bytes consumed
        self.index = []                                    # per slot: (spill_off, mask, codec, stored, slot_len, sha)
        self.dir_off = None
        self.col = None                                    # the detected stride, set in finish()
        self.peak_held = 0
        self.cache = {}

    def feed(self, data):
        mv = memoryview(data)
        while len(mv):
            if self.dir_off is None:
                take = min(len(mv), EDEN_HEADER - len(self.hdr))
                self.hdr += mv[:take]
                mv = mv[take:]
                self.pos += take
                if len(self.hdr) == EDEN_HEADER:
                    _, self.dir_off = check_eden_header(self.name, bytes(self.hdr))
                continue
            if self.pos < self.dir_off:
                take = min(len(mv), self.dir_off - self.pos, SPILL_GRID - len(self.slot))
                self.slot += mv[:take]
                mv = mv[take:]
                self.pos += take
                if len(self.slot) == SPILL_GRID or self.pos == self.dir_off:
                    self._spill_slot()
                continue
            self.dir += mv
            self.pos += len(mv)
            mv = mv[len(mv):]
        self.peak_held = max(self.peak_held, len(self.slot) + len(self.dir))

    def _spill_slot(self):
        n = len(self.slot)
        full = bytes(self.slot) + bytes(SPILL_GRID - n)     # a partial last slot is zero-padded to split
        mask, payload = split_bands(full, SPILL_BANDS)
        codec, data = self.enc.encode(payload, True)
        off = self.spill.tell()
        self.spill.write(data)
        self.index.append((off, mask, codec, len(data), n, hashlib.sha256(bytes(self.slot)).digest()))
        self.slot = bytearray()

    def _slot_raw(self, k):
        if k in self.cache:
            return self.cache[k]
        off, mask, codec, stored, n, _ = self.index[k]
        self.spill.seek(off)
        data = self.spill.read(stored)
        payload = data if codec == C_NONE else Store.decode_payload(codec, data, popcount(mask) * BAND)
        raw = join_bands(mask, payload, SPILL_BANDS)[:n]
        if hashlib.sha256(raw).digest() != self.index[k][5]:     # else the rebuild check is self-referential
            die('%s: slot %d does not read back from the spill as fed' % (self.name, k))
        if len(self.cache) >= 2:
            self.cache.pop(next(iter(self.cache)))
        self.cache[k] = raw
        return raw

    def read_source(self, o, n):
        """Bytes [o, o+n) of the source as a file read sees them; short at EOF (like f.read)."""
        out = bytearray()
        end = min(o + n, self.pos)
        while o < end:
            if o < EDEN_HEADER:
                take = min(end, EDEN_HEADER) - o
                out += self.hdr[o:o + take]
            elif o < self.dir_off:
                k = (o - EDEN_HEADER) // SPILL_GRID
                base = EDEN_HEADER + k * SPILL_GRID
                take = min(end, self.dir_off, base + SPILL_GRID) - o
                out += self._slot_raw(k)[o - base:o - base + take]
            else:
                take = end - o
                out += self.dir[o - self.dir_off:o - self.dir_off + take]
            o += take
        return bytes(out)

    def finish(self, quiet=False):
        if self.dir_off is None:
            die('%s: shorter than a 192-byte header' % self.name)
        if self.pos < self.dir_off:
            die('%s: directory offset %d outside the file' % (self.name, self.dir_off))
        if len(self.slot):
            self._spill_slot()
        self.spill.flush()
        L = Layout(self.name, bytes(self.hdr), self.pos, bytes(self.dir))
        self.bands, self.col = L.bands, L.col
        if L.version == 6 and not L.fixed_stride():
            die('%s: %s' % (self.name, V6_MSG))
        creatures = self.read_source(L.block_end, ENT * L.slots)
        if len(creatures) != ENT * L.slots:
            die('%s: creature block runs past EOF' % self.name)
        copied = [0, 0]

        def column(ordn, c, w):
            x, z, o, span = c
            k, rem = divmod(o - EDEN_HEADER, SPILL_GRID)
            if (self.col == SPILL_GRID and o >= EDEN_HEADER and rem == 0 and span == self.col
                    and k < len(self.index) and self.index[k][4] == SPILL_GRID):
                off, mask, codec, stored, n, sha = self.index[k]
                self.spill.seek(off)
                copied[0] += 1
                return mask, (codec, self.spill.read(stored)), sha
            data = self.read_source(o, span)
            data += bytes(self.col - len(data))
            mask, payload = split_bands(data, self.bands)
            copied[1] += 1
            return mask, payload, hashlib.sha256(data).digest()

        write_converted(self.out, L, creatures, self.created, self.codec, column)
        self.spill.close()
        os.remove(self.spill_path)
        if not quiet:
            print('stream-converted %s -> %s: %d columns (%d copied from the spill, %d rebuilt), %d bands, %d creature slots, '
                  'trailer %d B, %.1f MB in, spill %.2f MB, peak held %d B + %d index entries' % (
                      self.name, self.out, len(L.cols), copied[0], copied[1], L.bands, L.slots, len(L.trailer),
                      self.pos / 1048576.0, sum(i[3] for i in self.index) / 1048576.0, self.peak_held, len(self.index)))
        return L


def gunzip_chunks(f, chunk=1 << 20):
    """Yield the bytes of `f` in pieces of at most `chunk`: inflated if it starts with the gzip magic
    (multi-member aware), else raw. Inflate output is bounded too -- a .eden is ~99% zeros, so 1 MB
    of gzip can be a gigabyte of output."""
    first = f.read(max(2, chunk))
    if first[:2] != b'\x1f\x8b':
        while first:
            yield first
            first = f.read(chunk)
        return
    d = zlib.decompressobj(16 + zlib.MAX_WBITS)
    buf = first
    first = None
    while True:
        if not buf:
            buf = f.read(chunk)
            if not buf:
                break
        out = d.decompress(buf, chunk)
        buf = d.unconsumed_tail
        if out:
            yield out
        if d.eof:
            buf = d.unused_data
            d = zlib.decompressobj(16 + zlib.MAX_WBITS)
            if not buf:
                buf = f.read(chunk)
                if not buf:
                    break
    tail = d.flush()
    if tail:
        yield tail


def convert_stream(src, out, codec=C_ZSTD, epoch=None, name=None, quiet=False, chunk=1 << 20):
    """`emod.py convert --stream`: src is a path or '-' (stdin); .eden or gzip'd .eden, read forward only."""
    t0 = time.time()
    if src == '-':
        f = sys.stdin.buffer
        mtime = int(time.time())
    else:
        f = open(src, 'rb')
        mtime = int(os.stat(src).st_mtime)
    if name is None:
        name = 'stdin.eden' if src == '-' else os.path.basename(src)
        if name.endswith('.gz'):
            name = name[:-3]
    sc = StreamConverter(out, name, mtime if epoch is None else epoch, codec)
    for piece in gunzip_chunks(f, chunk):
        sc.feed(piece)
    L = sc.finish(quiet)
    if not quiet:
        print('  %.1fs' % (time.time() - t0))
    return L


# ================================================================== .emod reader
class Rec:
    __slots__ = ('off', 'type', 'codec', 'mask', 'x', 'z', 'aux', 'plen', 'seq', 'crc', 'end', 'pad_ok')

    @property
    def poff(self):
        return self.off + REC_HEADER


RESYNC_BUDGET_BASE = 64 << 20


def resync_budget(size):
    return 4 * size + RESYNC_BUDGET_BASE


class Store:
    """Scan + commit evaluation, per docs/emod-file-format.md "Reading"."""

    def __init__(self, path, check_crc=True):
        self.path, self.check_crc = path, check_crc
        self.fobj = open(path, 'rb')
        self.size = os.fstat(self.fobj.fileno()).st_size
        self.buf = mmap.mmap(self.fobj.fileno(), 0, access=mmap.ACCESS_READ) if self.size else b''
        self.errors = []            # fatal / invalid
        self.damage = []            # media damage inside committed data (sets the damaged flag)
        self.warnings = []
        self.recs, self.spans, self.commits = [], [], []
        self.history = {}           # key -> [Rec,...] applied, in file order
        self.torn = False
        self.tail_bytes = 0
        self.truncate_at = FILE_HEADER
        self.last_commit = None
        self.last_seq = 0
        self.flags = 0
        self.resync_left = self.resync_charged = self.resync_attempts = 0
        self.resync_out = False
        self.fh_ok = self._file_header()
        if self.fh_ok:
            self._scan()
            self._evaluate()

    def close(self):
        if self.size:
            self.buf.close()
        self.fobj.close()

    # -- file header
    def _file_header(self):
        if self.size < FILE_HEADER:
            self.errors.append('file shorter than the 64-byte file header')
            return False
        magic, ver, bands, flags, created, res, c = struct.unpack_from(FH_FMT, self.buf, 0)
        self.bands, self.created, self.fmt_version, self.flags = bands, created, ver, flags
        if magic != MAGIC:
            self.errors.append('bad magic %r' % magic)
            return False
        if self.check_crc and crc32(self.buf[0:60]) != c:
            self.errors.append('file header CRC mismatch')
            return False
        if ver != FMT_VERSION:
            self.errors.append('fmt_version %d (this reader knows %d)' % (ver, FMT_VERSION))
            return False
        if bands not in (4, 16):
            self.errors.append('bands %d is neither 4 nor 16' % bands)
            return False
        if (flags & ~(FH_FLAG_BLOCK_PALETTE | FH_FLAG_SMALL_BLOCKS)) or res.count(0) != len(res):   # K.1-2 bit 0, MB.1 bit 1
            self.errors.append('non-zero flags/reserved in the file header (written by a newer build)')
            return False
        return True

    # -- framing
    def _frame(self, p, resync=False):
        b, n = self.buf, self.size
        if p + REC_HEADER > n or b[p:p + 4] != TAG:
            return None
        tag, t, codec, mask, x, z, aux, plen, seq = struct.unpack_from(RH28_FMT, b, p)
        if plen > MAX_PAYLOAD:
            return None
        end = p + REC_HEADER + plen + pad8(REC_HEADER + plen)
        if end > n:
            return None
        if resync:                                   # QA.13: charged before the CRC; see _scan
            charge = REC_HEADER + plen
            if charge > self.resync_left:
                self.resync_out = True
                return None
            self.resync_left -= charge
            self.resync_charged += charge
            self.resync_attempts += 1
        c = struct.unpack_from('<I', b, p + 28)[0]
        if self.check_crc and crc32(b[p:p + 28], b[p + REC_HEADER:p + REC_HEADER + plen]) != c:
            return None
        r = Rec()
        r.off, r.type, r.codec, r.mask, r.x, r.z, r.aux, r.plen, r.seq, r.crc, r.end = p, t, codec, mask, x, z, aux, plen, seq, c, end
        r.pad_ok = b[p + REC_HEADER + plen:end].count(0) == end - (p + REC_HEADER + plen)
        return r

    def _scan(self):
        # QA.13 (spec "Reading" rule 2): resync candidates share a budget of 4 x file size + 64 MiB, each
        # charged 32 + payload_len once it would be CRC'd. The first that does not fit ends the scan:
        # [p, EOF) is one damaged span, and that is damage. Byte for byte EdenWorldStore::scan.
        self.resync_left = resync_budget(self.size)
        p = FILE_HEADER
        while p < self.size:
            r = self._frame(p)
            if r:
                self.recs.append(r)
                p = r.end
                continue
            q = self.buf.find(TAG, p + 1)
            while q != -1 and not (q % 8 == 0 and (self._frame(q, True) or self.resync_out)):
                q = self.buf.find(TAG, q + 1)
            if self.resync_out:
                self.damage.append('resync budget spent at @%d: [%d, %d) is one damaged span' % (q, p, self.size))
                q = -1
            if q == -1:
                q = self.size
            self.spans.append((p, q))
            p = q

    # -- commits
    def _commit_fields(self, r):
        if r.type != T_COMMIT or r.codec != C_NONE or r.plen != 24 or r.aux != 24 or r.mask or r.x or r.z:
            return None
        f = struct.unpack_from(COMMIT_FMT, self.buf, r.poff)
        if f[0] != r.seq or f[3] != 0:
            return None
        return f

    def _evaluate(self):
        commits = [(r, self._commit_fields(r)) for r in self.recs]
        commits = [(r, f) for r, f in commits if f]
        self.commits = commits
        prev, prev_end, prev_seq = None, FILE_HEADER, None
        for k, (c, (seq, count, crcc, _, prev_off)) in enumerate(commits):
            last = k == len(commits) - 1
            rng = [r for r in self.recs if prev_end <= r.off < c.off]
            spans = [s for s in self.spans if prev_end <= s[0] < c.off]
            batch = [r for r in rng if r.seq == seq]
            orph = [r for r in rng if r.seq != seq]
            # prev_commit_offset must name the previous intact commit -- or point inside this range,
            # which means the commit it names was destroyed (reported below as orphans/spans).
            prev_ok = prev_off == (prev.off if prev else 0) or (prev_end <= prev_off < c.off and (orph or spans))
            ok = (len(batch) == count and prev_ok and
                  (not self.check_crc or crc32(b''.join(struct.pack('<I', r.crc) for r in batch)) == crcc))
            gap = prev_seq is not None and seq != prev_seq + 1
            early = [r for r in orph if r.seq < seq]
            if orph or (spans and ok) or gap:
                self.damage.append('batch seq %d (commit @%d): %d orphan records, %d damaged spans%s' % (
                    seq, c.off, len(orph), len(spans), ', seq gap after %s' % prev_seq if gap else ''))
            if ok or not last:
                if not ok:
                    self.damage.append('batch seq %d (commit @%d) fails its commit check; applying its %d intact records' % (
                        seq, c.off, len(batch)))
                apply = sorted(early + batch, key=lambda r: r.off)
                self.truncate_at = c.end
                self.last_commit, self.last_seq = c, seq
            else:
                self.torn = True
                apply = early
                self.truncate_at = max([r.end for r in early] + [prev_end])
                self.warnings.append('last batch seq %d (commit @%d) is torn: %d of %d records present -- rolled back' % (
                    seq, c.off, len(batch), count))
            for r in apply:
                self.history.setdefault(self.key(r), []).append(r)
            prev, prev_end, prev_seq = c, c.end, seq
        end = commits[-1][0].end if commits else FILE_HEADER
        self.tail_bytes = self.size - end
        if not commits:
            self.errors.append('no committed batch')
        for r in self.recs:
            if not r.pad_ok and r.off < end:
                self.damage.append('non-zero padding after record @%d' % r.off)

    @staticmethod
    def key(r):
        if r.type == T_COLUMN:
            return ('C', r.x, r.z)
        return ('S', r.x, r.z) if r.type == T_SMALL_BLOCKS else ('T', r.type)

    # -- live view
    def live(self, rtype):
        h = self.history.get(('T', rtype))
        return h[-1] if h else None

    def columns(self):
        return {(k[1], k[2]): h[-1] for k, h in self.history.items() if k[0] == 'C'}

    def small_all(self):
        """MB.1: the newest applied SMALL_BLOCKS of each key, flagged or not (verify's S1 needs the stray ones)."""
        return {(k[1], k[2]): h[-1] for k, h in self.history.items() if k[0] == 'S'}

    def small(self):
        """The live SMALL_BLOCKS: none without FileHeader flags bit 1 (the reader ignores a stray type-16 record)."""
        return self.small_all() if self.flags & FH_FLAG_SMALL_BLOCKS else {}

    def decode_small(self, key):
        """EdenWorldStore::decodeSmall: (rec, entries, back) of the newest version that decodes AND parses."""
        h = self.history.get(('S',) + key, [])
        for i in range(len(h) - 1, -1, -1):
            try:
                ents, why = parse_small_blocks(self.decode(h[i]), self.bands)
            except Exception:
                continue
            if why is None:
                return h[i], ents, len(h) - 1 - i
        return None, [], len(h)

    def decode(self, r):
        p = bytes(self.buf[r.poff:r.poff + r.plen])
        if r.type == T_COLUMN:
            exp = popcount(r.mask) * BAND
        else:
            exp = r.aux
        if exp > DECODED_MAX.get(r.type, MAX_PAYLOAD):
            raise ValueError('%s declares %d decoded bytes, over its ceiling %d'
                             % (TYPE_NAMES.get(r.type, 'type %d' % r.type), exp, DECODED_MAX.get(r.type, MAX_PAYLOAD)))
        return Store.decode_payload(r.codec, p, exp)

    @staticmethod
    def decode_payload(codec, p, exp):
        if codec == C_NONE:
            if len(p) != exp:
                raise ValueError('raw payload is %d B, expected %d' % (len(p), exp))
            return p
        if exp == 0:
            raise ValueError('compressed record with an empty decoded size')
        if codec == C_ZSTD:
            need_zstd()
            fp = zstandard.get_frame_parameters(p)
            if not fp.has_checksum:
                raise ValueError('zstd frame without a content checksum')
            if fp.content_size != exp:
                raise ValueError('zstd frame content size %s, expected %d' % (fp.content_size, exp))
            d = zstandard.ZstdDecompressor().decompressobj()
            out = d.decompress(p)
            if not d.eof or d.unused_data or len(out) != exp:
                raise ValueError('zstd payload is not exactly one %d-byte frame' % exp)
            return out
        if codec == C_ZLIB:
            d = zlib.decompressobj()
            out = d.decompress(p, exp + 1)
            if not d.eof or d.unused_data or d.unconsumed_tail or len(out) != exp:
                raise ValueError('zlib payload is not exactly one %d-byte stream' % exp)
            return out
        raise ValueError('reserved codec %d' % codec)

    def decode_live(self, key):
        """Newest decodable committed version of `key` (the spec's damaged-record fallback)."""
        h = self.history.get(key, [])
        for i in range(len(h) - 1, -1, -1):
            try:
                return h[i], self.decode(h[i]), len(h) - 1 - i
            except Exception:
                continue
        return None, None, len(h)

    def problems(self):
        return self.errors + self.damage

    # -- full semantic check (verify)
    def verify(self):
        errs = []
        if not self.fh_ok or not self.commits:
            return self.problems()
        for r in self.recs:
            if r.type not in TYPE_NAMES and r.off < self.truncate_at:
                errs.append('record @%d has reserved type %d' % (r.off, r.type))
        wh = self.live(T_WORLD_HEADER)
        if not wh:
            errs.append('no WORLD_HEADER')
        else:
            try:
                h = self.decode(wh)
                if len(h) != EDEN_HEADER:
                    errs.append('WORLD_HEADER is %d B' % len(h))
                else:
                    v = struct.unpack_from('<i', h, 92)[0]
                    if not (1 <= v <= 6) or (v >= 5 and self.bands != 16):   # S.3b: v5/6 => 16, never <=>
                        errs.append('WORLD_HEADER version %d does not match bands=%d' % (v, self.bands))
            except Exception as ex:
                errs.append('WORLD_HEADER @%d: %s' % (wh.off, ex))
            if wh.codec != C_NONE:
                errs.append('WORLD_HEADER must be codec 0')
        cr = self.live(T_CREATURES)
        if not cr:
            errs.append('no CREATURES')
        elif cr.aux % ENT or cr.aux // ENT > MAX_SLOTS:
            errs.append('CREATURES raw length %d is not 0..400 slots of 60 B' % cr.aux)
        st = self.live(T_SIGN_TRAILER)
        if st and (st.aux % DIR_ROW or st.aux > TRAILER_MAX):
            errs.append('SIGN_TRAILER raw length %d is not a multiple of 16 up to 1 MiB' % st.aux)
        gr = self.live(T_GENERATOR)
        if gr and gr.aux != GENERATOR_LEN:
            errs.append('GENERATOR raw length %d is not %d' % (gr.aux, GENERATOR_LEN))
        sk = self.live(T_SKY_CLOCK)
        if sk and sk.aux != SKY_CLOCK_LEN:
            errs.append('SKY_CLOCK raw length %d is not %d' % (sk.aux, SKY_CLOCK_LEN))
        if sk and sk.codec != C_NONE:
            errs.append('SKY_CLOCK must be codec 0')
        we = self.live(T_WEATHER)
        if we and we.aux != WEATHER_LEN:
            errs.append('WEATHER raw length %d is not %d' % (we.aux, WEATHER_LEN))
        if we and we.codec != C_NONE:
            errs.append('WEATHER must be codec 0')
        li = self.live(T_LIGHTING)
        if li and li.aux != LIGHTING_LEN:
            errs.append('LIGHTING raw length %d is not %d' % (li.aux, LIGHTING_LEN))
        if li and li.codec != C_NONE:
            errs.append('LIGHTING must be codec 0')
        md = self.live(T_MOD_DATA)
        if md:                                        # K.6-5: the framing (the game ignores a record that breaks it)
            try:
                _, why = parse_mod_data(self.decode(md))
                if why:
                    errs.append(why + ' (the game ignores this MOD_DATA)')
            except Exception:
                pass                                  # reported by the decode loop below
        pl = self.live(T_PLACES)
        if pl:                                        # BLD.8: likewise
            try:
                _, why = parse_places(self.decode(pl))
                if why:
                    errs.append(why + ' (the game ignores this PLACES)')
            except Exception:
                pass
        bp = self.live(T_BLOCK_PALETTE)
        flagged = bool(self.flags & FH_FLAG_BLOCK_PALETTE)
        palette = None
        if flagged and not bp:
            errs.append('FileHeader flags bit 0 is set but there is no BLOCK_PALETTE')
        if bp and not flagged:
            errs.append('BLOCK_PALETTE @%d in a file without FileHeader flags bit 0' % bp.off)
        if bp:
            if bp.codec != C_NONE:
                errs.append('BLOCK_PALETTE must be codec 0')
            try:
                palette, perrs = parse_palette(self.decode(bp))
                errs.extend(perrs)
            except Exception:
                pass                                  # reported by the decode loop below
            vs = self.history.get(('T', T_BLOCK_PALETTE), [])
            for a, b in zip(vs, vs[1:]):              # D8/D16: every version a superset of the one before
                try:
                    lost = palette_superset_errors(self.decode(a), self.decode(b))
                except Exception:
                    continue
                if lost:
                    errs.append('BLOCK_PALETTE @%d is not a superset of @%d: %s' % (b.off, a.off, ', '.join(lost)))
        for t in (T_CREATURES, T_SIGN_TRAILER, T_PROVENANCE, T_SUMMARY, T_GENERATOR, T_BLOCK_PALETTE, T_SKY_CLOCK, T_WEATHER,
                  T_MOD_DATA, T_LIGHTING, T_PLACES):
            r = self.live(t)
            if r:
                if r.mask or r.x or r.z:
                    errs.append('%s @%d: band_mask/x/z must be 0' % (TYPE_NAMES[t], r.off))
                k, data, back = self.decode_live(('T', t))
                if data is None:
                    errs.append('%s @%d does not decode' % (TYPE_NAMES[t], r.off))
                elif back:
                    errs.append('%s @%d does not decode; %d versions back does' % (TYPE_NAMES[t], r.off, back))
        pr = self.live(T_PROVENANCE)
        if pr:
            try:
                parse_provenance(self.decode(pr))
            except Exception as ex:
                errs.append('PROVENANCE: %s' % ex)
        cols = self.columns()
        # MB.1: SMALL_BLOCKS. S1: none in a file without bit 1. Then per live key (ascending): S3 (decodes and parses;
        # band_mask 0), S2 (hosts need a live COLUMN), S5 (cells); S4 pairs the entries with the column below.
        small_flagged = bool(self.flags & FH_FLAG_SMALL_BLOCKS)
        hosts = {}
        for (x, z), r in sorted(self.small_all().items()):
            if not small_flagged:
                errs.append('SMALL_BLOCKS (%d,%d) @%d in a file without FileHeader flags bit 1' % (x, z, r.off))
                continue
            if r.mask:
                errs.append('SMALL_BLOCKS (%d,%d): band_mask must be 0' % (x, z))
            why = ''
            try:
                _, pw = parse_small_blocks(self.decode(r), self.bands)
                if pw:
                    why = 'does not parse: ' + pw
            except Exception:
                why = 'does not decode'
            used, ents, back = self.decode_small((x, z))
            if used is None:
                errs.append('SMALL_BLOCKS (%d,%d) %s and has no earlier version' % (x, z, why))
            elif back:
                errs.append('SMALL_BLOCKS (%d,%d) %s; fell back %d version(s)' % (x, z, why, back))
            if ents and (x, z) not in cols:
                errs.append('SMALL_BLOCKS (%d,%d) has hosts but no live COLUMN' % (x, z))
            for pos, n, cells in ents:
                prob, warn = small_cells_problem(n, cells)
                at = (pos >> 12, (pos >> 8) & 15, pos & 255)
                if prob:
                    errs.append('SMALL_BLOCKS (%d,%d) host (%d,%d,%d): %s' % ((x, z) + at + (prob,)))
                elif warn:
                    self.warnings.append('SMALL_BLOCKS (%d,%d) host (%d,%d,%d): %s (non-canonical)' % ((x, z) + at + (warn,)))
            hosts[(x, z)] = ents
        ords = {}
        band_or = 0
        high = set()
        for (x, z), r in cols.items():
            if not (0 <= x < 32768 and 0 <= z < 32768) or ((x << 15) + z) == 0:
                errs.append('COLUMN @%d has an unaddressable key (%d,%d)' % (r.off, x, z))
            if r.mask >> self.bands:
                errs.append('COLUMN (%d,%d) @%d sets band bits >= %d' % (x, z, r.off, self.bands))
            if r.mask == 0 and (r.codec != C_NONE or r.plen):
                errs.append('COLUMN (%d,%d) @%d: empty mask needs codec 0 and no payload' % (x, z, r.off))
            if r.aux in ords:
                errs.append('COLUMN (%d,%d) and %s share ord %d' % (x, z, ords[r.aux], r.aux))
            ords[r.aux] = (x, z)
            band_or |= r.mask
            k, data, back = self.decode_live(('C', x, z))
            if data is None:
                errs.append('COLUMN (%d,%d) @%d does not decode and has no earlier version' % (x, z, r.off))
            elif back:
                errs.append('COLUMN (%d,%d) @%d does not decode; fell back %d version(s)' % (x, z, r.off, back))
            else:
                for i, b in enumerate(b for b in range(self.bands) if r.mask >> b & 1):
                    if data[i * BAND:(i + 1) * BAND].count(0) == BAND:
                        self.warnings.append('COLUMN (%d,%d): band %d stored but all zero (non-canonical)' % (x, z, b))
                high |= high_type_bytes(data, r.mask)
                if small_flagged:
                    errs.extend(small_pairing_errors(x, z, data, r.mask, self.bands, hosts.get((x, z), [])))
        # K.1-2: placeholders are legal (a mod that is not installed), so these are warnings, not damage
        if high and not flagged:
            self.warnings.append('type byte(s) >= 128 in a file without the palette flag: %s' % sorted(high))
        elif high and palette is not None and high - set(palette):
            self.warnings.append('type byte(s) with no BLOCK_PALETTE entry (drawn as the missing block): %s'
                                 % sorted(high - set(palette)))
        sm = self.live(T_SUMMARY)
        if cols and not sm:
            errs.append('no SUMMARY')
        elif sm:
            try:
                lc, no, bo, r1, r2 = struct.unpack(SUMMARY_FMT, self.decode(sm))
                want = (len(cols), (max(ords) + 1) if ords else 0, band_or)
                if (lc, no, bo) != want or r1 or r2:
                    errs.append('SUMMARY (live=%d next_ord=%d band_or=%#x) != live state %s' % (lc, no, bo, want))
            except Exception as ex:
                errs.append('SUMMARY: %s' % ex)
        return self.problems() + errs


def open_emod(path, check_crc=True):
    return Store(path, check_crc)


# ================================================================== export
def drop_hosts(colbytes, bands):
    """MB.2 (D2): every `.eden` output writes air (type 0, paint 0) at each type byte 80 (a small-block host, or a
    stray 80 in an unflagged world) and changes no other byte. EdenExporter::transform's rule, byte for byte."""
    if SMALL_HOST_TYPE not in colbytes:
        return colbytes
    b = bytearray(colbytes)
    for band in range(bands):
        o = band * BAND
        i = b.find(SMALL_HOST_TYPE, o, o + 4096)
        while i >= 0:
            b[i] = 0
            b[i + 4096] = 0
            i = b.find(SMALL_HOST_TYPE, i + 1, o + 4096)
    return bytes(b)


def shape_ok(bands, version, slots):
    """A (version, slot count) every Eden reads back as written; eden_shape() gives any other world one."""
    return (version == 5 and slots == 400) if bands == 16 else (version < 3 or slots == 200)


EMPTY_SLOT = bytes(28) + b'\xff\xff\xff\xff' + bytes(ENT - 32)      # type -1


def eden_shape(bands, version, creatures):
    """(version, creature block) an exported .eden carries. Eden finds the block by the version alone: >= 3 means
    exactly 400 slots (200 at 64z) right before the directory, read there and written back there on save. So a 256z
    file is always version 5 with 400 slots, and a 64z one of version >= 3 has 200 (EdenExporter::begin)."""
    if bands == 16:
        version = 5
    elif version < 3:
        return version, creatures
    want = 400 if bands == 16 else 200
    slots = [creatures[i:i + ENT] for i in range(0, len(creatures), ENT)]
    out = slots[:want] + [EMPTY_SLOT] * (want - len(slots))
    live = lambda s: s[28:32] != b'\xff\xff\xff\xff'
    free = [i for i, s in enumerate(out) if not live(s)]
    for s in slots[want:]:
        if live(s) and free:
            out[free.pop()] = s
    return version, b''.join(out)


def export(src, out, force=False, quiet=False):
    st = open_emod(src)
    probs = st.verify()
    if probs and not force:
        die('%s does not verify (use --force to export what decodes):\n  %s' % (src, '\n  '.join(probs)))
    _, hdr, _ = st.decode_live(('T', T_WORLD_HEADER))
    _, creatures, _ = st.decode_live(('T', T_CREATURES))
    trailer = b''
    if st.live(T_SIGN_TRAILER):
        _, trailer, _ = st.decode_live(('T', T_SIGN_TRAILER))
    order = None
    if st.live(T_PROVENANCE):
        _, pv, _ = st.decode_live(('T', T_PROVENANCE))
        order = parse_provenance(pv)['dir_order']
    if hdr is None or creatures is None:
        die('%s: WORLD_HEADER/CREATURES unreadable' % src)
    if st.flags & FH_FLAG_BLOCK_PALETTE:
        # K.1-4: the raw bytes plus a BPL1 trailer section from the live BLOCK_PALETTE (EdenExporter's OWN target)
        bp = st.live(T_BLOCK_PALETTE)
        rec = st.decode(bp) if bp else None
        if rec is None or parse_palette(rec)[1]:
            die('%s: the block palette does not decode, so an own-format export cannot carry it' % src)
        trailer = trailer_put_palette(trailer, rec)
        if trailer is None:
            die('%s: the sign trailer cannot be read, so the block palette cannot go in it' % src)
    cols = sorted(st.columns().items(), key=lambda kv: kv[1].aux)
    col = st.bands * BAND
    n = len(cols)
    hdr = bytearray(hdr)
    version, creatures = eden_shape(st.bands, struct.unpack_from('<i', hdr, 92)[0], creatures)
    struct.pack_into('<i', hdr, 92, version)
    dir_off = EDEN_HEADER + n * col + len(creatures)
    total = dir_off + n * DIR_ROW + len(trailer)
    hdr[32:40] = struct.pack('<Q', dir_off)
    if st.live(T_GENERATOR):          # H.4: carried in reserved[] so a re-import keeps the settings
        _, gen, _ = st.decode_live(('T', T_GENERATOR))
        if gen is not None and len(gen) == GENERATOR_LEN:
            hdr[GEN_MIRROR_OFF:EDEN_HEADER] = generator_mirror(gen) + bytes(EDEN_HEADER - GEN_MIRROR_OFF - 36)
    slot = {k: EDEN_HEADER + i * col for i, (k, _) in enumerate(cols)}
    rows = []
    seen = set()
    for k in (order or []):
        k = tuple(k)
        if k in slot and k not in seen:
            rows.append(k); seen.add(k)
    rows += [k for k, _ in cols if k not in seen]
    tmp = out + '.exporting'
    with open(tmp, 'wb') as f:
        f.write(hdr)
        for k, r in cols:
            rr, data, _ = st.decode_live(('C',) + k)          # --force: newest decodable version, else air
            f.write(drop_hosts(join_bands(rr.mask, data, st.bands), st.bands) if data is not None else bytes(col))
        f.write(creatures)
        f.write(b''.join(struct.pack('<iiQ', x, z, slot[(x, z)]) for x, z in rows))
        f.write(trailer)
        f.flush()
        os.fsync(f.fileno())
    if os.path.getsize(tmp) != total:
        die('export wrote %d B, pre-flight said %d' % (os.path.getsize(tmp), total))
    os.replace(tmp, out)
    st.close()
    if not quiet:
        print('exported %s -> %s: %d columns, %d B (pre-flight %d B)' % (src, out, n, total, total))
    return total


# ================================================================== logical comparison
def logical(path):
    """The engine-visible content of a .eden: header minus directory_offset, creatures (both in the shape an export
    gives them), trailer, columns."""
    e = Eden(path)
    h = bytearray(e.header)
    h[32:40] = bytes(8)
    version, creatures = eden_shape(e.bands, e.version, e.creatures)
    struct.pack_into('<i', h, 92, version)
    cols = {}
    for c in e.cols:
        cols[(c[0], c[1])] = hashlib.sha256(e.column(c)).digest()
    return dict(header=bytes(h), creatures=creatures, trailer=e.trailer, cols=cols), e


def files_equal(a, b):
    if os.path.getsize(a) != os.path.getsize(b):
        return False
    with open(a, 'rb') as fa, open(b, 'rb') as fb:
        while True:
            x, y = fa.read(8 << 20), fb.read(8 << 20)
            if x != y:
                return False
            if not x:
                return True


def roundtrip(src, work, keep=False, determinism=True, epoch=None):
    os.makedirs(work, exist_ok=True)
    stem = os.path.join(work, os.path.basename(src).replace(' ', '_'))
    m1, m2, back = stem + '.emod', stem + '.2.emod', stem + '.export.eden'
    t0 = time.time()
    e = convert(src, m1, epoch=epoch)
    st = open_emod(m1)
    probs = st.verify()
    st.close()
    if probs:
        print('  VERIFY FAILED: ' + '; '.join(probs))
        return False
    export(m1, back)
    ident = files_equal(src, back)
    x = Eden(back)
    ok = shape_ok(x.bands, x.version, x.slots) and x.bands == e.bands
    if not ok:
        print('  export is version %d with %d creature slots at %d bands: Eden would misread it' % (x.version, x.slots, x.bands))
    if e.identical_expected():
        print('  .eden -> .emod -> .eden byte-identical: %s' % ('YES' if ident else 'NO (expected yes)'))
        ok &= ident
    else:
        a, _ = logical(src)
        b, _ = logical(back)
        same = a == b
        print('  byte-identical: %s (not expected: %s); logically identical: %s' % (
            'yes' if ident else 'no', '; '.join(e.notes), 'YES' if same else 'NO'))
        if e.short:
            print('  short spans: ' + ', '.join('(%d,%d)=%d B' % s for s in e.short))
        ok &= same
    if determinism:
        convert(src, m2, epoch=epoch, quiet=True)
        same = files_equal(m1, m2)
        print('  second conversion byte-identical: %s' % ('YES' if same else 'NO'))
        ok &= same
    if not keep:
        for p in (m1, m2, back):
            if os.path.exists(p):
                os.remove(p)
    print('  roundtrip %s (%.1fs)' % ('PASS' if ok else 'FAIL', time.time() - t0))
    return ok


# ================================================================== native vs transposed order
def transpose_plane(p):
    """CC(x,z,y) -> CC(y,z,x) for one 4096-byte plane (the bundled RLE map's order)."""
    out = bytearray(4096)
    for y in range(16):
        for z in range(16):
            s = z * 16 + y
            out[y * 256 + z * 16:y * 256 + z * 16 + 16] = p[s::256][:16]
    return bytes(out)


def measure_order(src, stride=1):
    need_zstd()
    e = Eden(src)
    zc = zstandard.ZstdCompressor(level=3, write_checksum=True, write_content_size=True, write_dict_id=False)
    nat = tr = n = 0
    for i in range(0, len(e.cols), max(1, stride)):
        mask, payload = split_bands(e.column(e.cols[i]), e.bands)
        if not payload:
            continue
        t = b''.join(transpose_plane(payload[o:o + 4096]) for o in range(0, len(payload), 4096))
        nat += len(zc.compress(payload))
        tr += len(zc.compress(t))
        n += 1
    print('%s: %d non-empty columns (stride %d) at zstd-3: native CC(x,z,y) %d B (%.0f B/col), transposed CC(y,z,x) %d B (%.0f B/col): '
          'transposed is %+.1f%% vs native' % (src, n, stride, nat, nat / max(1, n), tr, tr / max(1, n), 100.0 * (tr - nat) / max(1, nat)))
    return nat, tr


# ================================================================== dump
GEN_SCALES = {4: '1x', 6: '1.5x', 8: '2x', 12: '3x', 16: '4x'}
GEN_HILLS = ['Plains', 'Rolling', 'Classic', 'Rugged', 'Wild']
GEN_CAVES = ['Off', '2011', 'Deep']
GEN_TREES = ['None', 'Sparse', 'Classic', 'Dense']


def generator_text(g):
    """The GENERATOR record (TerrainGenerator.h ClassicGen; generator-plan.md §4.1), for `dump`."""
    if len(g) != GENERATOR_LEN:
        return '%d B (not %d): unreadable' % (len(g), GENERATOR_LEN)
    gen, rev, seed = struct.unpack_from('<HHI', g, 0)
    sc, hi, cv, tr, fl, cl, sz, pf, fg = g[8:17]
    if gen != 1 or rev != 1 or any(g[17:]):
        return 'generator %d revision %d (unknown to this tool: the engine fills void)' % (gen, rev)
    pick = lambda names, i: names[i] if i < len(names) else '?%d' % i
    return ('Classic r1 seed=%d scale=%s hilliness=%s caves=%s%s trees=%s flowers=%d clouds=%d size=%s profile=%s' % (
        seed, GEN_SCALES.get(sc, '?%d' % sc), pick(GEN_HILLS, hi), pick(GEN_CAVES, cv),
        ' (detected)' if fg & 1 else '', pick(GEN_TREES, tr), fl, cl, 'extended' if sz == 0 else '2880 square',
        'legacy' if pf else 'new'))


def sky_clock_text(k):
    """The SKY_CLOCK record (Classes/SkyCycle.cpp SkyCycle::decode), for `dump`."""
    if len(k) != SKY_CLOCK_LEN:
        return '%d B (not %d): unreadable (the engine starts at t 0.30)' % (len(k), SKY_CLOCK_LEN)
    t = struct.unpack_from('<f', k, 0)[0]
    if not (0.0 <= t < 1.0):
        return 't=%r out of [0,1): ignored (the engine starts at t 0.30)' % t
    hm = int(round(t * 24 * 60)) % (24 * 60)
    return 't=%.4f (%02d:%02d)%s' % (t, hm // 60, hm % 60, ' locked' if k[4] & 1 else '')


WEATHER_KINDS = ('clear', 'overcast', 'rain', 'storm')


def weather_text(w):
    """The WEATHER record (Classes/Weather.cpp Weather::decode), for `dump`."""
    if len(w) != WEATHER_LEN:
        return '%d B (not %d): unreadable (the engine starts clear)' % (len(w), WEATHER_LEN)
    kind, flags = w[0], w[1]
    i, secs, spells, rng = struct.unpack_from('<ffIQ', w, 4)
    if kind >= len(WEATHER_KINDS) or not (0.0 <= i <= 1.0) or not (0.0 < secs < 3.0e38):
        return 'kind=%d intensity=%r seconds_left=%r: invalid, ignored (the engine starts clear)' % (kind, i, secs)
    fl = [n for b, n in ((1, 'locked'), (2, 'snow')) if flags & b]
    return '%s intensity=%.3f seconds_left=%.1f spells=%d rng=%#018x%s' % (
        WEATHER_KINDS[kind], i, secs, spells, rng, (' ' + ' '.join(fl)) if fl else '')


LIGHTING_MODES = {0: 'legacy', 1: 'new dawn'}


def lighting_text(l):
    """The LIGHTING record (Lighting.cpp light_recordDecode), for `dump`."""
    if len(l) != LIGHTING_LEN:
        return '%d B (not %d): unreadable (the engine draws Legacy)' % (len(l), LIGHTING_LEN)
    ver, mode, origin, det = struct.unpack_from('<HBBB', l, 0)
    if ver != 1:
        return 'version %d (this reader knows 1): ignored (the engine draws Legacy)' % ver
    return '%s%s %s detector=%d' % (LIGHTING_MODES.get(mode, 'mode %d' % mode),
                                    '' if mode in LIGHTING_MODES else ' (drawn as legacy)',
                                    'chosen' if origin else 'auto-detected', det)


def generator_mirror(g):
    """The 36 B `.eden` mirror of a GENERATOR record: "EMG1" + record + CRC-32 of those 32 B."""
    b = GEN_MIRROR_MAGIC + bytes(g)
    return b + struct.pack('<I', zlib.crc32(b) & 0xffffffff)


def dump(path, records=False):
    st = open_emod(path)
    print('%s: %d B' % (path, st.size))
    if st.size >= FILE_HEADER:
        print('file header: fmt_version=%d bands=%d created_unix=%d flags=%#x%s' % (
            st.fmt_version, st.bands, st.created, st.flags,
            ''.join(t for b, t in ((FH_FLAG_BLOCK_PALETTE, ' (block palette)'), (FH_FLAG_SMALL_BLOCKS, ' (small blocks)'))
                    if st.flags & b)))
    if records:
        for r in st.recs:
            print('  @%-10d %-12s codec=%-4s mask=%#06x x=%-5d z=%-5d aux=%-7d len=%-7d seq=%d' % (
                r.off, TYPE_NAMES.get(r.type, '?%d' % r.type), CODEC_NAMES.get(r.codec, '?'), r.mask, r.x, r.z, r.aux,
                r.plen, r.seq))
    for s in st.spans:
        print('  damaged/unframeable bytes [%d, %d)' % s)
    print('records: %d framed, %d commits, last seq %d, tail %d B, torn=%s' % (
        len(st.recs), len(st.commits), st.last_seq, st.tail_bytes, st.torn))
    cols = st.columns()
    print('live: %d columns' % len(cols))
    wh = st.live(T_WORLD_HEADER)
    if wh:
        h = st.decode(wh)
        print('world: name=%r version=%d seed=%d' % (h[40:90].split(b'\0')[0].decode('utf8', 'replace'),
                                                     struct.unpack_from('<i', h, 92)[0], struct.unpack_from('<i', h, 0)[0]))
    cr = st.live(T_CREATURES)
    if cr:
        print('creatures: %d slots' % (cr.aux // ENT))
    tr = st.live(T_SIGN_TRAILER)
    print('sign trailer: %d B' % (tr.aux if tr else 0))
    pr = st.live(T_PROVENANCE)
    if pr:
        p = parse_provenance(st.decode(pr))
        print('provenance: %s, %d B, version %d, mtime %d, flags %#x (%s), %d short spans, %d directory rows' % (
            p['name'], p['size'], p['source_version'], p['mtime'], p['flags'],
            ', '.join(v for b, v in PF_NAMES.items() if p['flags'] & b) or 'byte-identical export', len(p['short']),
            len(p['dir_order'])))
    gr = st.live(T_GENERATOR)
    if gr:
        print('generator: ' + generator_text(st.decode(gr)))
    sk = st.live(T_SKY_CLOCK)
    if sk:
        print('sky clock: ' + sky_clock_text(st.decode(sk)))
    we = st.live(T_WEATHER)
    if we:
        print('weather: ' + weather_text(st.decode(we)))
    li = st.live(T_LIGHTING)
    if li:
        print('lamp light: ' + lighting_text(st.decode(li)))
    md = st.live(T_MOD_DATA)
    if md:
        ents, why = parse_mod_data(st.decode(md))
        print('mod data: ' + (why + ' (ignored by the game)' if why else
                              ', '.join('%s %d B' % (pid, len(b)) for pid, b in ents) or 'no entries'))
    pl = st.live(T_PLACES)
    if pl:
        ents, why = parse_places(st.decode(pl))
        print('places: ' + (why + ' (ignored by the game)' if why else '%d' % len(ents)))
        for name, x, y, z, yaw, pitch, kind in ents or ():
            print('  %-24s at %.1f, %.1f, height %.1f, yaw %.0f pitch %.0f%s' % (name, x, z, y, yaw, pitch, ' kind %d' % kind if kind else ''))
    bp = st.live(T_BLOCK_PALETTE)
    if bp:
        pal, perrs = parse_palette(st.decode(bp))
        print('block palette: %d entr%s (%d committed version%s)' % (
            len(pal), 'y' if len(pal) == 1 else 'ies', len(st.history[('T', T_BLOCK_PALETTE)]),
            '' if len(st.history[('T', T_BLOCK_PALETTE)]) == 1 else 's'))
        for pid, (ft, fp, name, _) in sorted(pal.items()):
            print('  %3d %-40s fallback type %d paint %d' % (pid, name.decode('ascii'), ft, fp))
        for e in perrs:
            print('  ERROR: ' + e)
    stray = st.small_all() if not st.flags & FH_FLAG_SMALL_BLOCKS else {}
    if stray:
        print('small blocks: %d SMALL_BLOCKS record(s) in a file without flags bit 1 (ignored by the game)' % len(stray))
    if st.small():                                   # MB.1: hosts per column
        total = 0
        lines = []
        for k in sorted(st.small()):
            used, ents, back = st.decode_small(k)
            if used is None:
                lines.append('  (%d,%d): does not decode' % k)
                continue
            total += len(ents)
            if ents:
                halves = sum(1 for e in ents if e[1] == 2)
                lines.append('  (%d,%d): %d host%s (%d 1/2, %d 1/4)%s' % (k + (len(ents), '' if len(ents) == 1 else 's', halves,
                                                                          len(ents) - halves, ', fell back %d' % back if back else '')))
            else:
                lines.append('  (%d,%d): no hosts (an emptied column)' % k)
        print('small blocks: %d host%s in %d record%s' % (total, '' if total == 1 else 's', len(st.small()),
                                                         '' if len(st.small()) == 1 else 's'))
        for l in lines:
            print(l)
    sm = st.live(T_SUMMARY)
    if sm:
        lc, no, bo, _, _ = struct.unpack(SUMMARY_FMT, st.decode(sm))
        print('summary: live_columns=%d next_ord=%d band_or=%#06x' % (lc, no, bo))
    hist = {}
    for r in cols.values():
        hist[r.mask] = hist.get(r.mask, 0) + 1
    print('band masks: ' + ', '.join('%#06x x%d' % kv for kv in sorted(hist.items(), key=lambda kv: -kv[1])[:8]))
    st.close()


# ================================================================== the trailer's sections (Stage D / D.3a)
# The reference for Classes/WorldTrailer.{h,cpp}; the rules are restated in docs/eden-file-format.md
# "The trailer model". Shares no code with the engine on purpose.
TRAILER_TAG = b'\xff\xff\xff\xff'
TRAILER_KINDS = {b'SGN1': 120, b'CMB1': 528}     # record size per known magic


def trailer_parse(t):
    """-> (sections, tail, why). `why` is None when the trailer is understood; otherwise it is opaque and
    a writer must keep it verbatim and refuse edits. A section is (magic, w3, version, [records]) for a
    known magic, or (magic, raw_bytes) for any other (kept verbatim, wrapper included)."""
    if not t:
        return [], b'', None
    if len(t) % DIR_ROW:
        return None, None, 'not a whole number of 16-byte rows'
    for i in range(0, len(t), DIR_ROW):
        if t[i:i + 4] != TRAILER_TAG:
            return None, None, 'row %d is not tagged ff ff ff ff' % (i // DIR_ROW)
    p = b''.join(t[i + 4:i + DIR_ROW] for i in range(0, len(t), DIR_ROW))
    secs, seen, i = [], set(), 0
    while i + 12 <= len(p):
        magic = p[i:i + 4]
        if magic == b'\0\0\0\0':
            break
        inner, w3 = struct.unpack_from('<II', p, i + 4)
        if i + 12 + inner > len(p):
            return None, None, 'section %r at payload byte %d runs past the end' % (magic, i)
        if magic in TRAILER_KINDS:
            rs = TRAILER_KINDS[magic]
            if magic in seen:
                return None, None, 'a second %r section' % magic
            if inner < 12 or p[i + 12:i + 16] != magic:
                return None, None, '%r section without its inner header' % magic
            ver, cnt = struct.unpack_from('<II', p, i + 16)
            if inner - 12 != cnt * rs:
                return None, None, '%r: %d body bytes for %d records of %d' % (magic, inner - 12, cnt, rs)
            b = i + 24
            secs.append((magic, w3, ver, [p[b + k * rs:b + (k + 1) * rs] for k in range(cnt)]))
            seen.add(magic)
        else:
            secs.append((magic, p[i:i + 12 + inner]))
        i += 12 + inner
    tail = p[i:]
    if tail.count(0) != len(tail):
        return None, None, '%d non-zero bytes after the last section' % (len(tail) - tail.count(0))
    return secs, tail, None


def trailer_build(secs, tail, drop_empty=False):
    """Sections + tail -> rows; nothing at all -> b''. `drop_empty` leaves out known sections with no
    records (the engine does that only for a section an edit emptied; untouched ones stay as read)."""
    p = b''
    for s in secs:
        if len(s) == 2:
            p += s[1]
        elif s[3] or not drop_empty:
            body = s[0] + struct.pack('<II', s[2], len(s[3])) + b''.join(s[3])
            p += s[0] + struct.pack('<II', len(body), s[1]) + body
    if not p:
        return b''
    p += tail
    p += bytes((-len(p)) % 12)
    return b''.join(TRAILER_TAG + p[i:i + 12] for i in range(0, len(p), 12))


def trailer_source(path):
    """(trailer bytes, {(x, z): sha256 of the column}) for a .eden or an .emod."""
    with open(path, 'rb') as f:
        is_emod = f.read(8) == MAGIC
    cols = {}
    if is_emod:
        st = open_emod(path)
        if st.errors:
            die('%s: %s' % (path, '; '.join(st.errors)))
        r = st.live(T_SIGN_TRAILER)
        t = st.decode(r) if r else b''
        for k, rc in st.columns().items():
            cols[k] = hashlib.sha256(st.decode(rc)).digest()
        st.close()
    else:
        e = Eden(path)
        t = e.trailer
        for c in e.cols:
            cols[(c[0], c[1])] = hashlib.sha256(e.column(c)).digest()
    return t, cols


def trailer_record_line(magic, r):
    if magic == b'SGN1':
        x, y, z, a, b, c = struct.unpack_from('<6i', r)
        return 'SGN %6d %6d %3d a=%d b=%-2d c=%d %r' % (x, y, z, a, b, c, r[24:].split(b'\0')[0].decode('latin1'))
    if magic == b'CMB1':
        x, y, z, fl = struct.unpack_from('<4i', r)
        return 'CMB %6d %6d %3d flags=%d %r' % (x, y, z, fl, r[16:].split(b'\0')[0].decode('latin1'))
    return '?'


def trailer_cmd(path, check=False, records=False, diff=None):
    t, cols = trailer_source(path)
    secs, tail, why = trailer_parse(t)
    print('%s: trailer %d B (%d rows), %d columns' % (path, len(t), len(t) // DIR_ROW, len(cols)))
    ok = True
    if why:
        print('  OPAQUE: %s (kept verbatim; a writer must refuse edits)' % why)
    else:
        for s in secs:
            if len(s) == 2:
                print('  section %r: unknown, %d B kept verbatim' % (s[0], len(s[1])))
            else:
                print('  section %s: version %d, %d records of %d B' % (s[0].decode(), s[2], len(s[3]), TRAILER_KINDS[s[0]]))
                if records:
                    for r in s[3]:
                        print('    ' + trailer_record_line(s[0], r))
        if tail:
            print('  zero tail: %d B' % len(tail))
        if check:
            same = trailer_build(secs, tail) == t
            print('  check: parse -> serialise %s' % ('byte-identical' if same else 'DIFFERS'))
            ok &= same
    if diff:
        t2, cols2 = trailer_source(diff)
        s2, tail2, why2 = trailer_parse(t2)
        print('diff against %s: trailer %d B' % (diff, len(t2)))
        if why or why2:
            print('  trailers byte-%s (one side opaque)' % ('identical' if t == t2 else 'DIFFERENT'))
        else:
            def flat(ss):
                return [(s[0], k, r) for s in ss if len(s) == 4 for k, r in enumerate(s[3])]
            a, b = flat(secs), flat(s2)
            changed = 0
            for k in range(max(len(a), len(b))):
                ra, rb = (a[k] if k < len(a) else None), (b[k] if k < len(b) else None)
                if ra != rb:
                    changed += 1
                    print('  record %d: %s' % (k, trailer_record_line(ra[0], ra[2]) if ra else '(none)'))
                    print('         -> %s' % (trailer_record_line(rb[0], rb[2]) if rb else '(none)'))
            ua = [s for s in secs if len(s) == 2]
            ub = [s for s in s2 if len(s) == 2]
            print('  %d record(s) differ; unknown sections %s; zero tail %s' % (
                changed, 'same' if ua == ub else 'DIFFER', 'same' if tail == tail2 else '%d -> %d B' % (len(tail), len(tail2))))
        cd = sorted(k for k in set(cols) | set(cols2) if cols.get(k) != cols2.get(k))
        print('  columns: %d vs %d, %d differ%s' % (len(cols), len(cols2), len(cd), (' e.g. %s' % cd[:4]) if cd else ''))
    return ok


def verify_cmd(path, check_crc=True):
    st = open_emod(path, check_crc)
    probs = st.verify()
    for w in st.warnings:
        print('warning: ' + w)
    for p in probs:
        print('ERROR: ' + p)
    if st.tail_bytes:
        print('uncommitted tail: %d B (a torn save; readers ignore it, writers truncate it)' % st.tail_bytes)
    code = 1 if probs else (3 if (st.tail_bytes or st.torn) else 0)
    print('%s: %s (%d columns, last commit seq %d)' % (path, {0: 'OK', 1: 'DAMAGED/INVALID', 3: 'OK + rolled-back tail'}[code],
                                                       len(st.columns()), st.last_seq))
    st.close()
    return code


# ================================================================== append (used by the corrupt gate)
def append_batch(path, columns=None, creatures=None, header=None, codec=C_ZSTD, palette=None, extra=None, small=None):
    """Append one committed batch: truncate any torn tail, then COLUMN.../SMALL_BLOCKS.../CREATURES/WORLD_HEADER/
    BLOCK_PALETTE, `extra`, SUMMARY, COMMIT. `palette` is the record's bytes, written as given (fixtures may break the
    rules on purpose). `extra` is a list of (type, codec, decoded bytes, mask, x, z): records of any type (K.6-5a).
    `small` (MB.1) is {(x, z): record bytes}, stored as EdenWorldStore::putSmallBlocks does (codec 0 up to 64 B, else
    `codec`); the flag is not checked (compact(set_small_flag=True) first, or a fixture breaks the rule on purpose)."""
    st = open_emod(path)
    if st.errors:
        die('append: %s' % '; '.join(st.errors))
    cols = {k: r for k, r in st.columns().items()}
    trunc, seq, prev = st.truncate_at, st.last_seq + 1, st.last_commit.off
    bands = st.bands
    next_ord = (max(r.aux for r in cols.values()) + 1) if cols else 0
    masks = {k: r.mask for k, r in cols.items()}
    ords = {k: r.aux for k, r in cols.items()}
    st.close()
    with open(path, 'r+b') as f:
        f.truncate(trunc)
        f.seek(trunc)
        w = Writer(f, seq, prev, codec)
        for (x, z), data in sorted((columns or {}).items()):
            if (x, z) not in ords:
                ords[(x, z)] = next_ord
                next_ord += 1
            mask, payload = split_bands(data, bands)
            masks[(x, z)] = mask
            w.rec(T_COLUMN, payload, mask=mask, x=x, z=z, aux=ords[(x, z)])
        for (x, z), payload in sorted((small or {}).items()):
            w.rec(T_SMALL_BLOCKS, payload, x=x, z=z, compress=len(payload) > SMALL_RAW_MAX)
        if creatures is not None:
            w.rec(T_CREATURES, creatures)
        if header is not None:
            w.rec(T_WORLD_HEADER, header, compress=False)
        if palette is not None:
            w.rec(T_BLOCK_PALETTE, palette, compress=False)
        for rtype, rcodec, data, mask, x, z in (extra or []):
            enc = (data if rcodec == C_NONE else zlib.compress(data, 6) if rcodec == C_ZLIB else
                   zstandard.ZstdCompressor(level=3, write_checksum=True, write_content_size=True,
                                            write_dict_id=False).compress(data))
            w.rec_encoded(rtype, rcodec, enc, mask, x, z, len(data))
        bo = 0
        for m in masks.values():
            bo |= m
        w.rec(T_SUMMARY, summary_payload(len(masks), next_ord, bo), compress=False)
        w.commit()
        f.flush()
        os.fsync(f.fileno())


def hostile(path, what):
    """QA.2 gate input: append one committed batch whose WORLD_HEADER (spawn/home/yaw) or first CREATURES slot holds
    a value no sane save writes. what: header-nan | header-1e30 | header-inf | creature-nan (vel and angle; pos = the spawn)."""
    st = open_emod(path)
    _, hdr, _ = st.decode_live(('T', T_WORLD_HEADER))
    _, cre, _ = st.decode_live(('T', T_CREATURES))
    st.close()
    hdr, cre = bytearray(hdr), bytearray(cre)
    nan, big, inf = float('nan'), 1e30, float('inf')
    if what.startswith('header-'):
        v = {'header-nan': nan, 'header-1e30': big, 'header-inf': inf}[what]
        struct.pack_into('<ffffff', hdr, 4, v, v, v, v, v, v)   # pos xyz, home xyz
        struct.pack_into('<f', hdr, 28, v)                      # yaw
        append_batch(path, header=bytes(hdr))
    elif what == 'creature-nan':
        for i in range(60):
            cre[i:i + 1] = b'\0'
        px, py, pz = struct.unpack_from('<3f', hdr, 4)   # in the resident window, so the creature is simulated
        struct.pack_into('<7f', cre, 0, px, py, pz, nan, nan, nan, nan)   # EntityData: pos, vel (NaN), angle (NaN)
        struct.pack_into('<ii', cre, 28, 0, 1)   # type 0, colour 1
        append_batch(path, creatures=bytes(cre))
    else:
        die('hostile: unknown kind ' + what)


# ================================================================== compaction (the engine's, byte for byte)
def compact(path, set_palette_flag=False, palette=None, quiet=False, set_small_flag=False):
    """EdenWorldStore::compact(setPaletteFlag, palette, setSmallFlag): the live state as one batch (seq 1) in `path`.compact,
    fsync, rename over `path`. Order: WORLD_HEADER, CREATURES, a non-empty SIGN_TRAILER, PROVENANCE, GENERATOR,
    SKY_CLOCK, WEATHER, MOD_DATA, LIGHTING and the newest record of each reserved type 15, 17-255 (ascending, verbatim: codec,
    header fields and stored bytes, a malformed MOD_DATA included; K.6-5a/K.6-5), COLUMNs by (ord, x, z), SMALL_BLOCKS in
    their columns' order (MB.1), BLOCK_PALETTE, SUMMARY, COMMIT. zstd payloads are copied verbatim after they
    decode; codec 0 is kept for the raw types and empty payloads; anything else is re-encoded at zstd-3.
    MB.1: `set_small_flag` sets FileHeader flags bit 1 (kept once set). With bit 1, each COLUMN's live SMALL_BLOCKS
    follows the COLUMNs unless its count is 0 (zstd verbatim after it decodes and parses; else re-encoded codec 0 up to
    64 B, zstd-3 above); a key with no live COLUMN, and every type-16 record of a file without bit 1, is dropped.
    K.1-2 flag compaction (`set_palette_flag` on an unflagged file): FileHeader flags bit 0, and a BLOCK_PALETTE of
    `palette` (record bytes; None = no entries) plus an `emod:unknown_<id>` entry for every type byte >= 128 found in
    a live column with no entry (D13). A supplied entry whose id is such a latent byte is refused (it would give old
    garbage a meaning). On a flagged file the flag is kept and the live palette copied; `palette` must be None.
    Returns the latent ids found (flag compaction) or []."""
    st = open_emod(path)
    if st.errors or st.damage:
        die('compact: %s is damaged or invalid: %s' % (path, '; '.join(st.problems())))
    flagged = bool(st.flags & FH_FLAG_BLOCK_PALETTE)
    if palette is not None and (flagged or not set_palette_flag):
        die('compact: a palette is only given to the flag compaction of an unflagged file')
    flag_now = set_palette_flag and not flagged
    supplied = {}
    if flag_now:
        supplied, perrs = parse_palette(palette if palette is not None else palette_payload([]))
        if perrs:
            die('compact: the supplied palette breaks the rules: %s' % '; '.join(perrs))
    elif flagged and not st.live(T_BLOCK_PALETTE):
        die('compact: %s is flagged but has no BLOCK_PALETTE' % path)
    tmp = path + '.compact'
    latent = set()
    with open(tmp, 'wb') as f:
        small = bool(st.flags & FH_FLAG_SMALL_BLOCKS)
        f.write(file_header(st.bands, st.created, (FH_FLAG_BLOCK_PALETTE if (flagged or flag_now) else 0) |
                            (FH_FLAG_SMALL_BLOCKS if (small or set_small_flag) else 0)))
        w = Writer(f, 1, 0)

        def copy(r):
            raw = r.type in RAW_TYPES
            try:
                data = st.decode(r)
            except Exception as ex:
                die('compact: live record @%d does not decode (%s); nothing was replaced' % (r.off, ex))
            if r.codec == C_ZSTD or (r.codec == C_NONE and (raw or not data)):
                w.rec_encoded(r.type, r.codec, bytes(st.buf[r.poff:r.poff + r.plen]), r.mask, r.x, r.z, r.aux)
            else:
                codec, enc = w.encode(data, not raw)
                w.rec_encoded(r.type, codec, enc, r.mask, r.x, r.z, r.aux)
            return data
        for t in (T_WORLD_HEADER, T_CREATURES, T_SIGN_TRAILER, T_PROVENANCE, T_GENERATOR, T_SKY_CLOCK, T_WEATHER):
            r = st.live(t)
            if r and not (t == T_SIGN_TRAILER and r.aux == 0):
                copy(r)
        # K.6-5a (C-4): the newest record of each reserved type (15-255, ascending), verbatim after it decodes; K.6-5's
        # MOD_DATA (13) and LM.2's LIGHTING (14) the same way, first
        for t in range(T_WEATHER + 1, 256):
            r = st.live(t)                            # never SMALL_BLOCKS: it is keyed (('S', x, z))
            if r:
                try:
                    st.decode(r)
                except Exception as ex:
                    die('compact: live record @%d does not decode (%s); nothing was replaced' % (r.off, ex))
                w.rec_encoded(r.type, r.codec, bytes(st.buf[r.poff:r.poff + r.plen]), r.mask, r.x, r.z, r.aux)
        cols = sorted(st.columns().items(), key=lambda kv: (kv[1].aux, kv[0][0], kv[0][1]))
        for _, r in cols:
            data = copy(r)
            if flag_now:
                latent |= high_type_bytes(data, r.mask)
        sb = st.small()
        for k, _ in cols:
            r = sb.get(k)
            if not r:
                continue
            try:
                data = st.decode(r)
                _, why = parse_small_blocks(data, st.bands)
            except Exception as ex:
                why = str(ex)
            if why:
                die('compact: live SMALL_BLOCKS @%d does not decode (%s); nothing was replaced' % (r.off, why))
            if struct.unpack_from('<H', data, 2)[0] == 0:
                continue
            if r.codec == C_ZSTD:
                w.rec_encoded(r.type, r.codec, bytes(st.buf[r.poff:r.poff + r.plen]), r.mask, r.x, r.z, r.aux)
            else:
                codec, enc = w.encode(data, len(data) > SMALL_RAW_MAX)
                w.rec_encoded(r.type, codec, enc, r.mask, r.x, r.z, r.aux)
        if flag_now:
            clash = sorted(latent & set(supplied))
            if clash:
                f.close()
                os.remove(tmp)
                die('compact: palette id(s) %s are latent type bytes in this world (D13); nothing was replaced' % clash)
            entries = [(pid, e[0], e[1], e[2]) for pid, e in supplied.items()]
            entries += [(pid, PALETTE_UNKNOWN_FALLBACK, 0, 'emod:unknown_%d' % pid) for pid in sorted(latent)]
            w.rec(T_BLOCK_PALETTE, palette_payload(entries), compress=False)
        elif flagged:
            copy(st.live(T_BLOCK_PALETTE))
        bo, mx = 0, None
        for _, r in cols:
            bo |= r.mask
            mx = r.aux if mx is None else max(mx, r.aux)
        w.rec(T_SUMMARY, summary_payload(len(cols), 0 if mx is None else mx + 1, bo), compress=False)
        w.commit()
        f.flush()
        os.fsync(f.fileno())
    st.close()
    os.replace(tmp, path)
    if not quiet:
        print('%s: compacted%s%s (%d columns%s)' % (path, ', palette flag set' if flag_now else '',
                                                    ', small-blocks flag set' if set_small_flag and not small else '', len(cols),
                                                  ', latent ids %s' % sorted(latent) if latent else ''))
    return sorted(latent)


def parse_entry_arg(a):
    pid, ft, fp, name = a.split(':', 3)
    return (int(pid), int(ft), int(fp), name)


# ================================================================== synthetic fixtures
def _column(rnd, bands, top, paint_only_band=None):
    c = bytearray(bands * BAND)
    for b in range(top):
        base = b * BAND
        for i in range(0, 4096, 7):
            c[base + i] = rnd.choice((0, 0, 1, 2, 3, 13, 26))
            if rnd.random() < 0.2:
                c[base + 4096 + i] = rnd.randrange(1, 54)
    if paint_only_band is not None:
        base = paint_only_band * BAND
        c[base:base + 4096] = bytes(4096)
        c[base + 4096 + 100] = 7                     # all-air types, non-zero paint: must be stored
    return bytes(c)


def _header(version, name, seed=4242):
    h = bytearray(EDEN_HEADER)
    struct.pack_into('<ifffffff', h, 0, seed, 100.5, 40.0, 200.25, 100.0, 39.0, 200.0, 33.0)
    h[40:40 + len(name)] = name.encode()
    struct.pack_into('<i', h, 92, version)
    h[96:128] = b'0123456789abcdef0123456789abcdef'
    h[132:148] = bytes(range(16))
    struct.pack_into('<i', h, 148, 7)
    h[152:192] = bytes((i * 37) & 0xff for i in range(40))   # 2.1.1-era reserved[] garbage, kept verbatim
    return h


def write_eden(path, version, cols, slots, row_order=None, trailer=b'', creatures=None, layout=None, extra_rows=b'',
               bands=None):
    """cols: [((x,z), data)] in offset order. layout: optional list of offsets (default canonical).
    bands: the stride, when the version does not imply it (a v2 256z world, S.3b)."""
    bands = bands or (16 if version >= 5 else 4)
    col = bands * BAND
    offs = layout or [EDEN_HEADER + i * col for i in range(len(cols))]
    end = max([o + col for o in offs] + [EDEN_HEADER])
    if layout:                                        # a short span: the next record overwrote the tail
        end = max(o for o in offs) + col
    dir_off = end + ENT * slots
    h = _header(version, os.path.basename(path)[:30])
    struct.pack_into('<Q', h, 32, dir_off)
    buf = bytearray(dir_off)
    buf[0:EDEN_HEADER] = h
    for ((x, z), data), o in zip(cols, offs):
        buf[o:o + col] = data
    if creatures is None:
        creatures = b''.join(struct.pack('<7fii3f3f', 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 0, 0)[:ENT]
                             for _ in range(slots))
    buf[end:dir_off] = creatures
    order = row_order or list(range(len(cols)))
    rows = b''.join(struct.pack('<iiQ', cols[i][0][0], cols[i][0][1], offs[i]) for i in order)
    with open(path, 'wb') as f:
        f.write(bytes(buf) + rows + extra_rows + trailer)


def sign_trailer(texts):
    payload = b'SGN1' + struct.pack('<II', 1, len(texts))
    for i, t in enumerate(texts):
        payload += struct.pack('<6i', 100 + i, 40, 200, 0, 0, 0) + t.encode().ljust(96, b'\0')
    body = b'SGN1' + struct.pack('<I', len(payload)) + payload
    body += bytes((-len(body)) % 12)
    return b''.join(b'\xff\xff\xff\xff' + body[i:i + 12] for i in range(0, len(body), 12))


def make_fixtures(d):
    """Returns [(path, byte_identical_expected)]. Each covers a case named in the S.1 row."""
    os.makedirs(d, exist_ok=True)
    rnd = random.Random(20261009)
    out = []
    # 64z: paint-only band, an all-air column, creature data, a shuffled (hash-order) directory
    cols = [((4000 + i % 3, 4000 + i // 3), _column(rnd, 4, rnd.randrange(0, 5), 3 if i == 2 else None)) for i in range(9)]
    cols[4] = (cols[4][0], bytes(4 * BAND))
    cr = bytearray(b''.join(struct.pack('<7fii3f3f', 1, 2, 3, 0, 0, 0, 0, -1, 0, 0, 0, 0, 0, 0, 0)[:ENT] for _ in range(200)))
    struct.pack_into('<7fii', cr, 0, 4001.5, 40, 4002.5, 0.1, 0, 0, 90.0, 3, 12)
    p = os.path.join(d, 'f64-basic.eden'); write_eden(p, 4, cols, 200, [5, 1, 7, 0, 8, 3, 6, 2, 4], creatures=bytes(cr)); out.append((p, True))
    # 256z: bands up to 11, a paint-only band, a sign trailer
    cols = [((4100 + i % 4, 3950 + i // 4), _column(rnd, 16, rnd.choice((2, 3, 4, 7, 12)), 5 if i == 1 else None)) for i in range(8)]
    p = os.path.join(d, 'f256-trailer.eden'); write_eden(p, 5, cols, 400, [3, 0, 6, 1, 7, 2, 5, 4],
                                                         trailer=sign_trailer(['HELLO', 'EMOD S.1'])); out.append((p, True))
    # 256z with no creature block (the sibling editor's shape), version 6: the stamp comes back as 5
    cols = [((10 + i, 20), _column(rnd, 16, 4)) for i in range(4)]
    p = os.path.join(d, 'f256-v6-noslots.eden'); write_eden(p, 6, cols, 0); out.append((p, False))
    # version 2 at 64z: no creature block, and none is added
    cols = [((300, 300 + i), _column(rnd, 4, 3)) for i in range(3)]
    p = os.path.join(d, 'f64-v2.eden'); write_eden(p, 2, cols, 0); out.append((p, True))
    # 256z short span: record 2 starts 24,000 B early (Quarry's 107,072-byte column)
    col = 16 * BAND
    cols = [((50 + i, 60), _column(rnd, 16, 4)) for i in range(4)]
    lay = [EDEN_HEADER, EDEN_HEADER + col, EDEN_HEADER + 2 * col - 24000, EDEN_HEADER + 3 * col - 24000]
    p = os.path.join(d, 'f256-shortspan.eden'); write_eden(p, 5, cols, 400, layout=lay); out.append((p, False))
    # 64z with a dead record, a duplicate key and an interior gate-failing row
    cols = [((70 + i, 80), _column(rnd, 4, 3)) for i in range(4)]
    col = 4 * BAND
    lay = [EDEN_HEADER, EDEN_HEADER + 2 * col, EDEN_HEADER + 3 * col, EDEN_HEADER + 4 * col]   # slot 1 is dead
    p = os.path.join(d, 'f64-dead-dup.eden')
    write_eden(p, 4, cols, 200, [0, 1, 2, 3], layout=lay)
    with open(p, 'r+b') as f:                         # splice an interior bad row and a duplicate of row 0
        f.seek(0, 2)
        sz = f.tell()
        f.seek(sz - 4 * DIR_ROW)
        rows = f.read()
        f.seek(sz - 4 * DIR_ROW)
        f.write(rows[0:16] + struct.pack('<iiQ', -1, 5, 0) + rows[16:] + struct.pack('<iiQ', 70, 80, EDEN_HEADER + col))
    out.append((p, False))
    # S.3b: 256z stamped version 2 (the 2026 game; alpinecraft's shape): 400 slots, content to band 6, a
    # sign trailer. Only the creature gap says 256z -- a `version >= 5` reader sees 64z and drops bands 4-15.
    cols = [((600 + i % 3, 700 + i // 3), _column(rnd, 16, 7)) for i in range(5)]
    p = os.path.join(d, 'f256-v2-signs.eden'); write_eden(p, 2, cols, 400, [2, 0, 4, 1, 3], bands=16,
                                                          trailer=sign_trailer(['V2 AT 256Z'])); out.append((p, False))
    # S.3b: ONE 256z column under version 2 and no creature block: no offset gap to measure, so only the
    # creature-gap test (0 at 131,072) decides
    cols = [((610, 710), _column(rnd, 16, 10))]
    p = os.path.join(d, 'f256-v2-single.eden'); write_eden(p, 2, cols, 0, bands=16); out.append((p, False))
    # K.1-4: what an own-format export of a world with mod blocks looks like -- a well-formed SGN1, then a BPL1
    # naming 128/129, both used. Converting gives BLOCK_PALETTE + flags bit 0; exporting rebuilds the BPL1 from
    # the record in its slot, so the round trip must be byte-identical.
    cols = [((800 + i % 2, 900 + i // 2), _column(rnd, 16, 3)) for i in range(4)]
    c = bytearray(cols[1][1]); c[20] = 128; c[21] = 129; c[4096 + 21] = 9; c[BAND + 5] = 128
    cols[1] = (cols[1][0], bytes(c))
    sign = struct.pack('<6i', 12801, 14417, 30, 3, 9, 1) + b'MOD BLOCKS'.ljust(96, b'\0')
    t = trailer_put_palette(trailer_build([(b'SGN1', 0, 1, [sign])], b''), palette_payload(PALETTE_FIXTURE_V1))
    p = os.path.join(d, 'f256-bpl1.eden'); write_eden(p, 5, cols, 400, [2, 0, 3, 1], trailer=t); out.append((p, True))
    return out


# ================================================================== the corrupt gate
def corrupt_gate(work, check_crc=True):
    """Flip one byte in every record type (header and payload) and the file header, and truncate mid-record;
    every case must be reported by the reader. With check_crc=False the gate is expected to FAIL."""
    need_zstd()
    os.makedirs(work, exist_ok=True)
    fx = make_fixtures(os.path.join(work, 'fixtures'))
    src = [p for p, _ in fx if p.endswith('f256-trailer.eden')][0]
    base = os.path.join(work, 'gate-base.emod')
    convert(src, base, epoch=0, quiet=True)
    compact(base, True, palette_payload(PALETTE_FIXTURE_V1), quiet=True)     # K.1-2: the flag and the record too
    s1 = state_digest(base)
    e = Eden(src)
    c0 = e.column(e.cols[0])
    changed = bytearray(c0); changed[123] ^= 0x5a; changed[124] = 130
    append_batch(base, columns={(e.cols[0][0], e.cols[0][1]): bytes(changed), (5000, 5000): _column(random.Random(9), 16, 2)},
                 creatures=e.creatures[:ENT * 3] + bytes(ENT * 397), header=e.header,
                 palette=palette_payload(PALETTE_FIXTURE_V2))
    s2 = state_digest(base)
    st = open_emod(base)
    recs = list(st.recs)
    assert not st.verify() and not st.tail_bytes, 'gate base must verify clean'
    st.close()
    blob = open(base, 'rb').read()
    cases = []
    seen = set()
    for r in recs:                                    # first and last record of every type, header + payload
        for which in ('first', 'last'):
            pick = [q for q in recs if q.type == r.type]
            q = pick[0] if which == 'first' else pick[-1]
            if (q.off, 'h') in seen:
                continue
            seen.add((q.off, 'h'))
            cases.append(('flip %s %s header byte (x field)' % (which, TYPE_NAMES[q.type]), 'flip', q.off + 9))
            if q.plen:
                cases.append(('flip %s %s payload byte' % (which, TYPE_NAMES[q.type]), 'flip', q.poff + q.plen // 2))
    cases.append(('flip file header byte (bands)', 'flip', 10))
    cases.append(('flip file header byte (created_unix)', 'flip', 20))
    cases.append(('flip file header byte (flags)', 'flip', 12))
    last_col = [q for q in recs if q.type == T_COLUMN][-1]
    cases.append(('truncate mid-COLUMN in the last batch', 'trunc', last_col.poff + last_col.plen // 2))
    cases.append(('truncate mid-COMMIT of the last batch', 'trunc', recs[-1].off + 20))
    cases.append(('truncate mid-record in the first batch', 'trunc', recs[3].off + 10))
    undetected = mixed = 0
    for name, kind, at in cases:
        bad = bytearray(blob)
        if kind == 'flip':
            bad[at] ^= 0xff
        else:
            del bad[at:]
        p = os.path.join(work, 'gate-case.emod')
        open(p, 'wb').write(bytes(bad))
        st = open_emod(p, check_crc)
        probs = st.verify() if st.fh_ok else st.problems()
        reported = bool(probs or st.tail_bytes or st.torn)
        sd = None
        if st.fh_ok and st.commits and not st.damage:
            try:
                sd = state_digest_store(st)
            except Exception:
                sd = 'undecodable'
        st.close()
        mix = sd is not None and sd not in (s1, s2) and not probs
        verdict = 'reported' if reported else 'NOT DETECTED'
        if not reported:
            undetected += 1
        if mix:
            mixed += 1
            verdict += ' + MIXED STATE'
        state = '' if sd is None else (' state=commit1' if sd == s1 else ' state=commit2' if sd == s2 else ' state=other')
        print('  %-48s %s%s' % (name, verdict, state))
    os.remove(os.path.join(work, 'gate-case.emod'))
    print('%d cases, %d not detected, %d mixed states (CRC check %s)' % (len(cases), undetected, mixed,
                                                                       'ON' if check_crc else 'DISABLED'))
    if undetected or mixed:
        print('GATE FAILED: corruption went unreported' + (' -- expected, the CRC check is disabled' if not check_crc else ''))
        return False
    print('GATE PASSED: every corrupted or truncated file is reported')
    return True


def state_digest_store(st):
    h = hashlib.sha256()
    for t in (T_WORLD_HEADER, T_CREATURES, T_SIGN_TRAILER):
        r = st.live(t)
        h.update(st.decode(r) if r else b'-')
    for k, r in sorted(st.columns().items()):
        h.update(struct.pack('<iiH', k[0], k[1], r.mask) + st.decode(r))
    bp = st.live(T_BLOCK_PALETTE)                     # K.1-2: what bytes >= 128 mean; absent -> nothing (older digests hold)
    if bp:
        h.update(b'BPL' + st.decode(bp))
    # MB.1: what compaction keeps of SMALL_BLOCKS (bit 1, a live COLUMN, count not 0), ascending (x, z), each as
    # u32 x, u32 z, u32 length, the decoded bytes; none -> nothing (older digests hold). EdenWorldStore::stateDigest.
    cols, head = st.columns(), False
    for (x, z), r in sorted(st.small().items()):
        if (x, z) not in cols:
            continue
        d = st.decode(r)
        if len(d) >= 4 and struct.unpack_from('<H', d, 2)[0] == 0:
            continue
        if not head:
            h.update(b'SBK')
            head = True
        h.update(struct.pack('<III', x & 0xffffffff, z & 0xffffffff, len(d)) + d)
    return h.hexdigest()


def state_digest(path):
    st = open_emod(path)
    d = state_digest_store(st)
    st.close()
    return d


def stream_matches(src, work, chunks=(1, 7, 4096, 1 << 20), gz=True):
    """S.3 gate 6 (reference half): convert --stream == convert, byte for byte, raw and gzip'd, at
    several feed sizes (1 B exercises every boundary in the state machine)."""
    import gzip
    os.makedirs(work, exist_ok=True)
    ref = os.path.join(work, 'stream-ref.emod')
    convert(src, ref, epoch=0, quiet=True)
    name = os.path.basename(src)
    ok = True
    inputs = [src]
    if gz:
        g = os.path.join(work, name + '.gz')
        with open(src, 'rb') as fi, gzip.open(g, 'wb', compresslevel=6) as fo:
            fo.write(fi.read())
        inputs.append(g)
    big = os.path.getsize(src) > (8 << 20)
    for inp in inputs:
        for ch in chunks:
            if big and ch < 4096:
                continue
            out = os.path.join(work, 'stream-out.emod')
            convert_stream(inp, out, epoch=0, name=name, quiet=True, chunk=ch)
            same = files_equal(ref, out)
            if not same:
                print('  stream (%s, chunk %d) != convert' % (os.path.basename(inp), ch))
                ok = False
            os.remove(out)
    if gz:
        os.remove(inputs[1])
    os.remove(ref)
    print('  convert --stream byte-identical to convert (raw%s, chunks %s): %s' % (
        ' + gz' if gz else '', ','.join(str(c) for c in chunks), 'YES' if ok else 'NO'))
    return ok


PALETTE_FIXTURE_V1 = [(128, 1, 7, 'emod:test_glow'), (129, 2, 0, 'stairs:oak')]
PALETTE_FIXTURE_V2 = PALETTE_FIXTURE_V1 + [(130, 4, 12, 'stairs:oak/r')]


PLACES_FIXTURE = [('Harbour', 65536.5, 33.0, 65600.25, 271.5, -15.0, 0), ('Caf\u00e9 roof', 64000.0, 61.5, 66000.0, 0.0, 45.0, 0),
                  ('x' * 47, 0.0, -2.0, 524287.0, -360.0, 90.0, 9)]


def fixtures_pack(d):
    """S.3's checked-in pack (port/tools/fixtures/emod/): every S.1 fixture as a deterministic .eden.gz,
    plus three .emod files only emod.py wrote (two batches; zlib; raw), and expected.txt with the
    SHA-256 of `convert --epoch 0` and the state digest of each. `eden_native --emod-selftest
    --emod-fixtures=DIR` and headless-emod-store-test.js must reproduce every line on every target --
    which is the cross-target byte gate (S.3 gate 4) as well as gates 1 and 6."""
    import gzip, io, shutil, tempfile
    os.makedirs(d, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix='emod-pack-')
    lines = ['# written by `emod.py fixtures-pack` (python zstandard %s); regenerate, never hand-edit' % zstandard.__version__,
             '# kind file sha256(convert --epoch 0 output | the .emod, ungzipped) state-digest']

    def gz(path, data):
        buf = io.BytesIO()
        with gzip.GzipFile(filename='', mode='wb', fileobj=buf, mtime=0, compresslevel=9) as g:
            g.write(data)
        open(path, 'wb').write(buf.getvalue())
    srcs = {}
    for src, _ in make_fixtures(os.path.join(tmp, 'fx')):
        name = os.path.basename(src)
        srcs[name] = src
        gz(os.path.join(d, name + '.gz'), open(src, 'rb').read())
        m = os.path.join(tmp, name + '.emod')
        convert(src, m, epoch=0, quiet=True)
        lines.append('convert %s.gz %s %s' % (name, sha256_file(m), state_digest(m)))
        if name == 'f64-basic.eden':
            z = os.path.join(d, 'f64-basic.zlib.emod')
            convert(src, z, codec=C_ZLIB, epoch=0, quiet=True)
            lines.append('read %s %s %s' % (os.path.basename(z), sha256_file(z), state_digest(z)))
        if name == 'f256-trailer.eden':
            n = os.path.join(tmp, 'f256-trailer.none.emod')            # 369 KB raw: shipped gzip'd
            convert(src, n, codec=C_NONE, epoch=0, quiet=True)
            gz(os.path.join(d, 'f256-trailer.none.emod.gz'), open(n, 'rb').read())
            lines.append('read f256-trailer.none.emod.gz %s %s' % (sha256_file(n), state_digest(n)))
            g2 = os.path.join(d, 'f256-trailer.2batch.emod')
            convert(src, g2, epoch=0, quiet=True)
            e = Eden(src)
            c0 = bytearray(e.column(e.cols[0])); c0[123] ^= 0x5a
            append_batch(g2, columns={(e.cols[0][0], e.cols[0][1]): bytes(c0), (5000, 5000): _column(random.Random(9), 16, 2)},
                         creatures=e.creatures[:ENT * 3] + bytes(ENT * 397), header=e.header)
            lines.append('read %s %s %s' % (os.path.basename(g2), sha256_file(g2), state_digest(g2)))
    # K.1-2 (block palette). `flagcompact F` = copy F, EdenWorldStore::compact(setPaletteFlag = true), and the
    # result must be emod.py's `compact --set-palette-flag` byte for byte (the cross-target gate for the record).
    def flagcompact(f):
        t = os.path.join(tmp, 'fc.emod')
        shutil.copyfile(f, t)
        compact(t, True, quiet=True)
        lines.append('flagcompact %s %s %s' % (os.path.basename(f), sha256_file(t), state_digest(t)))
        os.remove(t)
    # unflagged with latent garbage >= 128 (what a pre-K.1 bug could leave): the flag compaction reserves 131, 250
    hb = os.path.join(d, 'f64-highbytes.emod')
    e = Eden(srcs['f64-basic.eden'])
    convert(srcs['f64-basic.eden'], hb, epoch=0, quiet=True)
    c0 = bytearray(e.column(e.cols[0])); c0[5] = 131; c0[4000] = 250; c0[BAND + 6] = 131
    append_batch(hb, columns={(e.cols[0][0], e.cols[0][1]): bytes(c0)})
    lines.append('read %s %s %s' % (os.path.basename(hb), sha256_file(hb), state_digest(hb)))
    flagcompact(hb)
    # flagged, the palette growing over two batches; byte 200 has no entry (a placeholder: legal, warned)
    pp = os.path.join(d, 'f256-palette.2batch.emod')
    e = Eden(srcs['f256-trailer.eden'])
    convert(srcs['f256-trailer.eden'], pp, epoch=0, quiet=True)
    compact(pp, True, palette_payload(PALETTE_FIXTURE_V1), quiet=True)
    c1 = bytearray(e.column(e.cols[1])); c1[10] = 128; c1[11] = 129; c1[12] = 130; c1[13] = 200; c1[4096 + 12] = 7
    append_batch(pp, columns={(e.cols[1][0], e.cols[1][1]): bytes(c1)}, palette=palette_payload(PALETTE_FIXTURE_V2))
    lines.append('read %s %s %s' % (os.path.basename(pp), sha256_file(pp), state_digest(pp)))
    flagcompact(pp)
    # K.1-4: BPL1 sources with latent bytes (131, 250: no entry), which the converter reserves as
    # emod:unknown_<id> (D13). 256z exercises the engine converter's spill fast path, 64z its rebuild path.
    for name, bands, ver in (('f256-bpl1-latent.eden', 16, 5), ('f64-bpl1-latent.eden', 4, 4)):
        r = random.Random(1031)
        cols = [((1200 + i, 1300), _column(r, bands, 2)) for i in range(3)]
        c = bytearray(cols[0][1]); c[7] = 128; c[8] = 131; c[3000] = 250
        cols[0] = (cols[0][0], bytes(c))
        src = os.path.join(tmp, name)
        write_eden(src, ver, cols, 400 if bands == 16 else 200, trailer=trailer_put_palette(b'', palette_payload(PALETTE_FIXTURE_V1)))
        srcs[name] = src
        gz(os.path.join(d, name + '.gz'), open(src, 'rb').read())
        m = os.path.join(tmp, name + '.emod')
        convert(src, m, epoch=0, quiet=True)
        lines.append('convert %s.gz %s %s' % (name, sha256_file(m), state_digest(m)))
    # K.1-4: `export F` = the engine's own-format export (EdenExporter, target own) of F -- a .emod, or a .eden
    # converted first -- must be emod.py's `export` byte for byte (the last field is unused). f256-bpl1's
    # export IS its source.
    def export_line(f):
        m = os.path.join(tmp, 'x.emod')
        if f.endswith('.emod'):
            shutil.copyfile(os.path.join(d, f), m)
        else:
            convert(srcs[f[:-3]], m, epoch=0, quiet=True)
        x = os.path.join(tmp, 'x.eden')
        export(m, x, quiet=True)
        lines.append('export %s %s -' % (f, sha256_file(x)))
        os.remove(m); os.remove(x)
    # The two v2 256z worlds and the 0-slot one come out as version 5 with 400 slots; f64-v2's export is its source.
    for f in ('f256-bpl1.eden.gz', 'f256-bpl1-latent.eden.gz', 'f64-bpl1-latent.eden.gz', 'f256-palette.2batch.emod',
              'f256-v2-signs.eden.gz', 'f256-v2-single.eden.gz', 'f256-v6-noslots.eden.gz', 'f64-v2.eden.gz'):
        export_line(f)
    # K.6-5a (C-4): `compact F` = copy F, EdenWorldStore::compact(), and the result must be emod.py's `compact` byte
    # for byte. F holds reserved types a newer build would write: 200 superseded once (zstd, then header fields
    # set), 15 raw, 255 zlib; and K.6-5's MOD_DATA (13, zstd) for two packs; compaction keeps the newest of each, verbatim.
    rv = os.path.join(d, 'f64-reserved.emod')
    e = Eden(srcs['f64-basic.eden'])
    convert(srcs['f64-basic.eden'], rv, epoch=0, quiet=True)
    append_batch(rv, extra=[(200, C_ZSTD, b'mod data v1 ' * 40, 0, 0, 0), (15, C_NONE, bytes(range(24)), 0, 0, 0),
                            (T_MOD_DATA, C_ZSTD, mod_data_payload([('wires', b'\x01\x02' * 300), ('a_pack', bytes(range(256)))]), 0, 0, 0)])
    c0 = bytearray(e.column(e.cols[0])); c0[77] ^= 0x33
    append_batch(rv, columns={(e.cols[0][0], e.cols[0][1]): bytes(c0)},
                 extra=[(200, C_ZSTD, b'mod data v2 ' * 50, 5, -7, 9), (255, C_ZLIB, b'future ' * 30, 0, 0, 0)])
    lines.append('read %s %s %s' % (os.path.basename(rv), sha256_file(rv), state_digest(rv)))
    t = os.path.join(tmp, 'rc.emod')
    shutil.copyfile(rv, t)
    compact(t, quiet=True)
    lines.append('compact %s %s %s' % (os.path.basename(rv), sha256_file(t), state_digest(t)))
    # MB.1: SMALL_BLOCKS. `smallflag F` = copy F, EdenWorldStore::compact(false, null, setSmallFlag = true) == emod.py
    # `compact --set-small-flag`. f256-small.emod = the palette fixture, small-flagged, then small_fixture()'s two
    # batches (cells include palette byte 128 and the entry-less 200); `compact` of it keeps every host, drops the
    # count-0 record and puts SMALL_BLOCKS between the COLUMNs and BLOCK_PALETTE.
    t = os.path.join(tmp, 'sf.emod')
    shutil.copyfile(pp, t)
    compact(t, quiet=True, set_small_flag=True)
    lines.append('smallflag %s %s %s' % (os.path.basename(pp), sha256_file(t), state_digest(t)))
    sm = os.path.join(d, 'f256-small.emod')
    shutil.copyfile(pp, sm)
    small_fixture(sm, quarter_types=(128, 200))
    lines.append('read %s %s %s' % (os.path.basename(sm), sha256_file(sm), state_digest(sm)))
    t = os.path.join(tmp, 'sc.emod')
    shutil.copyfile(sm, t)
    compact(t, quiet=True)
    lines.append('compact %s %s %s' % (os.path.basename(sm), sha256_file(t), state_digest(t)))
    # BLD.8: PLACES (17) superseded once, beside the reserved types: `compact` keeps the newest, between 15 and 200.
    pf = os.path.join(d, 'f64-places.emod')
    shutil.copyfile(rv, pf)
    append_batch(pf, extra=[(T_PLACES, C_ZSTD, places_payload(PLACES_FIXTURE[:1]), 0, 0, 0)])
    append_batch(pf, extra=[(T_PLACES, C_ZSTD, places_payload(PLACES_FIXTURE), 0, 0, 0)])
    lines.append('read %s %s %s' % (os.path.basename(pf), sha256_file(pf), state_digest(pf)))
    t = os.path.join(tmp, 'pc.emod')
    shutil.copyfile(pf, t)
    compact(t, quiet=True)
    lines.append('compact %s %s %s' % (os.path.basename(pf), sha256_file(t), state_digest(t)))
    open(os.path.join(d, 'expected.txt'), 'w').write('\n'.join(lines) + '\n')
    shutil.rmtree(tmp)
    print('\n'.join(lines))


def sha256_file(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


# ================================================================== S.6: the bundled default map
def rle_band(rec, off):
    """One RLE band of the bundled map at rec[off:]: (type plane, paint plane, next offset), both in
    the file's transposed CC(y,z,x) order. {int8 type, uint8 color, uint8 count} runs after a
    big-endian u16 length that counts itself."""
    n = (rec[off] << 8 | rec[off + 1]) - 2
    if n < 0 or off + 2 + n > len(rec):
        die('RLE band length %d runs past the record' % n)
    t = bytearray(); c = bytearray()
    for i in range(off + 2, off + 2 + n, 3):
        cnt = rec[i + 2]
        t += bytes([rec[i]]) * cnt
        c += bytes([rec[i + 1]]) * cnt
    if len(t) != 4096:
        die('RLE band decodes to %d voxels, not 4096' % len(t))
    return bytes(t), bytes(c), off + 2 + n


def untranspose_plane(p):
    """CC(y,z,x) -> CC(x,z,y): out[x*256+z*16+y] = p[y*256+z*16+x]."""
    out = bytearray(4096)
    for x in range(16):
        for z in range(16):
            for y in range(16):
                out[x * 256 + z * 16 + y] = p[y * 256 + z * 16 + x]
    return bytes(out)


def default_map_columns(src):
    """(header, creatures, version, dir_off, size, [(x, z, 4-band CC(x,z,y) column bytes)] in file-offset
    order) of the bundled RLE map."""
    with open(src, 'rb') as f:
        data = f.read()
    h = data[:EDEN_HEADER]
    version, dir_off = check_eden_header(src, h, len(data))
    rows = {}
    for i in range((len(data) - dir_off) // DIR_ROW):
        x, z, o = struct.unpack_from('<iiQ', data, dir_off + i * DIR_ROW)
        if 0 <= x < 32768 and 0 <= z < 32768 and ((x << 15) + z) != 0:
            rows[(x, z)] = o
    slots = 200
    creatures = data[dir_off - ENT * slots:dir_off]
    cols = []
    for (x, z), o in sorted(rows.items(), key=lambda kv: kv[1]):
        t = o
        parts = []
        for _ in range(4):
            tp, cp, t = rle_band(data, t)
            parts.append(untranspose_plane(tp) + untranspose_plane(cp))
        cols.append((x, z, b''.join(parts)))
    return h, creatures, version, dir_off, len(data), cols


def bake_default(src, out, level=19, epoch=None, quiet=False):
    need_zstd()
    t0 = time.time()
    h, creatures, version, dir_off, size, cols = default_map_columns(src)
    created = int(os.stat(src).st_mtime) if epoch is None else epoch
    with open(src, 'rb') as f:
        src_hash = hashlib.sha256(f.read()).digest()
    L = types.SimpleNamespace(
        path=src, header=h, trailer=b'', bands=4, size=size, version=version, flags=PF_NONCANONICAL_LAYOUT,
        dir_rows=len(cols), dead_bytes=0, slots=len(creatures) // ENT, short=[],
        dir_order=[(c[0], c[1]) for c in cols], source_hash=src_hash, cols=[(c[0], c[1]) for c in cols])
    byk = {(c[0], c[1]): c[2] for c in cols}

    def column(ordn, c, w):
        data = byk[(c[0], c[1])]
        mask, payload = split_bands(data, 4)
        return mask, payload, hashlib.sha256(data).digest()

    write_converted(out, L, creatures, created, C_ZSTD, column, level=level)
    if not quiet:
        print('baked %s -> %s: %d columns, zstd-%d, %.1f MB -> %.2f MB (%.0fs)' % (
            src, out, len(cols), level, size / 1048576.0, os.path.getsize(out) / 1048576.0, time.time() - t0))


def verify_default(src, emod_path):
    """Every column of `emod_path` must equal an independent decode of the RLE map: this one expands
    the runs voxel by voxel into the destination index, without the baker's plane helpers."""
    with open(src, 'rb') as f:
        data = f.read()
    dir_off = struct.unpack_from('<Q', data, 32)[0]
    st = open_emod(emod_path)
    live = st.columns()
    bad = n = 0
    for i in range((len(data) - dir_off) // DIR_ROW):
        x, z, o = struct.unpack_from('<iiQ', data, dir_off + i * DIR_ROW)
        if ((x << 15) + z) == 0:
            continue
        r = live.get((x, z))
        if r is None:
            print('  missing column', (x, z)); bad += 1; continue
        got = join_bands(r.mask, st.decode(r), st.bands)
        want = bytearray(4 * BAND)
        p = o
        for band in range(4):
            ln = (data[p] << 8 | data[p + 1]) - 2
            p += 2
            v = 0
            for k in range(p, p + ln, 3):
                for _ in range(data[k + 2]):
                    y, zz, xx = v >> 8, (v >> 4) & 15, v & 15      # transposed CC(y,z,x)
                    d = band * BAND + xx * 256 + zz * 16 + y
                    want[d] = data[k]
                    want[d + 4096] = data[k + 1]
                    v += 1
            p += ln
        n += 1
        if bytes(want) != got:
            bad += 1
            if bad < 5:
                print('  column', (x, z), 'differs')
    extra = len(live) - n
    print('verify-default: %d columns compared, %d differ, %d extra in the .emod -> %s' % (
        n, bad, extra, 'OK' if not bad and not extra else 'FAILED'))
    return not bad and not extra


# ================================================================== RD.7a: the horizon's default-map asset
HORIZON_CELL = 4                 # blocks a side (Classes/Horizon.h kCellBlocks)
HORIZON_SIDE = 720               # 2880 / 4
HORIZON_ORIGIN = 4006            # first chunk column of the default map, both axes (4096 - 90)
HORIZON_SKIP = (19, 80, 101)     # cloud, small-block host, big-tree cloud: the next block down is the surface


def horizon_cells(src):
    """The default map as HORIZON_SIDE^2 cells of 4x4 blocks, row-major (z, x), 3 bytes each: top, type, paint.
    A column's top is y+1 of its highest block that is neither air nor in HORIZON_SKIP (0 = none). A cell's top is
    the second highest of its 16 column tops, so a lone post does not raise it; its colour is the most common
    (type, paint) among columns whose top is that or one lower, the first in z-then-x order on a tie."""
    with open(src, 'rb') as f:
        data = f.read()
    _, dir_off = check_eden_header(src, data[:EDEN_HEADER], len(data))
    skip = bytes(0 if b in HORIZON_SKIP else b for b in range(256))
    n = HORIZON_SIDE * 4                     # blocks a side
    top = bytearray(n * n); typ = bytearray(n * n); paint = bytearray(n * n)
    for i in range((len(data) - dir_off) // DIR_ROW):
        x, z, o = struct.unpack_from('<iiQ', data, dir_off + i * DIR_ROW)
        bx = (x - HORIZON_ORIGIN) * 16; bz = (z - HORIZON_ORIGIN) * 16
        if not (0 <= bx < n and 0 <= bz < n):
            continue
        bands = []
        for _ in range(4):
            t, c, o = rle_band(data, o)
            bands.append((t.translate(skip), t, c))
        for lx in range(16):
            for lz in range(16):
                for cy in (3, 2, 1, 0):
                    solid, t, c = bands[cy]
                    base = lz * 16 + lx        # a band is stored CC(y,z,x): y is the slow axis
                    h = len(solid[base::256].rstrip(b'\0'))
                    if h:
                        k = (bz + lz) * n + bx + lx
                        v = (h - 1) * 256 + base
                        top[k] = cy * 16 + h; typ[k] = t[v]; paint[k] = c[v]
                        break
    out = bytearray(HORIZON_SIDE * HORIZON_SIDE * 3)
    for cz in range(HORIZON_SIDE):
        for cx in range(HORIZON_SIDE):
            ks = [(cz * 4 + dz) * n + cx * 4 + dx for dz in range(4) for dx in range(4)]
            h = sorted((top[k] for k in ks), reverse=True)[1]
            if not h:
                continue
            seen = {}
            for k in ks:
                if top[k] and h - 1 <= top[k] <= h:
                    key = (typ[k], paint[k])
                    seen[key] = seen.get(key, 0) + 1
            i = (cz * HORIZON_SIDE + cx) * 3
            out[i] = h
            out[i + 1], out[i + 2] = max(seen, key=seen.get)
    return bytes(out)


def horizon_png(cells):
    """8-bit RGB PNG, every row "Up"-filtered."""
    stride = HORIZON_SIDE * 3
    raw = bytearray(); prev = bytes(stride)
    for r in range(HORIZON_SIDE):
        row = cells[r * stride:(r + 1) * stride]
        raw.append(2)
        raw += bytes((a - b) & 255 for a, b in zip(row, prev))
        prev = row

    def chunk(tag, body):
        return struct.pack('>I', len(body)) + tag + body + struct.pack('>I', crc32(tag, body))
    ihdr = struct.pack('>IIBBBBB', HORIZON_SIDE, HORIZON_SIDE, 8, 2, 0, 0, 0)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', ihdr) + chunk(b'IDAT', zlib.compress(bytes(raw), 9)) + chunk(b'IEND', b'')


def horizon_png_cells(path):
    """The cells of a PNG horizon_png wrote (that one layout only)."""
    with open(path, 'rb') as f:
        d = f.read()
    if d[:8] != b'\x89PNG\r\n\x1a\n' or d[16:29] != struct.pack('>IIBBBBB', HORIZON_SIDE, HORIZON_SIDE, 8, 2, 0, 0, 0):
        die('%s is not a %d x %d RGB PNG' % (path, HORIZON_SIDE, HORIZON_SIDE))
    idat = b''; p = 8
    while p + 12 <= len(d):
        ln = struct.unpack_from('>I', d, p)[0]
        if d[p + 4:p + 8] == b'IDAT':
            idat += d[p + 8:p + 8 + ln]
        p += 12 + ln
    raw = zlib.decompress(idat)
    stride = HORIZON_SIDE * 3
    out = bytearray(); prev = bytes(stride)
    for r in range(HORIZON_SIDE):
        at = r * (stride + 1)
        if raw[at] != 2:
            die('%s: row %d is not Up-filtered (re-run bake-horizon)' % (path, r))
        prev = bytes((a + b) & 255 for a, b in zip(raw[at + 1:at + 1 + stride], prev))
        out += prev
    return bytes(out)


def verify_horizon(src, png):
    want = horizon_cells(src); got = horizon_png_cells(png)
    bad = sum(want[i:i + 3] != got[i:i + 3] for i in range(0, len(want), 3))
    print('verify-horizon: %d cells compared, %d differ -> %s' % (len(want) // 3, bad, 'OK' if not bad else 'FAILED'))
    return not bad


def palette_selftest(work):
    """K.1-2: the flag, the BLOCK_PALETTE rules verify enforces, the flag compaction (D13/D14)."""
    import shutil
    os.makedirs(work, exist_ok=True)
    src = [p for p, _ in make_fixtures(os.path.join(work, 'fx')) if p.endswith('f64-basic.eden')][0]
    e = Eden(src)
    key = (e.cols[0][0], e.cols[0][1])
    ok = True

    def check(cond, what):
        nonlocal ok
        print('  %-80s %s' % (what, 'ok' if cond else 'FAILED'))
        ok &= bool(cond)

    def fresh(name):
        p = os.path.join(work, name)
        convert(src, p, epoch=0, quiet=True)
        return p

    def probs(p):
        st = open_emod(p)
        v, w = st.verify(), list(st.warnings)
        st.close()
        return v, w

    def has(msgs, text):
        return any(text in m for m in msgs)

    def dies(fn):
        try:
            fn()
        except SystemExit:
            return True
        return False
    a = fresh('a.emod')
    before = open(a, 'rb').read()
    d0 = state_digest(a)
    check(compact(a, True, quiet=True) == [], 'flag compaction of a clean world finds no latent bytes')
    st = open_emod(a)
    check(st.flags == FH_FLAG_BLOCK_PALETTE and st.live(T_BLOCK_PALETTE) and st.decode(st.live(T_BLOCK_PALETTE)) ==
          palette_payload([]) and not st.verify(), 'flags bit 0 set, an empty BLOCK_PALETTE, verify clean')
    st.close()
    check(state_digest(a) != d0, 'the palette is part of the state digest once it exists')
    once = open(a, 'rb').read()
    compact(a, quiet=True)
    check(open(a, 'rb').read() == once, 'compacting a flag compaction reproduces it byte for byte')
    # K.1-4: the own-format export carries the palette as BPL1; converting it back gives the record and the flag
    x, a2 = os.path.join(work, 'x.eden'), os.path.join(work, 'x.emod')
    export(a, x, quiet=True)
    xe = Eden(x)
    check(trailer_find_palette(xe.trailer) == palette_payload([]), 'own-format export of a flagged world writes BPL1 = the record')
    convert(x, a2, epoch=0, quiet=True)
    st = open_emod(a2)
    check(st.flags == FH_FLAG_BLOCK_PALETTE and st.decode(st.live(T_BLOCK_PALETTE)) == palette_payload([]) and not st.verify(),
          'converting that export back: flagged, the same palette, verify clean')
    st.close()
    sig = trailer_build([(b'SGN1', 0, 1, [bytes(120)])], b'')
    v1 = palette_payload(PALETTE_FIXTURE_V1)
    with1 = trailer_put_palette(sig, v1)
    check(trailer_find_palette(with1) == v1 and trailer_put_palette(with1, None) == sig and trailer_put_palette(with1, v1) == with1,
          'BPL1 put/find/remove: appended after SGN1, removed back to the original bytes, replaced in place identically')
    check(trailer_put_palette(b'', None) == b'' and trailer_find_palette(trailer_put_palette(b'', v1)) == v1,
          'BPL1 alone: no trailer stays none; a BPL1-only trailer reads back')
    two = trailer_build([(b'SGN1', 0, 1, [bytes(120)])], b'')
    p2 = b''.join(with1[i + 4:i + 16] for i in range(0, len(with1), 16)).rstrip(b'\0')
    b1 = p2[p2.index(b'BPL1'):]
    dbl = b''.join(TRAILER_TAG + (b1 + b1 + bytes((-2 * len(b1)) % 12))[i:i + 12] for i in range(0, len(b1 * 2) + (-2 * len(b1)) % 12, 12))
    check(trailer_find_palette(dbl) is None and trailer_find_palette(b'\0' * 16) is None,
          'BPL1 twice, or a trailer that cannot be walked: no palette')
    check(converted_palette(palette_payload([(128, 2, 0, 'emod:unknown_129')])) is None and
          converted_palette(palette_payload([(129, 2, 0, 'emod:unknown_129')]), {129, 140}) ==
          palette_payload([(129, 2, 0, 'emod:unknown_129'), (140, 2, 0, 'emod:unknown_140')]),
          'converted_palette: another id\'s emod:unknown_* name refuses the BPL1; latent bytes are reserved')
    b = fresh('b.emod')
    open(b, 'r+b').write(file_header(e.bands, 0, 4)[:64])          # bit 2 (bit 1 is MB.1's small blocks)
    check(has(probs(b)[0], 'newer build'), 'any other FileHeader flag bit is still refused')
    open(b, 'r+b').write(file_header(e.bands, 0, FH_FLAG_BLOCK_PALETTE)[:64])
    check(has(probs(b)[0], 'no BLOCK_PALETTE'), 'flag without a record: invalid')
    b = fresh('b.emod')
    append_batch(b, palette=palette_payload(PALETTE_FIXTURE_V1))
    check(has(probs(b)[0], 'without FileHeader flags bit 0'), 'record without the flag: invalid')
    c = fresh('c.emod')
    compact(c, True, palette_payload(PALETTE_FIXTURE_V2), quiet=True)
    append_batch(c, palette=palette_payload(PALETTE_FIXTURE_V1))
    check(has(probs(c)[0], 'not a superset') and has(probs(c)[0], 'id 130 dropped'), 'a version that drops an entry: invalid (D8)')
    c = fresh('c.emod')
    compact(c, True, palette_payload(PALETTE_FIXTURE_V1), quiet=True)
    append_batch(c, palette=palette_payload([(128, 1, 8, 'emod:test_glow'), (129, 2, 0, 'stairs:oak')]))
    check(has(probs(c)[0], 'id 128 changed'), 'a version that changes an entry: invalid (D8)')
    unsorted = struct.pack('<II', PALETTE_VERSION, 2) + palette_entry(130, 2, 0, 'a:b') + palette_entry(129, 2, 0, 'a:c')
    for ents, why in (([(127, 2, 0, 'a:b')], '127 < 128'), (unsorted, 'not ascending'),
                      ([(128, 66, 0, 'a:b')], 'fallback type 66'), ([(128, 0, 0, 'a:b')], 'fallback type 0'),
                      ([(128, 2, 55, 'a:b')], 'fallback paint 55'), ([(128, 2, 0, 'eden:stone')], 'namespace:path'),
                      ([(128, 2, 0, 'Mod:x')], 'namespace:path'), ([(128, 2, 0, 'nocolon')], 'namespace:path'),
                      ([(128, 2, 0, 'a:b'), (129, 2, 0, 'a:b')], 'repeated'),
                      ([(128, 2, 0, 'a' * 25 + ':b')], 'namespace:path')):
        c = fresh('c.emod')
        pb = ents if isinstance(ents, bytes) else palette_payload(ents)
        check(dies(lambda: compact(c, True, pb, quiet=True)), 'compaction refuses a palette with %s' % why)
        c = fresh('c.emod')
        compact(c, True, quiet=True)
        append_batch(c, palette=pb)
        check(has(probs(c)[0], why), 'verify reports %s' % why)
    c = fresh('c.emod')
    compact(c, True, quiet=True)
    raw = bytearray(palette_payload([(128, 2, 0, 'a:b')])); raw[8 + 4 + 5] = ord('x')   # bytes after the NUL
    append_batch(c, palette=bytes(raw))
    check(has(probs(c)[0], 'NUL-padded'), 'verify reports a name with bytes after its NUL')
    h = fresh('h.emod')
    col = bytearray(e.column(e.cols[0])); col[5] = 131; col[4000] = 250
    append_batch(h, columns={key: bytes(col)})
    v, w = probs(h)
    check(not v and has(w, 'without the palette flag: [131, 250]'), 'unflagged bytes >= 128: a warning, not an error')
    hb = open(h, 'rb').read()
    check(dies(lambda: compact(h, True, palette_payload([(131, 2, 0, 'a:b')]), quiet=True)) and open(h, 'rb').read() == hb
          and not os.path.exists(h + '.compact'), 'a supplied id that is a latent byte is refused, file untouched (D13)')
    check(compact(h, True, palette_payload([(128, 2, 0, 'a:b')]), quiet=True) == [131, 250], 'the flag compaction finds 131, 250')
    st = open_emod(h)
    pal, _ = parse_palette(st.decode(st.live(T_BLOCK_PALETTE)))
    st.close()
    check(sorted(pal) == [128, 131, 250] and pal[131][2] == b'emod:unknown_131' and pal[250][:2] == (PALETTE_UNKNOWN_FALLBACK, 0),
          'they are reserved as emod:unknown_<id> (fallback stone) beside the supplied entry')
    col[6] = 200
    append_batch(h, columns={key: bytes(col)})
    v, w = probs(h)
    check(not v and has(w, 'no BLOCK_PALETTE entry (drawn as the missing block): [200]'), 'a flagged byte with no entry: a warning')
    shutil.rmtree(work)
    return ok


def reserved_selftest(work):
    """K.6-5a (C-4): compaction keeps the newest record of each reserved type, verbatim, after the singletons."""
    import shutil
    os.makedirs(work, exist_ok=True)
    src = make_fixtures(os.path.join(work, 'fx'))[0][0]
    p = os.path.join(work, 'r.emod')
    convert(src, p, epoch=0, quiet=True)
    append_batch(p, extra=[(200, C_ZSTD, b'old ' * 64, 0, 0, 0)])
    append_batch(p, extra=[(200, C_ZLIB, b'new ' * 64, 3, -2, 4), (15, C_NONE, b'x' * 8, 0, 0, 0)])
    before = open_emod(p)
    want = {t: (r.codec, r.mask, r.x, r.z, r.aux, bytes(before.buf[r.poff:r.poff + r.plen]))
            for t in (15, 200) for r in (before.live(t),)}
    d0 = state_digest_store(before)
    before.close()
    compact(p, quiet=True)
    after = open_emod(p)
    got = {t: (r.codec, r.mask, r.x, r.z, r.aux, bytes(after.buf[r.poff:r.poff + r.plen])) if r else None
           for t in (15, 200) for r in (after.live(t),)}
    order = [r.type for r in after.recs]
    ok = (got == want and len(after.history[('T', 200)]) == 1 and state_digest_store(after) == d0 and
          order.index(T_WORLD_HEADER) < order.index(15) < order.index(200) < order.index(T_COLUMN))
    after.close()
    once = open(p, 'rb').read()
    compact(p, quiet=True)
    ok = ok and open(p, 'rb').read() == once
    print('  the newest of each reserved type survives compaction verbatim, before the columns, idempotent: %s'
          % ('ok' if ok else 'FAILED'))
    shutil.rmtree(work)
    return ok


def moddata_selftest(work):
    """K.6-5: MOD_DATA's framing rules (EdenWorldStore.cpp mod_data_parse, same messages); verify clean on a good
    record, names the first broken rule of a bad one (65 entries, an entry over 64 KiB, a bad id, ids out of order,
    trailing bytes); compaction keeps either verbatim."""
    import shutil
    os.makedirs(work, exist_ok=True)
    src = make_fixtures(os.path.join(work, 'fx'))[0][0]
    p = os.path.join(work, 'm.emod')
    good = mod_data_payload([('wires', b'\x05' * 100), ('a_pack', b'')])
    ents, why = parse_mod_data(good)
    ok = why is None and ents == [('a_pack', b''), ('wires', b'\x05' * 100)]
    bad = [
        (mod_data_payload([('p%02d' % i, b'x') for i in range(65)]), 'MOD_DATA count 65 > 64'),
        (mod_data_payload([('big', b'x' * (MOD_DATA_ENTRY_MAX + 1))]), "MOD_DATA entry 0 ('big'): 65537 B > 65536"),
        (mod_data_payload([('Bad-Id', b'x')]), "MOD_DATA entry 0: id 'Bad-Id' breaks [a-z0-9_]{1,24}"),
        (struct.pack('<II', 1, 2) + struct.pack('<24sI', b'b', 0) + struct.pack('<24sI', b'a', 0),
         "MOD_DATA entry 1: id 'a' not after 'b' (ascending, distinct)"),
        (good + b'\0', 'MOD_DATA has 1 trailing byte(s) after entry 2'),
        (struct.pack('<II', 2, 0), 'MOD_DATA version 2 (this reader knows 1)'),
    ]
    for payload, want in bad:
        convert(src, p, epoch=0, quiet=True)
        append_batch(p, extra=[(T_MOD_DATA, C_ZSTD, payload, 0, 0, 0)])
        v = open_emod(p).verify()
        named = any(want in e and 'the game ignores this MOD_DATA' in e for e in v)
        before = open_emod(p)
        r0 = before.live(T_MOD_DATA)
        b0 = (r0.codec, r0.aux, bytes(before.buf[r0.poff:r0.poff + r0.plen]))
        before.close()
        compact(p, quiet=True)
        after = open_emod(p)
        r1 = after.live(T_MOD_DATA)
        kept = r1 is not None and (r1.codec, r1.aux, bytes(after.buf[r1.poff:r1.poff + r1.plen])) == b0
        after.close()
        if not (named and kept):
            print('  MOD_DATA bad case %r: named %s, kept %s; verify said %s' % (want, named, kept, v))
            ok = False
    convert(src, p, epoch=0, quiet=True)
    append_batch(p, extra=[(T_MOD_DATA, C_ZSTD, good, 0, 0, 0)])
    v = open_emod(p).verify()
    ok = ok and not v
    print('  MOD_DATA: a good record verifies clean, each broken rule is named, compaction keeps it verbatim: %s'
          % ('ok' if ok else 'FAILED %s' % v))
    shutil.rmtree(work)
    return ok


def places_bad():
    """Records that each break one rule, with what every reader says of them (EdenWorldStoreSelftest.cpp section_places)."""
    nan, one = float('nan'), ('A', 1.0, 2.0, 3.0, 0.0, 0.0, 0)
    good = places_payload([one])

    def with_(**k):
        f = dict(zip(('name', 'x', 'y', 'z', 'yaw', 'pitch', 'kind'), one), **k)
        return places_payload([tuple(f.values())])
    outside, view = 'PLACES entry 0: the position is outside any world', 'PLACES entry 0: the view is not two angles'
    name = 'PLACES entry 0: the name is empty, too long or not plain UTF-8'
    return [
        (good[:7], 'PLACES is 7 B, shorter than its 8-byte head'),
        (struct.pack('<II', 2, 0), 'PLACES version 2 (this reader knows 1)'),
        (good[:4] + b'\x41' + good[5:], 'PLACES count 65 > 64'),   # 65 whole ones are over the decode ceiling
        (good + b'\0', 'PLACES is 81 B; count 1 needs 80'),
        (with_(x=nan), outside), (with_(z=524288.0), outside), (with_(x=-1.0), outside), (with_(y=float('inf')), outside),
        (with_(yaw=nan), view), (with_(pitch=91.0), view),
        (good[:29] + b'\1' + good[30:], 'PLACES entry 0: reserved bytes are not 0'),
        (good[:79] + b'x', 'PLACES entry 0: name not NUL-padded'),
        (with_(name=''), name), (with_(name='x' * 48), name), (with_(name=b'\xff'), name), (with_(name='a\nb'), name),
    ]


def places_selftest(work):
    """BLD.8: PLACES' rules; verify clean on a good record and naming the broken rule of a bad one; compaction keeps either."""
    import shutil
    os.makedirs(work, exist_ok=True)
    src = make_fixtures(os.path.join(work, 'fx'))[0][0]
    p = os.path.join(work, 'p.emod')
    good = places_payload(PLACES_FIXTURE)
    ok = parse_places(good) == (PLACES_FIXTURE, None) and parse_places(places_payload([])) == ([], None)
    for payload, want in [(good, None)] + places_bad():
        convert(src, p, epoch=0, quiet=True)
        append_batch(p, extra=[(T_PLACES, C_ZSTD, payload, 0, 0, 0)])
        v = open_emod(p).verify()
        said = v == ([want + ' (the game ignores this PLACES)'] if want else [])
        compact(p, quiet=True)
        st = open_emod(p)
        r = st.live(T_PLACES)
        kept = r is not None and r.codec == C_ZSTD and st.decode(r) == payload
        st.close()
        if not (said and kept):
            print('  PLACES case %r: said %s, kept %s; verify said %s' % (want, said, kept, v))
            ok = False
    print('  PLACES: a good record verifies clean, each broken rule is named, compaction keeps it: %s' % ('ok' if ok else 'FAILED'))
    shutil.rmtree(work)
    return ok


def lighting_selftest(work):
    """LM.2: record 14 LIGHTING: an 8-byte raw record verifies clean and dumps; a wrong length or a zstd codec is named;
    compaction keeps it verbatim (an unknown mode byte included)."""
    import shutil
    os.makedirs(work, exist_ok=True)
    src = make_fixtures(os.path.join(work, 'fx'))[0][0]
    p = os.path.join(work, 'l.emod')
    convert(src, p, epoch=0, quiet=True)
    good = struct.pack('<HBBB3x', 1, 1, 1, 1)
    append_batch(p, extra=[(T_LIGHTING, C_NONE, good, 0, 0, 0)])
    ok = not open_emod(p).verify() and lighting_text(good) == 'new dawn chosen detector=1'
    ok &= lighting_text(struct.pack('<HBBB3x', 1, 7, 0, 1)).startswith('mode 7 (drawn as legacy)')
    ok &= lighting_text(good[:7]).startswith('7 B')
    compact(p, quiet=True)
    st = open_emod(p)
    r = st.live(T_LIGHTING)
    ok &= r is not None and r.codec == C_NONE and bytes(st.buf[r.poff:r.poff + r.plen]) == good and not st.verify()
    st.close()
    convert(src, p, epoch=0, quiet=True)
    append_batch(p, extra=[(T_LIGHTING, C_ZSTD, good, 0, 0, 0)])
    ok &= any('LIGHTING must be codec 0' in e for e in open_emod(p).verify())
    print('  LIGHTING: verify, dump text and compaction: %s' % ('ok' if ok else 'FAILED'))
    shutil.rmtree(work)
    return ok


# ================================================================== SMALL_BLOCKS self-test + fixture (MB.1)
SMALL_HALF_SLAB = (2, [2, 0] * 4, [0, 5] * 4)                     # a 1/2 stone slab: the bottom cells, painted 5 above
SMALL_QUARTER_TRIM = (4, [7] + [0] * 62 + [58], [12] + [0] * 63)  # one 1/4 wood cell (paint 12) and one 1/4 glass cell


def small_set_voxels(col, bands, cells_at, host=True):
    """`col` (full stride) with SMALL_HOST_TYPE paint 0 at each (lx, lz, y) (or stone 2 when `host` is False)."""
    c = bytearray(col)
    for lx, lz, y in cells_at:
        i = (y >> 4) * BAND + lx * 256 + lz * 16 + (y & 15)
        c[i], c[i + 4096] = (SMALL_HOST_TYPE, 0) if host else (2, 0)
    return bytes(c)


def small_fixture(path, quarter_types=(7, 58)):
    """The MB.1 fixture on top of a 256z `.emod` with >= 3 live columns: the flag compaction, then two batches. Batch 1:
    column A hosts at y 0 (1/2), 63 (1/4), 64 (1/2) and 255 (1/4); B two; C one; a new column N (6000, 6000) whose only
    content is three hosts. Batch 2: B's record superseded (a cell changed); C's host becomes stone, its record count 0.
    Returns {key: entries} of the live hosts (what every reader and every compaction must keep)."""
    compact(path, quiet=True, set_small_flag=True)
    st = open_emod(path)
    keys = [k for k, _ in sorted(st.columns().items(), key=lambda kv: kv[1].aux)][:3]
    bands = st.bands
    cols = {k: st.decode_live(('C',) + k)[1] for k in keys}
    masks = {k: st.columns()[k].mask for k in keys}
    st.close()
    full = {k: join_bands(masks[k], cols[k], bands) for k in keys}
    q = (4, [quarter_types[0]] + [0] * 62 + [quarter_types[1]], SMALL_QUARTER_TRIM[2])
    a, b, c = keys
    n = (6000, 6000)
    hosts = {a: {(0, 0, 0): SMALL_HALF_SLAB, (3, 4, 63): q, (3, 4, 64): SMALL_HALF_SLAB, (15, 15, 255): q},
             b: {(8, 8, 10): SMALL_HALF_SLAB, (8, 9, 10): q},
             c: {(1, 2, 3): SMALL_HALF_SLAB},
             n: {(5, 5, 100): SMALL_HALF_SLAB, (5, 6, 100): q, (5, 6, 101): SMALL_HALF_SLAB}}
    full[n] = bytes(bands * BAND)
    batch = {k: small_set_voxels(full[k], bands, hosts[k]) for k in hosts}
    append_batch(path, columns=batch, small={k: small_blocks_payload(small_hosts(hosts[k])) for k in hosts})
    b2 = dict(hosts[b])
    b2[(8, 9, 10)] = (4, [13] + q[1][1:], q[2])     # brick for the wood cell
    append_batch(path, columns={c: small_set_voxels(batch[c], bands, hosts[c], host=False)},
                 small={b: small_blocks_payload(small_hosts(b2)), c: small_blocks_payload([])})
    return {a: small_hosts(hosts[a]), b: small_hosts(b2), n: small_hosts(hosts[n])}


def small_selftest(work):
    """MB.1: SMALL_BLOCKS + FileHeader flags bit 1 (EdenWorldStore.cpp; --emod-selftest section `small`, the same cases)."""
    import shutil
    os.makedirs(work, exist_ok=True)
    ok = True

    def check(cond, what):
        nonlocal ok
        print('  %s: %s' % (what, 'ok' if cond else 'FAILED'))
        ok &= bool(cond)

    def live_hosts(p):
        st = open_emod(p)
        out = {k: st.decode_small(k)[1] for k in st.small()}
        st.close()
        return {k: v for k, v in out.items() if v}

    def verify_msgs(p):
        st = open_emod(p)
        v = st.verify()
        w = list(st.warnings)
        st.close()
        return v, w
    r = random.Random(1129)
    src = os.path.join(work, 's.eden')
    write_eden(src, 5, [((1200 + i, 1300), _column(r, 16, 5)) for i in range(3)], 400)
    p = os.path.join(work, 's.emod')
    convert(src, p, epoch=0, quiet=True)
    d0 = state_digest(p)
    check(DECODED_MAX[T_SMALL_BLOCKS] == 540676 and TYPE_NAMES[T_SMALL_BLOCKS] == 'SMALL_BLOCKS' and 15 not in TYPE_NAMES,
          'type 16 is SMALL_BLOCKS with a 540,676-byte decode ceiling; 15 stays reserved')
    # S1: a type-16 record in a file without bit 1 is ignored, reported, and dropped by compaction
    stray = os.path.join(work, 'stray.emod')
    shutil.copyfile(p, stray)
    append_batch(stray, small={(1200, 1300): small_blocks_payload(small_hosts({(0, 0, 0): SMALL_HALF_SLAB}))})
    st = open_emod(stray)
    v = st.verify()
    check(not st.small() and state_digest_store(st) == d0 and any('without FileHeader flags bit 1' in e for e in v),
          'S1: SMALL_BLOCKS without flags bit 1 is ignored (digest unchanged) and verify reports it')
    st.close()
    compact(stray, quiet=True)
    st = open_emod(stray)
    check(not st.small_all() and not st.verify() and state_digest_store(st) == d0, 'compaction drops it; verify clean')
    st.close()
    # the flag compaction, then hosts
    want = small_fixture(p)
    st = open_emod(p)
    check(st.flags == FH_FLAG_SMALL_BLOCKS, 'compact --set-small-flag sets bit 1 only')
    st.close()
    v, w = verify_msgs(p)
    check(not v and not w, 'hosts over two batches: verify clean, no warnings (%s)' % (v[:1] or w[:1]))
    got = live_hosts(p)
    check(got == want, 'every column reads its newest hosts; the count-0 column has none')
    st = open_emod(p)
    raw = {k: r.codec for k, r in st.small().items()}
    st.close()
    check(sorted(set(raw.values())) == [C_NONE, C_ZSTD], 'small records codec 0 (<= 64 B) and zstd (larger)')
    d1 = state_digest(p)
    check(d1 != d0, 'the hosts are part of the state digest')
    compact(p, quiet=True)
    st = open_emod(p)
    order = [(r.type, r.x, r.z) for r in st.recs]
    cols_by_ord = [k for k, _ in sorted(st.columns().items(), key=lambda kv: kv[1].aux)]
    sb_order = [(x, z) for t, x, z in order if t == T_SMALL_BLOCKS]
    first_sb = [t for t, _, _ in order].index(T_SMALL_BLOCKS)
    check(sb_order == [k for k in cols_by_ord if k in want] and
          max(i for i, (t, _, _) in enumerate(order) if t == T_COLUMN) < first_sb,
          'compaction: SMALL_BLOCKS after every COLUMN, in their order; the count-0 record dropped')
    st.close()
    check(live_hosts(p) == want and state_digest(p) == d1 and not verify_msgs(p)[0], 'compaction keeps every host; digest unchanged')
    once = open(p, 'rb').read()
    compact(p, quiet=True)
    check(open(p, 'rb').read() == once, 'compacting again reproduces it byte for byte')
    # S3: structural rules (the same messages as EdenWorldStore.cpp small_blocks_parse)
    ent = small_hosts({(0, 0, 0): SMALL_HALF_SLAB})[0]
    good = small_blocks_payload([ent])
    cases = [
        (good[:3], 'shorter than its 4-byte head'),
        (struct.pack('<HH', 2, 0), 'version 2'),
        (struct.pack('<HH', 1, 4097), 'count 4097 > 4096'),
        (struct.pack('<HH', 1, 2) + good[4:] + good[4:], 'pos 0 not after 0'),
        (good[:6] + b'\x03' + good[7:], 'n 3 is neither 2 nor 4'),
        (good[:7] + b'\x01' + good[8:], 'flags 1 (must be 0)'),
        (good + b'\0', '1 trailing byte(s) after entry 1'),
        (good[:-1], 'its cells run past the record'),
        (struct.pack('<HH', 1, 257) + b''.join(struct.pack('<HBB', pos, 2, 0) + bytes(16) for pos in sorted(
            ((i >> 4) & 15) << 12 | (i & 15) << 8 | (i >> 8) for i in range(257))), 'over 256 hosts in the chunk at y 0'),
    ]
    for payload, text in cases:
        _, why = parse_small_blocks(payload, 16)
        check(why and text in why, 'parse refuses: %s' % text)
    _, why = parse_small_blocks(small_blocks_payload([((0 << 12) | 64, 2, ent[2])]), 4)
    check(why and 'y 64 is above a 4-band world' in why, 'parse refuses: y 64 in a 4-band world')
    # a newest version that does not parse: verify names it, the reader falls back (damage)
    bad = os.path.join(work, 'bad.emod')
    shutil.copyfile(p, bad)
    k0 = sorted(want)[0]
    append_batch(bad, small={k0: good[:7] + b'\x01' + good[8:]})
    st = open_emod(bad)
    used, ents, back = st.decode_small(k0)
    v = st.verify()
    check(back == 1 and ents == want[k0] and any('does not parse' in e and 'fell back 1' in e for e in v),
          'a newest SMALL_BLOCKS that does not parse: fallback to the one before, verify names it')
    st.close()
    # S4 + S5
    s4 = os.path.join(work, 's4.emod')
    shutil.copyfile(p, s4)
    st = open_emod(s4)
    bands = st.bands
    col = join_bands(st.columns()[k0].mask, st.decode_live(('C',) + k0)[1], bands)
    st.close()
    col = bytearray(small_set_voxels(col, bands, [(9, 9, 9)]))
    col[0] = 2                                              # host (0,0,0) now sits on stone
    append_batch(s4, columns={k0: bytes(col)})
    v, _ = verify_msgs(s4)
    check(any('type 80 at (9,9,9) has no SMALL_BLOCKS entry' in e for e in v) and
          any('host (0,0,0): its voxel is type 2 paint 0, not 80 paint 0' in e for e in v), 'S4: pairing both ways')
    for cells, text, is_err in (
            ((2, [9] + [0] * 7, [0] * 8), 'cell 0 has type 9, which a small block cannot hold', True),
            ((2, [2] + [0] * 7, [55] + [0] * 7), 'cell 0 has paint 55 (over 54)', True),
            ((2, [0] * 8, [0] * 8), 'every cell is air', True),
            ((2, [2] * 8, [0] * 8), 'every cell is the same', False),
            ((4, [2 if (c >> 4) < 2 else 0 for c in range(64)], [0] * 64), 'a 1/4 host that could be stored as 1/2', False),
            ((2, [200, 0, 128] + [0] * 5, [0] * 8), None, False)):
        prob, warn = small_cells_problem(cells[0], bytes(cells[1]) + bytes(cells[2]))
        if text is None:
            check(not prob and not warn, 'S5: palette bytes (>= 128) are legal cells')
        else:
            check(text in (prob if is_err else warn) and not (warn if is_err else prob),
                  'S5 %s: %s' % ('error' if is_err else 'warning', text))
    check(all(small_cells_problem(2, bytes([t] + [0] * 7) + bytes(8))[0] for t in (9, 20, 22, 65, 71, 72, 73, 80, 81, 127)) and
          not any(small_cells_problem(2, bytes([t] + [0] * 7) + bytes(8))[0] for t in (1, 8, 12, 21, 58, 74, 112, 126)),
          'D9: TNT, a liquid, vines, fireworks, objects, the lamp, 80, block TNT and algae refused; cubes and grass allowed')
    # MB.2 (D2): export writes air at every host and changes nothing else: export(W) == export(R), R = W with its hosts
    # cleared in one appended batch (each host voxel (0, 0), an empty record per key); no type byte 80 in the output.
    w = os.path.join(work, 'w.emod')
    convert(src, w, epoch=0, quiet=True)
    live = small_fixture(w)
    rr = os.path.join(work, 'r.emod')
    shutil.copyfile(w, rr)
    st = open_emod(w)
    bands = st.bands
    cleared, empties = {}, {}
    for k in st.small():
        empties[k] = small_blocks_payload([])
        r0, data, _ = st.decode_live(('C',) + k)
        if data is None:
            continue
        c = bytearray(join_bands(r0.mask, data, bands))
        for b in range(bands):
            for i in range(b * BAND, b * BAND + 4096):
                if c[i] == SMALL_HOST_TYPE:
                    c[i] = c[i + 4096] = 0
        cleared[k] = bytes(c)
    st.close()
    append_batch(rr, columns=cleared, small=empties)
    sha_w = hashlib.sha256(open(w, 'rb').read()).hexdigest()
    ew, er = os.path.join(work, 'w.eden'), os.path.join(work, 'r.eden')
    export(w, ew, quiet=True)
    export(rr, er, quiet=True)
    e = Eden(ew)
    no80 = all(SMALL_HOST_TYPE not in e.column(cc)[b * BAND:b * BAND + 4096] for cc in e.cols for b in range(e.bands))
    check(files_equal(ew, er) and no80 and sum(len(v) for v in live.values()) > 0,
          'export drops every host to air: export(W) == export(hosts-cleared W), no type byte 80')
    check(hashlib.sha256(open(w, 'rb').read()).hexdigest() == sha_w and not open_emod(w).verify(),
          'export only reads the source (SHA-256 unchanged, verify clean)')
    shutil.rmtree(work)
    return ok


def ceiling_selftest():
    """QA.4: a record declaring more decoded bytes than its type's DECODED_MAX does not decode (the
    native --emod-selftest "decode ceilings" section is the same rule)."""
    st = Store.__new__(Store)
    def rec(t, aux, payload):
        r = Rec()
        r.off, r.type, r.codec, r.mask, r.aux, r.plen = 0, t, C_NONE, 0, aux, len(payload)
        st.buf = bytes(REC_HEADER) + payload
        return r
    def decodes(r):
        try:
            st.decode(r); return True
        except ValueError:
            return False
    ok = decodes(rec(T_CREATURES, MAX_SLOTS * ENT, bytes(MAX_SLOTS * ENT)))
    ok &= not decodes(rec(T_CREATURES, (MAX_SLOTS + 1) * ENT, bytes((MAX_SLOTS + 1) * ENT)))
    ok &= not decodes(rec(T_CREATURES, 1 << 30, bytes(64)))
    ok &= DECODED_MAX[T_SIGN_TRAILER] == 1 << 20 and DECODED_MAX[T_BLOCK_PALETTE] == 8 + 128 * 68
    ok &= DECODED_MAX.get(T_PROVENANCE, MAX_PAYLOAD) == MAX_PAYLOAD
    print('  400 slots decode, 401 and a 1 GiB claim do not: %s' % ('ok' if ok else 'FAILED'))
    return ok


def resync_tail(size, n):
    """QA.13: n bytes for the end of a `size`-byte file: a tag every 8 bytes, each record claiming the rest of
    the file (the audit's A3-05 input; --emod-selftest's resync_tail writes the same bytes)."""
    total = size + n
    return b''.join(TAG + struct.pack('<I', (total - c - 16) & 0xffffffff) for c in range(size, total - 7, 8)).ljust(n, b'\0')


def resync_expect(p, size):
    """The spec's rule restated: (charged, attempts, exhausted) for a resync_tail starting at p."""
    left, charged, attempts = resync_budget(size), 0, 0
    for q in range(p + 8, size - REC_HEADER + 1, 8):
        c = size - q
        if c > left:
            return charged, attempts, True
        left -= c; charged += c; attempts += 1
    return charged, attempts, False


def resync_selftest(work):
    """QA.13: a 4 MiB tail of tags opens in under 1 s, charged exactly what the rule says; a 16 KiB one (under the
    budget) reads as before. The native --emod-selftest "resync budget" section asserts the same."""
    need_zstd()
    src = make_fixtures(os.path.join(work, 'fixtures'))[0][0]
    base = os.path.join(work, 'base.emod')
    convert(src, base, epoch=0, quiet=True)
    blob = open(base, 'rb').read()
    s0 = state_digest(base)
    ok = True
    for n, out in ((16 << 10, False), (4 << 20, True)):
        p = os.path.join(work, 'tail.emod')
        open(p, 'wb').write(blob + resync_tail(len(blob), n))
        t0 = time.time()
        st = open_emod(p)
        dt = time.time() - t0
        want = resync_expect(len(blob), len(blob) + n)
        got = (st.resync_charged, st.resync_attempts, st.resync_out)
        good = (got == want and want[2] == out and st.resync_charged <= resync_budget(st.size) and dt < 1.0 and
                bool(st.damage) == out and st.tail_bytes == n and st.truncate_at == len(blob) and
                state_digest_store(st) == s0)
        st.close()
        print('  %d B tail: open %.0f ms, %d attempts, %d B charged, exhausted=%s: %s' % (
            n, dt * 1000, got[1], got[0], got[2], 'ok' if good else 'FAILED (want %s)' % (want,)))
        ok &= good
    import shutil
    shutil.rmtree(work)
    return ok


def selftest(work):
    ok = True
    for p, ident in make_fixtures(os.path.join(work, 'fixtures')):
        print('== ' + os.path.basename(p))
        e = Eden(p)
        if e.identical_expected() != ident:
            print('  fixture prediction wrong: expected identical=%s, tool says %s (%s)' % (ident, e.identical_expected(), e.notes))
            ok = False
        ok &= roundtrip(p, os.path.join(work, 'rt'), epoch=0)
        ok &= stream_matches(p, os.path.join(work, 'rt'))
        for codec in (C_ZLIB, C_NONE):
            m = os.path.join(work, 'rt', 'codec.emod')
            convert(p, m, codec=codec, epoch=0, quiet=True)
            b = os.path.join(work, 'rt', 'codec.eden')
            export(m, b, quiet=True)
            same = logical(p)[0] == logical(b)[0]
            if not same:
                print('  codec %s round trip FAILED' % CODEC_NAMES[codec]); ok = False
            os.remove(m); os.remove(b)
    print('== block palette (K.1-2)')
    ok &= palette_selftest(os.path.join(work, 'palette'))
    print('== reserved types survive compaction (K.6-5a)')
    ok &= reserved_selftest(os.path.join(work, 'reserved'))
    print('== MOD_DATA framing (K.6-5)')
    ok &= moddata_selftest(os.path.join(work, 'moddata'))
    print('== PLACES (BLD.8)')
    ok &= places_selftest(os.path.join(work, 'places'))
    print('== LIGHTING (LM.2)')
    ok &= lighting_selftest(os.path.join(work, 'lighting'))
    print('== SMALL_BLOCKS + flags bit 1 (MB.1)')
    ok &= small_selftest(os.path.join(work, 'small'))
    print('== decode ceilings (QA.4)')
    ok &= ceiling_selftest()
    print('== resync budget (QA.13)')
    ok &= resync_selftest(os.path.join(work, 'resync'))
    print('== corrupt gate')
    ok &= corrupt_gate(os.path.join(work, 'gate'))
    print('SELFTEST %s' % ('PASSED' if ok else 'FAILED'))
    return ok


# ================================================================== main
def main():
    argv = ['corrupt-gate' if a == '--corrupt-gate' else a for a in sys.argv[1:]]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    c = sub.add_parser('convert'); c.add_argument('world'); c.add_argument('-o')
    c.add_argument('--codec', choices=('zstd', 'zlib', 'none'), default='zstd'); c.add_argument('--epoch', type=int)
    c.add_argument('--stream', action='store_true'); c.add_argument('--name')
    c.add_argument('--chunk', type=int, default=1 << 20)
    dg = sub.add_parser('digest'); dg.add_argument('world')
    x = sub.add_parser('export'); x.add_argument('world'); x.add_argument('-o'); x.add_argument('--force', action='store_true')
    v = sub.add_parser('verify'); v.add_argument('world'); v.add_argument('--no-crc', action='store_true')
    d = sub.add_parser('dump'); d.add_argument('world'); d.add_argument('--records', action='store_true')
    cp = sub.add_parser('compact'); cp.add_argument('world'); cp.add_argument('--set-palette-flag', action='store_true')
    cp.add_argument('--set-small-flag', action='store_true')
    cp.add_argument('--palette-entry', action='append', default=[], metavar='ID:TYPE:PAINT:NAME')
    tr = sub.add_parser('trailer'); tr.add_argument('world'); tr.add_argument('--check', action='store_true')
    tr.add_argument('--records', action='store_true'); tr.add_argument('--diff')
    r = sub.add_parser('roundtrip'); r.add_argument('world'); r.add_argument('--work', default='emod-work')
    r.add_argument('--keep', action='store_true'); r.add_argument('--no-determinism', action='store_true')
    r.add_argument('--epoch', type=int)
    m = sub.add_parser('measure-order'); m.add_argument('world'); m.add_argument('--stride', type=int, default=1)
    f = sub.add_parser('fixtures'); f.add_argument('dir')
    fp = sub.add_parser('fixtures-pack'); fp.add_argument('dir')
    bk = sub.add_parser('bake-default'); bk.add_argument('world'); bk.add_argument('-o')
    bk.add_argument('--level', type=int, default=19); bk.add_argument('--epoch', type=int)
    vd = sub.add_parser('verify-default'); vd.add_argument('eden'); vd.add_argument('emod')
    bh = sub.add_parser('bake-horizon'); bh.add_argument('world'); bh.add_argument('-o', default='media/horizon/eden-4.png')
    vh = sub.add_parser('verify-horizon'); vh.add_argument('eden'); vh.add_argument('png')
    ho = sub.add_parser('hostile'); ho.add_argument('world'); ho.add_argument('kind')
    s = sub.add_parser('selftest'); s.add_argument('--work', default='emod-work')
    g = sub.add_parser('corrupt-gate'); g.add_argument('--no-crc', action='store_true'); g.add_argument('--work', default='emod-work')
    a = ap.parse_args(argv)
    codec = {'zstd': C_ZSTD, 'zlib': C_ZLIB, 'none': C_NONE}
    if a.cmd == 'bake-default':
        bake_default(a.world, a.o or os.path.splitext(a.world)[0] + '.emod', a.level, a.epoch)
    elif a.cmd == 'verify-default':
        sys.exit(0 if verify_default(a.eden, a.emod) else 1)
    elif a.cmd == 'bake-horizon':
        png = horizon_png(horizon_cells(a.world))
        os.makedirs(os.path.dirname(a.o) or '.', exist_ok=True)
        with open(a.o, 'wb') as f:
            f.write(png)
        print('baked %s -> %s: %d bytes' % (a.world, a.o, len(png)))
    elif a.cmd == 'verify-horizon':
        sys.exit(0 if verify_horizon(a.eden, a.png) else 1)
    elif a.cmd == 'convert':
        if a.stream:
            if a.world == '-' and not a.o:
                die('convert --stream from stdin needs -o')
            stem = a.world[:-3] if a.world.endswith('.gz') else a.world
            convert_stream(a.world, a.o or os.path.splitext(stem)[0] + '.emod', codec[a.codec], a.epoch, a.name,
                           chunk=a.chunk)
        else:
            if a.name:
                die('--name is only for convert --stream')
            convert(a.world, a.o or os.path.splitext(a.world)[0] + '.emod', codec[a.codec], a.epoch)
    elif a.cmd == 'digest':
        print(state_digest(a.world))
    elif a.cmd == 'export':
        export(a.world, a.o or os.path.splitext(a.world)[0] + '.export.eden', a.force)
    elif a.cmd == 'verify':
        sys.exit(verify_cmd(a.world, not a.no_crc))
    elif a.cmd == 'dump':
        dump(a.world, a.records)
    elif a.cmd == 'compact':
        need_zstd()
        ents = [parse_entry_arg(e) for e in a.palette_entry]
        compact(a.world, a.set_palette_flag, palette_payload(ents) if ents else None, set_small_flag=a.set_small_flag)
    elif a.cmd == 'hostile':
        need_zstd()
        hostile(a.world, a.kind)
    elif a.cmd == 'trailer':
        sys.exit(0 if trailer_cmd(a.world, a.check, a.records, a.diff) else 1)
    elif a.cmd == 'roundtrip':
        sys.exit(0 if roundtrip(a.world, a.work, a.keep, not a.no_determinism, a.epoch) else 1)
    elif a.cmd == 'measure-order':
        measure_order(a.world, a.stride)
    elif a.cmd == 'fixtures':
        for p, ident in make_fixtures(a.dir):
            print('%s (export byte-identical: %s)' % (p, ident))
    elif a.cmd == 'fixtures-pack':
        need_zstd()
        fixtures_pack(a.dir)
    elif a.cmd == 'selftest':
        sys.exit(0 if selftest(a.work) else 1)
    elif a.cmd == 'corrupt-gate':
        sys.exit(0 if corrupt_gate(a.work, not a.no_crc) else 2)


if __name__ == '__main__':
    main()
