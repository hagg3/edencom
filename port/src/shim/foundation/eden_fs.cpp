// eden_fs.cpp — G.2b-0. See eden_fs.h. The bodies of EdenFile are the fopen-backed NSFileHandle.mm
// ones (proven on Linux/Windows since Stage 3) minus the backups, with Apple's null-on-miss opens.
#include "eden_fs.h"
#include "platform_shims.h"   // eden_fseek64/eden_ftell64, eden_platform_bundle_root

#include <algorithm>
#include <cctype>    // eden_path_is_absolute (Windows drive letters)
#include <cstring>
#include <unordered_map>
#if defined(_WIN32)
#include <filesystem>
#include <system_error>
#include <io.h>      // _chsize_s, _fileno
#include <sys/stat.h>  // _wstat64
#else
// POSIX, not std::filesystem: that is unavailable below iOS 13; kept POSIX because it is the engine's established idiom.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>     // renamex_np (Apple)
#include <sys/syscall.h>   // SYS_renameat2 (Linux)
#include <sys/stat.h>
#include <unistd.h>  // ftruncate
#endif

// ---- the few primitives everything below is built from ------------------------------------
#if defined(_WIN32)
namespace fs = std::filesystem;
// FX-3: every path the engine holds is UTF-8. fs::u8path throws on bytes that are not (a path built from
// an ANSI getenv/argv on a pre-1903 Windows, or a hostile name), and an exception escaping a file call is
// std::terminate. An unconvertible path is an empty fs::path instead: every call below then fails the way
// a missing file does.
static fs::path P(const std::string& s) {
    try { return fs::u8path(s); }
    catch (...) {
        static bool said = false;
        if (!said) { said = true; fprintf(stderr, "eden_fs: a path is not valid UTF-8; treated as missing\n"); }
        return fs::path();
    }
}

static bool x_exists(const std::string& p) { std::error_code ec; return fs::exists(P(p), ec); }
static bool x_is_dir(const std::string& p) { std::error_code ec; return fs::is_directory(P(p), ec); }
static bool x_is_file(const std::string& p) { std::error_code ec; return fs::is_regular_file(P(p), ec); }
static bool x_remove(const std::string& p) { std::error_code ec; return fs::remove(P(p), ec) && !ec; }
static bool x_rename(const std::string& a, const std::string& b) { std::error_code ec; fs::rename(P(a), P(b), ec); return !ec; }
static bool x_copy(const std::string& a, const std::string& b) {
    std::error_code ec;
    return fs::copy_file(P(a), P(b), fs::copy_options::overwrite_existing, ec) && !ec;
}
static bool x_mkdir(const std::string& p) { std::error_code ec; fs::create_directory(P(p), ec); return fs::is_directory(P(p), ec); }
static long long x_size(const std::string& p) { std::error_code ec; auto n = fs::file_size(P(p), ec); return ec ? -1 : (long long)n; }
static std::vector<std::string> x_list(const std::string& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(P(dir), ec), end; !ec && it != end; it.increment(ec))
        try { auto u = it->path().filename().u8string(); out.emplace_back(u.begin(), u.end()); }   // C++20: u8string() is std::u8string
        catch (...) {}   // FX-3: a name with no UTF-8 form (an unpaired surrogate) is skipped, never std::terminate
    return out;
}
#else
static bool x_exists(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; }
static bool x_is_dir(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }
static bool x_is_file(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode); }
static bool x_remove(const std::string& p) { return remove(p.c_str()) == 0; }   // file or empty directory, like fs::remove
static bool x_rename(const std::string& a, const std::string& b) { return rename(a.c_str(), b.c_str()) == 0; }
static bool x_copy(const std::string& a, const std::string& b) {
    FILE* in = fopen(a.c_str(), "rb");
    if (!in) return false;
    FILE* out = fopen(b.c_str(), "wb");
    if (!out) { fclose(in); return false; }
    char buf[64 * 1024];
    bool ok = true;
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0)
        if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
    if (ferror(in)) ok = false;
    fclose(in);
    if (fclose(out) != 0) ok = false;
    return ok;
}
static bool x_mkdir(const std::string& p) { mkdir(p.c_str(), 0777); return x_is_dir(p); }
static long long x_size(const std::string& p) {
    struct stat st;
    return (stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode)) ? (long long)st.st_size : -1;
}
static std::vector<std::string> x_list(const std::string& dir) {
    std::vector<std::string> out;
    if (DIR* d = opendir(dir.c_str())) {
        while (const dirent* e = readdir(d))
            if (std::strcmp(e->d_name, ".") != 0 && std::strcmp(e->d_name, "..") != 0) out.push_back(e->d_name);
        closedir(d);
    }
    return out;
}
#endif

static FILE* open_existing(const std::string& path, const char* mode) {
    if (!x_exists(path) || x_is_dir(path)) return nullptr;   // fopen "r+b" on a dir can succeed on POSIX
    return eden_fs_fopen(path, mode);
}

EdenFile* EdenFile::openRead(const std::string& path) {
    FILE* fp = open_existing(path, "rb");
    return fp ? new EdenFile(fp) : nullptr;
}
EdenFile* EdenFile::openUpdate(const std::string& path) {
    FILE* fp = open_existing(path, "r+b");
    return fp ? new EdenFile(fp) : nullptr;
}
EdenFile* EdenFile::openWrite(const std::string& path) { return openUpdate(path); }

EdenFile::~EdenFile() { close(); }
void EdenFile::close() { if (fp_) { fclose(fp_); fp_ = nullptr; } }

bool EdenFile::seek(long long offset) { return fp_ && eden_fseek64(fp_, offset, SEEK_SET) == 0; }
long long EdenFile::seekEnd() {
    if (!fp_ || eden_fseek64(fp_, 0, SEEK_END) != 0) return -1;
    return eden_ftell64(fp_);
}
long long EdenFile::tell() const { return fp_ ? eden_ftell64(fp_) : -1; }

size_t EdenFile::read(void* dst, size_t n) {
    return (fp_ && n) ? fread(dst, 1, n, fp_) : 0;
}
std::vector<uint8_t> EdenFile::read(size_t n) {
    std::vector<uint8_t> v(n);
    v.resize(read(v.data(), n));
    return v;
}
bool EdenFile::write(const void* src, size_t n) {
    if (!fp_) return false;
    if (n && fwrite(src, 1, n, fp_) != n) return false;
    return fflush(fp_) == 0;
}
bool EdenFile::truncate(long long length) {
    if (!fp_) return false;
    fflush(fp_);
#if defined(_WIN32)
    return _chsize_s(_fileno(fp_), length) == 0;      // _chsize's length is a 32-bit long: never that one
#else
    return ftruncate(fileno(fp_), (off_t)length) == 0;
#endif
}

// ---- eden_fs_* ----------------------------------------------------------------------------
bool eden_fs_exists(const std::string& path) { return x_exists(path); }
bool eden_fs_is_dir(const std::string& path) { return x_is_dir(path); }
bool eden_fs_remove(const std::string& path) { return x_remove(path); }
bool eden_fs_move(const std::string& from, const std::string& to) {
    if (x_rename(from, to)) return true;               // replaces an existing file on POSIX and (std) on Windows
    if (!x_copy(from, to)) return false;               // cross-device fallback
    x_remove(from);
    return true;
}
#if defined(_WIN32)
// Declared by hand: windows.h stays out of this TU (BOOL clash with eden_base.h). Same types as winbase.h.
extern "C" __declspec(dllimport) int __stdcall MoveFileExW(const wchar_t*, const wchar_t*, unsigned long);
#else
static void sync_parent(const std::string& path) {
    size_t s = path.find_last_of('/');
    (void)eden_fs_sync_dir(s == std::string::npos ? "." : s == 0 ? "/" : path.substr(0, s));
}
#endif
// CX-10: also the .emod store's first-commit rename (FX-3), so every branch is an atomic no-replace and a
// moved file's directory entry is fsynced.
bool eden_fs_test_no_renameat2 = false;
bool eden_fs_move_new(const std::string& from, const std::string& to) {
    if (x_exists(to)) return false;
#if defined(_WIN32)
    return MoveFileExW(P(from).c_str(), P(to).c_str(), 0x8 /*WRITE_THROUGH*/) != 0;   // no REPLACE_EXISTING
#else
    bool ok;
#  if defined(__APPLE__)
    ok = renamex_np(from.c_str(), to.c_str(), RENAME_EXCL) == 0;
#  else
    ok = false;
#    if defined(__linux__) && defined(SYS_renameat2)
    if (eden_fs_test_no_renameat2) errno = ENOSYS;
    else if (syscall(SYS_renameat2, AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), 1u /*RENAME_NOREPLACE*/) == 0) ok = true;
    if (!ok && errno != ENOSYS && errno != EINVAL) return false;      // EEXIST or a real failure
    if (!ok)
#    endif
    // The filesystem lacks RENAME_NOREPLACE: link+unlink for a file; check-then-rename for a directory
    // (only ever our own fresh dot-name, so there is no race). On Android a file too: apps may not link(),
    // and nothing else can write to the app's private storage.
#    if defined(__ANDROID__)
    ok = rename(from.c_str(), to.c_str()) == 0;
#    else
    if (x_is_dir(from)) ok = rename(from.c_str(), to.c_str()) == 0;
    else if (link(from.c_str(), to.c_str()) == 0) { unlink(from.c_str()); ok = true; }
#    endif
#  endif
    if (ok) sync_parent(to);
    return ok;
#endif
}
bool eden_fs_make_dirs(const std::string& path) {
    if (path.empty()) return false;
    if (x_is_dir(path)) return true;
    size_t cut = path.find_last_of("/\\");
    if (cut != std::string::npos && cut > 0 && !eden_fs_make_dirs(path.substr(0, cut))) return false;
    return x_mkdir(path);
}
bool eden_fs_remove_tree(const std::string& path) {
    if (!x_exists(path)) return true;
#if defined(_WIN32)
    std::error_code ec;
    fs::remove_all(P(path), ec);
    return !ec && !x_exists(path);
#else
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return false;
    if (S_ISDIR(st.st_mode)) {                                      // never follows a symlink out of the tree
        bool ok = true;
        for (const std::string& n : x_list(path)) ok = eden_fs_remove_tree(path + "/" + n) && ok;
        return ok && rmdir(path.c_str()) == 0;
    }
    return unlink(path.c_str()) == 0;
#endif
}
long long eden_fs_mtime(const std::string& path) {
#if defined(_WIN32)
    struct _stat64 st;
    return _wstat64(P(path).c_str(), &st) == 0 ? (long long)st.st_mtime : -1;
#else
    struct stat st;
    return stat(path.c_str(), &st) == 0 ? (long long)st.st_mtime : -1;
#endif
}
bool eden_fs_sync_dir(const std::string& dir) {
#if defined(_WIN32)
    (void)dir;
    return true;
#else
    int fd = open(dir.c_str(), O_RDONLY);
    if (fd < 0) return false;
    bool ok = fsync(fd) == 0;
    close(fd);
    return ok;
#endif
}
// ---- QA.17: small-file durability (eden_fs.h) -----------------------------------------------
bool eden_fs_sync_file(FILE* f) {
    if (!f || fflush(f) != 0) return false;
#if defined(_WIN32)
    return _commit(_fileno(f)) == 0;
#else
    return fsync(fileno(f)) == 0;   // A2-06: plain fsync kept on Apple (F_BARRIERFSYNC decision: docs/save-load.md)
#endif
}
bool eden_fs_replace_atomic(const std::string& from, const std::string& to) {
#if defined(_WIN32)
    return MoveFileExW(P(from).c_str(), P(to).c_str(), 0x1 /*REPLACE_EXISTING*/ | 0x8 /*WRITE_THROUGH*/) != 0;
#else
    if (rename(from.c_str(), to.c_str()) != 0) return false;
    sync_parent(to);
    return true;
#endif
}
bool eden_fs_write_atomic(const std::string& path, const void* data, size_t n) {
    const std::string tmp = path + ".tmp";
    FILE* fp = eden_fs_fopen(tmp, "wb");
    if (!fp) return false;
    bool ok = n == 0 || fwrite(data, 1, n, fp) == n;
    ok = eden_fs_sync_file(fp) && ok;
    ok = fclose(fp) == 0 && ok;
    if (ok && eden_fs_replace_atomic(tmp, path)) return true;
    x_remove(tmp);
    return false;
}

FILE* eden_fs_fopen(const std::string& path, const char* mode) {
#if defined(_WIN32)
    std::wstring wmode;
    for (const char* m = mode; *m; ++m) wmode.push_back((wchar_t)*m);
    const fs::path w = P(path);
    return w.empty() ? nullptr : _wfopen(w.c_str(), wmode.c_str());
#else
    return fopen(path.c_str(), mode);
#endif
}
bool eden_fs_copy(const std::string& from, const std::string& to) { return x_copy(from, to); }
bool eden_fs_create_empty(const std::string& path) {
    FILE* fp = eden_fs_fopen(path, "wb");
    if (!fp) return false;
    fclose(fp);
    return true;
}
bool eden_fs_make_dir(const std::string& path) { return x_mkdir(path); }
long long eden_fs_size(const std::string& path) { return x_size(path); }
std::vector<std::string> eden_fs_list(const std::string& dir) {
    std::vector<std::string> out = x_list(dir);
    std::sort(out.begin(), out.end());
    return out;
}

// ---- eden_bundle_path ---------------------------------------------------------------------
static void index_media(const std::string& dir, std::unordered_map<std::string, std::string>& index) {
    std::vector<std::string> names = x_list(dir);
    std::sort(names.begin(), names.end());             // a stable "first hit wins" (directory order is not)
    for (const std::string& n : names) {
        const std::string full = dir + "/" + n;
        if (x_is_dir(full)) index_media(full, index);
        else if (x_is_file(full)) index.emplace(n, full);   // first hit wins
    }
}

static std::unordered_map<std::string, std::string>& media_index() {
    static std::unordered_map<std::string, std::string> index;
    static bool built = false;
    if (!built) {
        built = true;
        index_media(std::string(eden_platform_bundle_root()) + "/media", index);
    }
    return index;
}

std::string eden_bundle_path(const std::string& name) {
    if (name.empty()) return std::string();
    auto& idx = media_index();
    auto it = idx.find(name);
    if (it != idx.end()) return it->second;
    std::string root = std::string(eden_platform_bundle_root()) + "/" + name;
    if (x_is_file(root)) return root;
    return std::string();
}

bool eden_path_is_absolute(const std::string& s) {
#if defined(_WIN32)
    if (s.size() >= 3 && std::isalpha((unsigned char)s[0]) && s[1] == ':' && (s[2] == '\\' || s[2] == '/'))
        return true;
    if (!s.empty() && s[0] == '\\') return true;
#endif
    return !s.empty() && s[0] == '/';
}
