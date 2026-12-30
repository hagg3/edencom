// BaseSelftest_native.cpp — G.2b-0: `eden_native --base-selftest --docs=<dir>`, the cross-target contract
// for the de-ObjC replacement layer (WORKING/de-objc-plan-2026-10-24.md section 4.1): strf, eden_cstr_copy
// and the path helpers against the Apple vectors measured in section 6.1, EdenFile's modes and a >4 GiB
// round trip, eden_fs_*, eden_bundle_path, and the flat prefs store. Exit 0 = all passed.
#include "../../../Classes/StrUtil.h"
#include "../../../port/src/shim/foundation/eden_base.h"
#include "../../../port/src/shim/foundation/eden_fs.h"
#include "../../../port/src/shim/foundation/eden_prefs.h"
#include "../../../port/src/shim/foundation/platform_shims.h"

#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#if !defined(_WIN32)
#include <sys/resource.h>   // RLIMIT_FSIZE (QA.17)
#endif
#if defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

extern "C" {   // port/src/seam/WindowState_native.cpp (UX.5)
int  eden_window_prefs_load(int* x, int* y, int* w, int* h);
void eden_window_prefs_save(int x, int y, int w, int h);
int  eden_window_size_ok(int w, int h);
}

namespace {
int g_fail = 0, g_n = 0;
#define CHECK(c) do { ++g_n; if (!(c)) { ++g_fail; fprintf(stderr, "base-selftest FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

void test_strings() {
    CHECK(strf("%s/%s", "docs", "w") == "docs/w");
    CHECK(strf("%d-%05.1f", 7, 2.5) == "007-0002.5" || strf("%d-%05.1f", 7, 2.5) == "7-002.5");
    std::string big(1000, 'x');
    CHECK(strf("%s!", big.c_str()) == big + "!");               // past the 256-byte fast path
    CHECK(strf("%s", "(null)") == "(null)");

    char b[33];
    memset(b, 'Z', sizeof b);
    CHECK(eden_cstr_copy(b, 33, std::string(32, 'a')) && strlen(b) == 32);          // exactly 32: fits
    memset(b, 'Z', sizeof b);
    CHECK(!eden_cstr_copy(b, 33, std::string(33, 'a')) && b[0] == 0 && b[1] == 'Z'); // 33: empty, rest untouched
    memset(b, 'Z', sizeof b);
    CHECK(!eden_cstr_copy(b, 33, std::string(40, 'a')) && b[0] == 0);               // genhash-length
    char n[49];
    CHECK(!eden_cstr_copy(n, 49, std::string(60, 'n')) && n[0] == 0);               // 60-byte name
    char e[6];
    memset(e, 'Z', sizeof e);
    std::string eacute5;
    for (int i = 0; i < 5; ++i) eacute5 += "\xC3\xA9";
    CHECK(!eden_cstr_copy(e, 6, eacute5) && e[0] == 0 && e[1] == 'Z');              // 10 bytes in 6
    CHECK(!eden_cstr_copy(e, 0, "x"));

    CHECK(path_ext("x.eden.gz") == "gz");
    CHECK(path_ext("noext").empty());
    CHECK(path_ext("dir.d/noext").empty());
    CHECK(path_ext(".hidden").empty());
    CHECK(path_ext("w.emod") == "emod");
    CHECK(!path_has_suffix("abc", ""));
    CHECK(path_has_suffix("w.emod", ".emod") && !path_has_suffix("emod", ".emod"));
    CHECK(path_strip_ext("a/b/w.eden") == "a/b/w");
    CHECK(path_strip_ext("noext") == "noext");
    CHECK(path_last("a/b/w.eden") == "w.eden");
    CHECK(path_last("w") == "w");
    CHECK(path_last("a/b/") == "b");
    // utf8_valid against Apple's stringWithUTF8String (TESTERS/g2b2/probes/utf8.mm, macOS 15.7.7).
    CHECK(utf8_valid("abc") && utf8_valid("\xc3\xa9") && utf8_valid("\xf4\x8f\xbf\xbf") && utf8_valid("\xf0\x9f\x98\x80"));
    CHECK(utf8_valid("\xef\xbb\xbf" "a") && utf8_valid("\xef\xbf\xbf") && utf8_valid(""));
    CHECK(!utf8_valid("\xc0\xaf") && !utf8_valid("\xe0\x80\xaf") && !utf8_valid("\xed\xa0\x80"));
    CHECK(!utf8_valid("\xf4\x90\x80\x80") && !utf8_valid("\xf5\x80\x80\x80") && !utf8_valid("\xe2\x82") && !utf8_valid("\x80"));
}

// K.0w-1: no-replace move, mkdir -p, rm -rf, mtime, dir fsync
void test_moves(const std::string& t) {
    CHECK(eden_fs_make_dirs(t + "/a/b/c") && eden_fs_is_dir(t + "/a/b/c") && eden_fs_make_dirs(t + "/a/b/c"));
    CHECK(!eden_fs_make_dirs(""));
    CHECK(eden_fs_create_empty(t + "/x") && eden_fs_create_empty(t + "/y"));
    CHECK(!eden_fs_move_new(t + "/x", t + "/y") && eden_fs_exists(t + "/x"));            // target exists: refused, source kept
    CHECK(eden_fs_move_new(t + "/x", t + "/z") && !eden_fs_exists(t + "/x") && eden_fs_exists(t + "/z"));
    CHECK(!eden_fs_move_new(t + "/missing", t + "/w"));
    CHECK(eden_fs_move_new(t + "/a", t + "/a2") && eden_fs_is_dir(t + "/a2/b/c") && !eden_fs_exists(t + "/a"));   // a directory
    CHECK(!eden_fs_move_new(t + "/a2", t + "/y"));
    CHECK(eden_fs_mtime(t + "/y") > 1000000000LL && eden_fs_mtime(t + "/nope") == -1);
    CHECK(eden_fs_sync_dir(t));
    CHECK(eden_fs_create_empty(t + "/a2/b/f"));
    CHECK(eden_fs_remove_tree(t) && !eden_fs_exists(t) && eden_fs_remove_tree(t));       // a missing path is already gone
}

void test_files(const std::string& dir) {
    const std::string f = dir + "/f.bin";
    CHECK(EdenFile::openRead(dir + "/missing") == nullptr);          // Apple: null on a miss
    CHECK(EdenFile::openUpdate(dir + "/missing") == nullptr);
    CHECK(EdenFile::openWrite(dir + "/missing") == nullptr);
    CHECK(!eden_fs_exists(dir + "/missing"));
    CHECK(eden_fs_create_empty(f) && eden_fs_size(f) == 0);

    EdenFile* w = EdenFile::openWrite(f);
    CHECK(w != nullptr);
    if (w) {
        const char a[] = "hello world";
        CHECK(w->write(a, 11));
        CHECK(w->tell() == 11 && w->seek(6));
        std::vector<uint8_t> v = w->read(5);
        CHECK(v.size() == 5 && memcmp(v.data(), "world", 5) == 0);
        CHECK(w->read(5).empty());                                   // at EOF
        CHECK(w->seekEnd() == 11);
        CHECK(w->truncate(5) && eden_fs_size(f) == 5);
        delete w;
    }
    EdenFile* r = EdenFile::openRead(f);
    CHECK(r != nullptr);
    if (r) { char b[8] = {0}; CHECK(r->read(b, 8) == 5 && memcmp(b, "hello", 5) == 0); delete r; }

    // A sparse file past 4 GiB (where the filesystem allows): write 4 bytes at 5 GiB, read them back.
    const long long off = 5LL * 1024 * 1024 * 1024;
    EdenFile* u = EdenFile::openUpdate(f);
    if (u && u->seek(off) && u->write("tail", 4)) {
        CHECK(u->seekEnd() == off + 4);
        CHECK(u->seek(off));
        char b[4] = {0};
        CHECK(u->read(b, 4) == 4 && memcmp(b, "tail", 4) == 0);
        CHECK(u->truncate(5) && eden_fs_size(f) == 5);
    } else {
        fprintf(stderr, "base-selftest: note: no sparse >4 GiB file here, leg skipped\n");
    }
    delete u;

    // eden_fs_*
    const std::string sub = dir + "/sub";
    CHECK(eden_fs_make_dir(sub) && eden_fs_is_dir(sub) && !eden_fs_is_dir(f));
    CHECK(eden_fs_copy(f, sub + "/b") && eden_fs_size(sub + "/b") == 5);
    CHECK(eden_fs_create_empty(sub + "/a") && eden_fs_create_empty(sub + "/c"));
    std::vector<std::string> l = eden_fs_list(sub);
    CHECK(l.size() == 3 && l[0] == "a" && l[1] == "b" && l[2] == "c");
    CHECK(eden_fs_move(sub + "/b", sub + "/c") && eden_fs_size(sub + "/c") == 5 && !eden_fs_exists(sub + "/b"));
    CHECK(eden_fs_remove(sub + "/a") && eden_fs_remove(sub + "/c") && eden_fs_remove(sub) && !eden_fs_exists(sub));
    CHECK(!eden_fs_remove(sub));
    CHECK(eden_fs_size(sub) == -1);
    CHECK(eden_fs_remove(f));

    test_moves(dir + "/k0w");
    eden_fs_test_no_renameat2 = true;    // the fallback for a filesystem without RENAME_NOREPLACE (Linux, Android)
    test_moves(dir + "/k0w");
    eden_fs_test_no_renameat2 = false;
#if defined(__linux__) && defined(SYS_renameat2)   // which of the two this filesystem really takes
    const std::string a = dir + "/ra", b = dir + "/rb";
    CHECK(eden_fs_create_empty(a));
    const bool atomic = syscall(SYS_renameat2, AT_FDCWD, a.c_str(), AT_FDCWD, b.c_str(), 1u /*RENAME_NOREPLACE*/) == 0;
    printf("base-selftest: renameat2(RENAME_NOREPLACE) %s\n", atomic ? "works here" : strerror(errno));
    eden_fs_remove(a);
    eden_fs_remove(b);
#endif
}

#if defined(_WIN32)
extern "C" __declspec(dllimport) unsigned int __stdcall GetACP(void);   // by hand: windows.h stays out (BOOL clash)
#endif

// FX-3: non-ASCII paths go through every eden_fs call as UTF-8, and a path that is not UTF-8 is a miss,
// never std::terminate (fs::u8path throws on Windows).
void test_utf8_paths(const std::string& dir) {
#if defined(_WIN32)
    CHECK(GetACP() == 65001);   // the embedded manifest (native/windows/eden_native.manifest) made the ANSI code page UTF-8
#endif
    const std::string name = "caf\xc3\xa9-\xe4\xb8\x96\xe7\x95\x8c", f = dir + "/" + name + ".bin";
    CHECK(eden_fs_create_empty(f) && eden_fs_exists(f) && eden_fs_size(f) == 0 && eden_fs_mtime(f) > 0);
    if (FILE* a = eden_fs_fopen(f, "ab")) { CHECK(fwrite("abc", 1, 3, a) == 3); fclose(a); } else CHECK(!"eden_fs_fopen ab");
    CHECK(eden_fs_size(f) == 3);
    bool listed = false;
    for (const std::string& n : eden_fs_list(dir)) listed = listed || n == name + ".bin";
    CHECK(listed);
    CHECK(eden_fs_make_dirs(dir + "/" + name + "/sub") && eden_fs_is_dir(dir + "/" + name + "/sub"));
    CHECK(eden_fs_remove_tree(dir + "/" + name) && !eden_fs_exists(dir + "/" + name));
    CHECK(eden_fs_remove(f) && !eden_fs_exists(f));
    const std::string bad = dir + "/\xff\xfe-not-utf8";
    CHECK(!eden_fs_exists(bad) && eden_fs_size(bad) == -1 && eden_fs_mtime(bad) == -1);
    CHECK(EdenFile::openRead(bad) == nullptr && eden_fs_fopen(bad, "rb") == nullptr);
}

void test_bundle() {
    CHECK(eden_bundle_path("no-such-asset.zzz").empty());           // Apple: nil on a miss, not a guess
    CHECK(eden_bundle_path("").empty());
    CHECK(eden_path_is_absolute("/a/b.png") && !eden_path_is_absolute("b.png") && !eden_path_is_absolute(""));
#if defined(_WIN32)
    CHECK(eden_path_is_absolute("C:\\Users\\x.png") && eden_path_is_absolute("D:/x.png") && eden_path_is_absolute("\\\\srv\\x"));
#endif
    const std::string root = eden_platform_bundle_root();
    for (const std::string& name : eden_fs_list(root)) {            // any regular file at the bundle root hits
        if (eden_fs_is_dir(root + "/" + name) || name[0] == '.') continue;
        CHECK(eden_bundle_path(name) == root + "/" + name);
        return;
    }
    fprintf(stderr, "base-selftest: note: bundle root has no plain file, hit leg skipped\n");
}

void test_prefs(const std::string& dir) {
    const std::string p = dir + "/prefs";
    eden_prefs_reset_for_test(p.c_str());
    CHECK(!eden_prefs_has("a") && eden_prefs_get_int("a", 42) == 42 && eden_prefs_get_str("a") == nullptr);
    eden_prefs_set_int("a", -7);
    eden_prefs_set_str("s", "hello");
    std::string huge(64 * 1024, 'q');
    eden_prefs_set_str("huge", huge.c_str());
    std::string bytes;
    for (int c = 1; c < 256; ++c) if (c != '\t' && c != '\n' && c != '\r') bytes.push_back((char)c);
    eden_prefs_set_str("bytes", bytes.c_str());                     // c < 256 incl. 0x1F (console history's join)
    CHECK(eden_prefs_type("a") == 1 && eden_prefs_type("s") == 2 && eden_prefs_get_int("s", 9) == 9);

    eden_prefs_reset_for_test(p.c_str());                           // forget memory, re-read the file
    CHECK(eden_prefs_get_int("a", 0) == -7);
    CHECK(eden_prefs_get_str("s") && std::string(eden_prefs_get_str("s")) == "hello");
    CHECK(eden_prefs_get_str("huge") && std::string(eden_prefs_get_str("huge")) == huge);   // not split at 1 KB
    CHECK(eden_prefs_get_str("bytes") && std::string(eden_prefs_get_str("bytes")) == bytes);
    eden_prefs_set_int("a", 1);
    eden_prefs_reset_for_test(p.c_str());
    CHECK(eden_prefs_get_int("a", 0) == 1);
    eden_prefs_reset_for_test(nullptr);
    eden_fs_remove(p);
    eden_fs_remove(p + ".tmp");
}

// UX.5 (I8): the remembered window rectangle round-trips through prefs, and a size this build
// would not have allowed (narrower than 1.2:1, under the minimum) is not believed.
void test_window_prefs(const std::string& dir) {
    const std::string p = dir + "/window-prefs.txt";
    eden_prefs_reset_for_test(p.c_str());
    int x = 0, y = 0, w = 0, h = 0;
    CHECK(!eden_window_prefs_load(&x, &y, &w, &h));                 // nothing stored
    eden_window_prefs_save(-40, 25, 1280, 720);
    eden_prefs_reset_for_test(p.c_str());                           // forget memory, re-read the file
    CHECK(eden_window_prefs_load(&x, &y, &w, &h) && x == -40 && y == 25 && w == 1280 && h == 720);
    CHECK(eden_window_size_ok(1136, 640) && eden_window_size_ok(3440, 1440));
    CHECK(!eden_window_size_ok(375, 667) && !eden_window_size_ok(500, 400) && !eden_window_size_ok(700, 700));
    eden_window_prefs_save(0, 0, 375, 667);                         // a portrait rectangle
    eden_prefs_reset_for_test(p.c_str());
    CHECK(!eden_window_prefs_load(&x, &y, &w, &h));
    eden_prefs_reset_for_test(nullptr);
    eden_fs_remove(p);
    eden_fs_remove(p + ".tmp");
}

// QA.17 (A2-08): a prefs write that cannot finish (a full disk, in process: RLIMIT_FSIZE below the new
// file's size, SIGXFSZ ignored so the write gets EFBIG) leaves the old file byte for byte, and no .tmp.
// The old flush renamed its unchecked short scratch file over the good one. The in-memory value stays.
void test_prefs_full_disk(const std::string& dir) {
#if defined(_WIN32)
    (void)dir;
    printf("base-selftest: SKIP prefs under a file-size limit (no RLIMIT_FSIZE on Windows)\n");
#else
    const std::string p = dir + "/prefs-full.txt";
    eden_prefs_reset_for_test(p.c_str());
    for (int i = 0; i < 64; ++i) eden_prefs_set_int(strf("key%02d", i).c_str(), i * 3);
    eden_prefs_set_str("s", "kept");
    const long long before = eden_fs_size(p);
    std::string old;
    if (FILE* f = fopen(p.c_str(), "rb")) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) old.append(buf, n);
        fclose(f);
    }
    CHECK(before > 512 && (long long)old.size() == before);
    void (*oldSig)(int) = signal(SIGXFSZ, SIG_IGN);
    struct rlimit lim0, lim;
    getrlimit(RLIMIT_FSIZE, &lim0);
    lim = lim0;
    lim.rlim_cur = (rlim_t)(before / 2);   // the rewrite gets half-way: the old code's truncation
    const bool limited = setrlimit(RLIMIT_FSIZE, &lim) == 0;
    eden_prefs_set_str("s", "new value that must not reach the disk");   // no printing in the window
    setrlimit(RLIMIT_FSIZE, &lim0);
    signal(SIGXFSZ, oldSig);
    CHECK(limited);
    CHECK(eden_prefs_get_str("s") && std::string(eden_prefs_get_str("s")) == "new value that must not reach the disk");
    std::string now;
    if (FILE* f = fopen(p.c_str(), "rb")) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) now.append(buf, n);
        fclose(f);
    }
    CHECK(now == old);                                              // the good file, untouched
    CHECK(!eden_fs_exists(p + ".tmp"));                             // and no scratch left behind
    eden_prefs_reset_for_test(p.c_str());                           // what the next launch reads
    CHECK(eden_prefs_get_int("key63", 0) == 189 && eden_prefs_get_str("s") && std::string(eden_prefs_get_str("s")) == "kept");
    // eden_fs_write_atomic directly: a write that fits replaces; one that doesn't leaves the target.
    const std::string q = dir + "/atomic.txt";
    CHECK(eden_fs_write_atomic(q, "first", 5) && eden_fs_size(q) == 5);
    std::string big(4096, 'x');
    signal(SIGXFSZ, SIG_IGN);
    setrlimit(RLIMIT_FSIZE, &lim);
    const bool wrote = eden_fs_write_atomic(q, big.data(), big.size());
    setrlimit(RLIMIT_FSIZE, &lim0);
    signal(SIGXFSZ, oldSig);
    CHECK(!wrote && eden_fs_size(q) == 5 && !eden_fs_exists(q + ".tmp"));
    CHECK(eden_fs_write_atomic(q, big.data(), big.size()) && eden_fs_size(q) == 4096);
    eden_prefs_reset_for_test(nullptr);
    eden_fs_remove(p);
    eden_fs_remove(q);
#endif
}
}  // namespace

extern "C" int eden_base_selftest_run(const char* workDir) {
    if (!workDir || !*workDir) { fprintf(stderr, "base-selftest: needs --docs=<absolute dir>\n"); return 1; }
    eden_fs_make_dir(workDir);
    const std::string dir = std::string(workDir) + "/base-selftest";
    eden_fs_make_dir(dir);
    test_strings();
    test_files(dir);
    test_utf8_paths(dir);
    test_bundle();
    test_prefs(dir);
    test_window_prefs(dir);
    test_prefs_full_disk(dir);
    eden_fs_remove(dir);
    printf("base-selftest: %d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
