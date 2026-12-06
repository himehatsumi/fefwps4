// Late additions to the fake <windows.h> (constants found by compiling the runtime) and the UTF-8 overloads of the path functions.
// libc++ 11's std::filesystem::path::c_str() is a char* on POSIX, so the runtime's CreateFileW(path.c_str(), ...) hands a UTF-8 string
// to a "W" function: each path-taking W function therefore has a C++ overload on const char* that goes straight to the UTF-8 core.
#pragma once
#define PAGE_EXECUTE_WRITECOPY 0x80
#define FILE_ATTRIBUTE_DEVICE 0x40
#define IO_REPARSE_TAG_SYMLINK 0xA000000Cu
#define IO_REPARSE_TAG_MOUNT_POINT 0xA0000003u
#define ERROR_COMMITMENT_LIMIT 1455
#define THREAD_MODE_BACKGROUND_BEGIN 0x00010000
#define THREAD_MODE_BACKGROUND_END 0x00020000
#define BCRYPT_SUCCESS(s) (((NTSTATUS)(s)) >= 0)
#define ERROR_COMMITMENT_MINIMUM 635
#define GR_GDIOBJECTS 0
#define GR_USEROBJECTS 1
#define LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR 0x100
#define LOAD_LIBRARY_SEARCH_APPLICATION_DIR 0x200
#define LOAD_LIBRARY_SEARCH_USER_DIRS 0x400
#define LANG_FRENCH 0x0c
#define LANG_GERMAN 0x07
#define LANG_ITALIAN 0x10
#define LANG_SPANISH 0x0a
#define LANG_KOREAN 0x12
#define LANG_PORTUGUESE 0x16
#define LANG_CHINESE 0x04
#define LANG_DUTCH 0x13
#define LANG_RUSSIAN 0x19
#define SUBLANG_FRENCH_CANADIAN 0x03
#define SUBLANG_SPANISH 0x01
#define SUBLANG_SPANISH_MODERN 0x03
#define SUBLANG_SPANISH_MEXICAN 0x02
#define SUBLANG_PORTUGUESE 0x02
#define SUBLANG_PORTUGUESE_BRAZILIAN 0x01
#define SUBLANG_CHINESE_SIMPLIFIED 0x02
#define SUBLANG_CHINESE_TRADITIONAL 0x01
#define SUBLANG_CHINESE_HONGKONG 0x03
#define SUBLANG_CHINESE_MACAU 0x05
#define SUBLANG_DEFAULT 0x01
#define LANG_NEUTRAL 0x00
#define LANG_ENGLISH 0x09
#define LANG_JAPANESE 0x11
#define SUBLANG_ENGLISH_US 0x01
#define SUBLANG_ENGLISH_CAN 0x04
#define PRIMARYLANGID(l) ((WORD)(l) & 0x3ff)
#define SUBLANGID(l) ((WORD)(l) >> 10)
#define MAKELANGID(p, s) ((((WORD)(s)) << 10) | (WORD)(p))

NXW_EXTERN_C_BEGIN
int LCIDToLocaleName(LCID locale, LPWSTR name, int n, DWORD flags);
// UTF-8 cores (the A functions and the W functions call these)
HANDLE nxw_CreateFile(const char* path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl);
DWORD nxw_GetFileAttributes(const char* path);
BOOL nxw_GetFileAttributesEx(const char* path, GET_FILEEX_INFO_LEVELS level, LPVOID info);
BOOL nxw_DeleteFile(const char* path);
BOOL nxw_MoveFileEx(const char* from, const char* to, DWORD flags);
BOOL nxw_CreateDirectory(const char* path, LPSECURITY_ATTRIBUTES sa);
BOOL nxw_RemoveDirectory(const char* path);
BOOL nxw_CopyFile(const char* from, const char* to, BOOL fail_if_exists);
HANDLE nxw_FindFirstFileEx(const char* pattern, LPWIN32_FIND_DATAW data);
NXW_EXTERN_C_END

#ifdef __cplusplus
static inline HANDLE CreateFileW(const char* p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t) {
    return nxw_CreateFile(p, a, s, sa, d, f, t);
}
static inline DWORD GetFileAttributesW(const char* p) { return nxw_GetFileAttributes(p); }
static inline BOOL GetFileAttributesExW(const char* p, GET_FILEEX_INFO_LEVELS l, LPVOID i) { return nxw_GetFileAttributesEx(p, l, i); }
static inline BOOL DeleteFileW(const char* p) { return nxw_DeleteFile(p); }
static inline BOOL MoveFileExW(const char* a, const char* b, DWORD f) { return nxw_MoveFileEx(a, b, f); }
static inline BOOL CreateDirectoryW(const char* p, LPSECURITY_ATTRIBUTES sa) { return nxw_CreateDirectory(p, sa); }
static inline BOOL RemoveDirectoryW(const char* p) { return nxw_RemoveDirectory(p); }
static inline BOOL CopyFileW(const char* a, const char* b, BOOL f) { return nxw_CopyFile(a, b, f); }
static inline HANDLE FindFirstFileExW(const char* pat, FINDEX_INFO_LEVELS, LPVOID data, FINDEX_SEARCH_OPS, LPVOID, DWORD) {
    return nxw_FindFirstFileEx(pat, static_cast<LPWIN32_FIND_DATAW>(data));
}
#endif
