// Win32 shim: files and directories on POSIX. Paths are UTF-8 internally; a backslash is a separator; "\\?\" and drive prefixes are
// dropped. HANDLEs for files are nxw::Obj wrapping a file descriptor; find handles wrap a DIR*.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <atomic>

#include "internal.h"
#include "vm_api.h"
#include "nxrt/log.h"

namespace nxw {
namespace {

struct File : Obj {
    int fd;
    bool owns;
    File(int f, bool o) : Obj(Kind::File), fd(f), owns(o) {}
    ~File() override { if (owns && fd >= 0) close(fd); }
};
struct Find : Obj {
    DIR* dir = nullptr;
    std::string base, pattern;
    Find() : Obj(Kind::Find) {}
    ~Find() override { if (dir) closedir(dir); }
};

File* file_of(HANDLE h) { return static_cast<File*>(from_handle(h, Kind::File)); }

void ft_from(time_t secs, LPFILETIME ft) {
    const uint64_t t = (uint64_t)secs * 10000000ull + 116444736000000000ull;
    ft->dwLowDateTime = (DWORD)t;
    ft->dwHighDateTime = (DWORD)(t >> 32);
}

DWORD attrs_of(const struct stat& st, const char* name) {
    DWORD a = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    if (!(st.st_mode & S_IWUSR)) a |= FILE_ATTRIBUTE_READONLY;
    if (name && name[0] == '.' && strcmp(name, ".") && strcmp(name, "..")) a |= FILE_ATTRIBUTE_HIDDEN;
    return a;
}

// Fills the common find/attribute fields from a stat.
template <class T>
void fill_times(T* d, const struct stat& st) {
    ft_from(st.st_ctime, &d->ftCreationTime);
    ft_from(st.st_atime, &d->ftLastAccessTime);
    ft_from(st.st_mtime, &d->ftLastWriteTime);
    d->nFileSizeLow = (DWORD)st.st_size;
    d->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
}

bool next_match(Find* f, WIN32_FIND_DATAW* out) {
    while (dirent* e = readdir(f->dir)) {
        if (fnmatch(f->pattern.c_str(), e->d_name, 0) != 0) continue;
        struct stat st {};
        const std::string full = f->base + "/" + e->d_name;
        if (stat(full.c_str(), &st) != 0) memset(&st, 0, sizeof st);
        memset(out, 0, sizeof *out);
        out->dwFileAttributes = attrs_of(st, e->d_name);
        fill_times(out, st);
        const std::wstring w = to_wide(e->d_name);
        wcsncpy(out->cFileName, w.c_str(), MAX_PATH - 1);
        return true;
    }
    return false;
}

}  // namespace
}  // namespace nxw

using namespace nxw;

extern "C" {

HANDLE nxw_CreateFile(const char* path, DWORD access, DWORD, LPSECURITY_ATTRIBUTES, DWORD disp, DWORD flags, HANDLE) {
    int of = (access & GENERIC_WRITE) ? ((access & GENERIC_READ) ? O_RDWR : O_WRONLY) : O_RDONLY;
    switch (disp) {
        case CREATE_NEW: of |= O_CREAT | O_EXCL; break;
        case CREATE_ALWAYS: of |= O_CREAT | O_TRUNC; break;
        case OPEN_ALWAYS: of |= O_CREAT; break;
        case TRUNCATE_EXISTING: of |= O_TRUNC; break;
        default: break;                        // OPEN_EXISTING
    }
    (void)flags;
    const std::string p = host_path(path);
    int fd = open(p.c_str(), of, 0644);
    if (fd < 0 && (of & O_ACCMODE) == O_RDWR && errno == EISDIR) fd = open(p.c_str(), O_RDONLY);     // directories open read-only
    if (fd < 0) {
        SetLastError(errno_to_win(errno));
        return INVALID_HANDLE_VALUE;
    }
    if ((disp == CREATE_ALWAYS || disp == OPEN_ALWAYS) && false) SetLastError(ERROR_ALREADY_EXISTS);
    return to_handle(new File(fd, true));
}
HANDLE CreateFileA(LPCSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t) { return nxw_CreateFile(p, a, s, sa, d, f, t); }
HANDLE CreateFileW(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t) {
    return nxw_CreateFile(to_utf8(p).c_str(), a, s, sa, d, f, t);
}

// Guest memory is backed lazily on first touch (vm_fault.cpp), but the kernel does not fault on a system call's copy: pread into a block
// not yet backed fails with EFAULT (Windows commits pages up front, so upstream never sees this). Back the buffer first. Memory the VM
// layer does not own (host malloc) is skipped by prebind.
BOOL ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov) {
    File* f = file_of(h);
    if (!f) return FALSE;
    if (n) nxw_vm_prebind(buf, n);
    ssize_t r;
    if (ov) {
        const off_t off = (off_t)(((uint64_t)ov->OffsetHigh << 32) | ov->Offset);
        r = pread(f->fd, buf, n, off);
    } else {
        r = read(f->fd, buf, n);
    }
    if (r < 0 || (size_t)r < n) {             // upstream treats both as errors (RomFS reads); log them, a half-filled buffer is silent otherwise
        const int e = r < 0 ? errno : 0;
        static std::atomic<int> logged{0};
        if (logged.fetch_add(1, std::memory_order_relaxed) < 64) {
            const unsigned long long off = ov ? (((uint64_t)ov->OffsetHigh << 32) | ov->Offset) : ~0ull;
            NXLOG_W("file", "ReadFile fd %d: %s %lld of %u bytes at offset %llx into %p (errno %d)", f->fd, r < 0 ? "failed," : "short read,",
                    (long long)r, (unsigned)n, off, buf, e);
        }
        if (r < 0) { SetLastError(errno_to_win(e)); if (got) *got = 0; return FALSE; }
    }
    if (got) *got = (DWORD)r;
    return TRUE;
}
BOOL WriteFile(HANDLE h, LPCVOID buf, DWORD n, LPDWORD put, LPOVERLAPPED ov) {
    File* f = file_of(h);
    if (!f) return FALSE;
    if (n) nxw_vm_prebind(const_cast<void*>(buf), n);       // see ReadFile: an unbacked source fails with EFAULT
    ssize_t r;
    if (ov) {
        const off_t off = (off_t)(((uint64_t)ov->OffsetHigh << 32) | ov->Offset);
        r = pwrite(f->fd, buf, n, off);
    } else {
        r = write(f->fd, buf, n);
    }
    if (r < 0) { SetLastError(errno_to_win(errno)); if (put) *put = 0; return FALSE; }
    if (put) *put = (DWORD)r;
    return TRUE;
}
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, PLARGE_INTEGER newpos, DWORD method) {
    File* f = file_of(h);
    if (!f) return FALSE;
    const off_t r = lseek(f->fd, (off_t)dist.QuadPart, method == FILE_BEGIN ? SEEK_SET : method == FILE_CURRENT ? SEEK_CUR : SEEK_END);
    if (r < 0) { SetLastError(errno_to_win(errno)); return FALSE; }
    if (newpos) newpos->QuadPart = r;
    return TRUE;
}
DWORD SetFilePointer(HANDLE h, LONG lo, PLONG hi, DWORD method) {
    LARGE_INTEGER d, np;
    d.QuadPart = hi ? (((LONGLONG)*hi << 32) | (DWORD)lo) : (LONGLONG)lo;
    if (!SetFilePointerEx(h, d, &np, method)) return INVALID_SET_FILE_POINTER;
    if (hi) *hi = (LONG)(np.QuadPart >> 32);
    return (DWORD)np.QuadPart;
}
BOOL GetFileSizeEx(HANDLE h, PLARGE_INTEGER size) {
    File* f = file_of(h);
    struct stat st {};
    if (!f || fstat(f->fd, &st) != 0) { if (f) SetLastError(errno_to_win(errno)); return FALSE; }
    size->QuadPart = st.st_size;
    return TRUE;
}
DWORD GetFileSize(HANDLE h, LPDWORD hi) {
    LARGE_INTEGER s;
    if (!GetFileSizeEx(h, &s)) return INVALID_FILE_SIZE;
    if (hi) *hi = (DWORD)(s.QuadPart >> 32);
    return (DWORD)s.QuadPart;
}
BOOL SetEndOfFile(HANDLE h) {
    File* f = file_of(h);
    if (!f) return FALSE;
    const off_t pos = lseek(f->fd, 0, SEEK_CUR);
    if (pos < 0 || ftruncate(f->fd, pos) != 0) { SetLastError(errno_to_win(errno)); return FALSE; }
    return TRUE;
}
BOOL FlushFileBuffers(HANDLE h) {
    File* f = file_of(h);
    if (!f) return FALSE;
    if (fsync(f->fd) != 0) { SetLastError(errno_to_win(errno)); return FALSE; }
    return TRUE;
}
BOOL GetFileTime(HANDLE h, LPFILETIME c, LPFILETIME a, LPFILETIME w) {
    File* f = file_of(h);
    struct stat st {};
    if (!f || fstat(f->fd, &st) != 0) return FALSE;
    if (c) ft_from(st.st_ctime, c);
    if (a) ft_from(st.st_atime, a);
    if (w) ft_from(st.st_mtime, w);
    return TRUE;
}
DWORD GetFileType(HANDLE h) {
    File* f = file_of(h);
    if (!f) return FILE_TYPE_UNKNOWN;
    return isatty(f->fd) ? FILE_TYPE_CHAR : FILE_TYPE_DISK;
}
HANDLE GetStdHandle(DWORD id) {
    static File* std_files[3] = {new File(0, false), new File(1, false), new File(2, false)};
    const int i = id == STD_INPUT_HANDLE ? 0 : id == STD_OUTPUT_HANDLE ? 1 : id == STD_ERROR_HANDLE ? 2 : -1;
    if (i < 0) { SetLastError(ERROR_INVALID_HANDLE); return INVALID_HANDLE_VALUE; }
    return to_handle(std_files[i]);
}

// ---- paths -------------------------------------------------------------------------------------------------------------------------
DWORD nxw_GetFileAttributes(const char* path) {
    struct stat st {};
    if (stat(host_path(path).c_str(), &st) != 0) { SetLastError(errno_to_win(errno)); return INVALID_FILE_ATTRIBUTES; }
    return attrs_of(st, nullptr);
}
DWORD GetFileAttributesA(LPCSTR p) { return nxw_GetFileAttributes(p); }
DWORD GetFileAttributesW(LPCWSTR p) { return nxw_GetFileAttributes(to_utf8(p).c_str()); }
BOOL nxw_GetFileAttributesEx(const char* path, GET_FILEEX_INFO_LEVELS, LPVOID info) {
    struct stat st {};
    if (stat(host_path(path).c_str(), &st) != 0) { SetLastError(errno_to_win(errno)); return FALSE; }
    auto* d = static_cast<LPWIN32_FILE_ATTRIBUTE_DATA>(info);
    d->dwFileAttributes = attrs_of(st, nullptr);
    fill_times(d, st);
    return TRUE;
}
BOOL GetFileAttributesExW(LPCWSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID i) { return nxw_GetFileAttributesEx(to_utf8(p).c_str(), l, i); }
BOOL SetFileAttributesW(LPCWSTR, DWORD) { return TRUE; }

BOOL nxw_DeleteFile(const char* path) {
    if (unlink(host_path(path).c_str()) != 0) { SetLastError(errno_to_win(errno)); return FALSE; }
    return TRUE;
}
BOOL DeleteFileA(LPCSTR p) { return nxw_DeleteFile(p); }
BOOL DeleteFileW(LPCWSTR p) { return nxw_DeleteFile(to_utf8(p).c_str()); }

BOOL nxw_MoveFileEx(const char* from, const char* to, DWORD flags) {
    const std::string a = host_path(from), b = host_path(to);
    if (!(flags & MOVEFILE_REPLACE_EXISTING) && access(b.c_str(), F_OK) == 0) { SetLastError(ERROR_ALREADY_EXISTS); return FALSE; }
    if (rename(a.c_str(), b.c_str()) != 0) { SetLastError(errno_to_win(errno)); return FALSE; }
    return TRUE;
}
BOOL MoveFileExA(LPCSTR a, LPCSTR b, DWORD f) { return nxw_MoveFileEx(a, b, f); }
BOOL MoveFileExW(LPCWSTR a, LPCWSTR b, DWORD f) { return nxw_MoveFileEx(to_utf8(a).c_str(), to_utf8(b).c_str(), f); }
BOOL MoveFileW(LPCWSTR a, LPCWSTR b) { return MoveFileExW(a, b, 0); }

BOOL nxw_CopyFile(const char* from, const char* to, BOOL fail_if_exists) {
    const std::string a = host_path(from), b = host_path(to);
    const int in = open(a.c_str(), O_RDONLY);
    if (in < 0) { SetLastError(errno_to_win(errno)); return FALSE; }
    const int out = open(b.c_str(), O_WRONLY | O_CREAT | (fail_if_exists ? O_EXCL : O_TRUNC), 0644);
    if (out < 0) { SetLastError(errno_to_win(errno)); close(in); return FALSE; }
    char buf[65536];
    ssize_t n;
    bool ok = true;
    while ((n = read(in, buf, sizeof buf)) > 0) {
        if (write(out, buf, (size_t)n) != n) { ok = false; break; }
    }
    close(in);
    close(out);
    return ok && n == 0;
}
BOOL CopyFileA(LPCSTR a, LPCSTR b, BOOL f) { return nxw_CopyFile(a, b, f); }
BOOL CopyFileW(LPCWSTR a, LPCWSTR b, BOOL f) { return nxw_CopyFile(to_utf8(a).c_str(), to_utf8(b).c_str(), f); }

BOOL nxw_CreateDirectory(const char* path, LPSECURITY_ATTRIBUTES) {
    if (mkdir(host_path(path).c_str(), 0755) != 0) { SetLastError(errno_to_win(errno)); return FALSE; }
    return TRUE;
}
BOOL CreateDirectoryA(LPCSTR p, LPSECURITY_ATTRIBUTES sa) { return nxw_CreateDirectory(p, sa); }
BOOL CreateDirectoryW(LPCWSTR p, LPSECURITY_ATTRIBUTES sa) { return nxw_CreateDirectory(to_utf8(p).c_str(), sa); }
BOOL nxw_RemoveDirectory(const char* path) {
    if (rmdir(host_path(path).c_str()) != 0) { SetLastError(errno_to_win(errno)); return FALSE; }
    return TRUE;
}
BOOL RemoveDirectoryA(LPCSTR p) { return nxw_RemoveDirectory(p); }
BOOL RemoveDirectoryW(LPCWSTR p) { return nxw_RemoveDirectory(to_utf8(p).c_str()); }

DWORD GetFullPathNameA(LPCSTR path, DWORD n, LPSTR buf, LPSTR* file) {
    std::string p = host_path(path);
    if (p.empty() || p[0] != '/') {
        char cwd[1024];
        if (getcwd(cwd, sizeof cwd)) p = std::string(cwd) + "/" + p;
    }
    if (p.size() + 1 > n) return (DWORD)p.size() + 1;
    memcpy(buf, p.c_str(), p.size() + 1);
    if (file) { const char* s = strrchr(buf, '/'); *file = const_cast<char*>(s ? s + 1 : buf); }
    return (DWORD)p.size();
}
DWORD GetFullPathNameW(LPCWSTR path, DWORD n, LPWSTR buf, LPWSTR* file) {
    char tmp[2048];
    const DWORD l = GetFullPathNameA(to_utf8(path).c_str(), sizeof tmp, tmp, nullptr);
    if (l == 0 || l >= sizeof tmp) return 0;
    const std::wstring w = to_wide(tmp);
    if (w.size() + 1 > n) return (DWORD)w.size() + 1;
    memcpy(buf, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
    if (file) { const wchar_t* s = wcsrchr(buf, L'/'); *file = const_cast<wchar_t*>(s ? s + 1 : buf); }
    return (DWORD)w.size();
}
DWORD GetCurrentDirectoryA(DWORD n, LPSTR buf) {
    char cwd[1024];
    if (!getcwd(cwd, sizeof cwd)) return 0;
    const DWORD l = (DWORD)strlen(cwd);
    if (l + 1 > n) return l + 1;
    memcpy(buf, cwd, l + 1);
    return l;
}
DWORD GetCurrentDirectoryW(DWORD n, LPWSTR buf) {
    char cwd[1024];
    if (!getcwd(cwd, sizeof cwd)) return 0;
    const std::wstring w = to_wide(cwd);
    if (w.size() + 1 > n) return (DWORD)w.size() + 1;
    memcpy(buf, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
    return (DWORD)w.size();
}
BOOL SetCurrentDirectoryW(LPCWSTR p) { return chdir(host_path(p).c_str()) == 0; }
DWORD GetTempPathA(DWORD n, LPSTR buf) {
    static const char kTmp[] = "/temp0/";
    if (n < sizeof kTmp) return (DWORD)sizeof kTmp;
    memcpy(buf, kTmp, sizeof kTmp);
    return (DWORD)sizeof kTmp - 1;
}
DWORD GetTempPathW(DWORD n, LPWSTR buf) {
    if (n < 8) return 8;
    wcscpy(buf, L"/temp0/");
    return 7;
}

// ---- enumeration -----------------------------------------------------------------------------------------------------------------------
// A pattern is "dir\name-or-wildcard"; only the last component may carry wildcards.
HANDLE nxw_FindFirstFileEx(const char* pattern, LPWIN32_FIND_DATAW data) {
    const std::string p = host_path(pattern);
    const size_t slash = p.rfind('/');
    auto* f = new Find;
    f->base = slash == std::string::npos ? "." : (slash == 0 ? "/" : p.substr(0, slash));
    f->pattern = slash == std::string::npos ? p : p.substr(slash + 1);
    f->dir = opendir(f->base.c_str());
    if (!f->dir) {
        SetLastError(errno_to_win(errno));
        delete f;
        return INVALID_HANDLE_VALUE;
    }
    if (!next_match(f, data)) {
        SetLastError(ERROR_FILE_NOT_FOUND);
        delete f;
        return INVALID_HANDLE_VALUE;
    }
    return to_handle(f);
}
HANDLE FindFirstFileExW(LPCWSTR pat, FINDEX_INFO_LEVELS, LPVOID data, FINDEX_SEARCH_OPS, LPVOID, DWORD) {
    return nxw_FindFirstFileEx(to_utf8(pat).c_str(), static_cast<LPWIN32_FIND_DATAW>(data));
}
HANDLE FindFirstFileW(LPCWSTR pat, LPWIN32_FIND_DATAW data) { return nxw_FindFirstFileEx(to_utf8(pat).c_str(), data); }
BOOL FindNextFileW(HANDLE h, LPWIN32_FIND_DATAW data) {
    Find* f = static_cast<Find*>(from_handle(h, Kind::Find));
    if (!f) return FALSE;
    if (!next_match(f, data)) { SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
    return TRUE;
}
BOOL FindClose(HANDLE h) {
    Find* f = static_cast<Find*>(from_handle(h, Kind::Find));
    if (!f) return FALSE;
    release(f);
    return TRUE;
}

}  // extern "C"
