// Fake <windows.h> for the PS4 (OpenOrbis, FreeBSD LP64) build of the upstream runtime. Declares the subset of Win32 the runtime
// uses, with the Windows ABI widths (DWORD/LONG = 32 bit, not long). The implementations are ps4/platform/win32/*.cpp: real ones on
// pthread/POSIX for sync, time, threads, files, strings, environment; logging stubs that fail (ERROR_CALL_NOT_IMPLEMENTED) for
// memory mapping, exception handlers, thread suspend/context, COM and toolhelp (stubs.cpp, Phase 3 work list).
// wchar_t is 32 bit here: the W functions take wchar_t* and convert to UTF-8 for POSIX; never assume 16-bit units.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <wchar.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <malloc.h>
#include <errno.h>
#include <limits.h>
#include <time.h>

#ifndef NXRT_PS4
#define NXRT_PS4 1
#endif

// ---- calling conventions and MSVC keywords ----------------------------------------------------------------------------------
#define WINAPI
#define CALLBACK
#define APIENTRY
#define NTAPI
#define WINAPIV
#define __stdcall
#define __cdecl
#define __fastcall
#define __forceinline inline __attribute__((always_inline))
#define __pragma(x)
#define _Pragma_comment(x)
#define __assume(x) __builtin_assume(x)
#define __int64 long long
#define __unaligned
#define __ptr64
#define IN
#define OUT
#define OPTIONAL
#define CONST const
#define VOID void
#define FAR
#define NEAR
#define UNREFERENCED_PARAMETER(P) ((void)(P))
#define _In_
#define _Out_
#define _Inout_
#define _In_opt_
#define _Out_opt_
#define _Inout_opt_
#define _Success_(x)
#define _Must_inspect_result_
#define _Ret_maybenull_
#define _Frees_ptr_opt_
#define _Check_return_
#define _Printf_format_string_
#define DECLSPEC_ALIGN(n) __attribute__((aligned(n)))
#define DECLSPEC_NORETURN __attribute__((noreturn))
#define DECLSPEC_IMPORT
#define _CRTIMP
#define __MINGW_EXTENSION
#define _MSC_VER_STUB 0

#ifdef __cplusplus
#define NXW_EXTERN_C_BEGIN extern "C" {
#define NXW_EXTERN_C_END }
#else
#define NXW_EXTERN_C_BEGIN
#define NXW_EXTERN_C_END
#endif

// ---- basic types (Windows widths) -------------------------------------------------------------------------------------------
typedef void* HANDLE;
typedef HANDLE* PHANDLE;
typedef HANDLE HMODULE, HINSTANCE, HKEY, HWND, HDC, HGLOBAL, HLOCAL, HICON, HMENU, HRESULT_HANDLE;
typedef int BOOL;
typedef BOOL* PBOOL, *LPBOOL;
typedef unsigned char BYTE, UCHAR, *PBYTE, *LPBYTE, *PUCHAR;
typedef char CHAR, *PCHAR;
typedef signed char INT8;
typedef short SHORT, *PSHORT;
typedef unsigned short WORD, USHORT, *PWORD, *PUSHORT, UINT16;
typedef int INT, *PINT, *LPINT;
typedef unsigned int UINT, *PUINT;
typedef int32_t LONG, *PLONG, *LPLONG, INT32, HRESULT, NTSTATUS, LONG32;
typedef uint32_t DWORD, ULONG, *PDWORD, *LPDWORD, *PULONG, UINT32, ULONG32, DWORD32;
typedef int64_t LONGLONG, *PLONGLONG, LONG64, INT64;
typedef uint64_t ULONGLONG, *PULONGLONG, DWORD64, *PDWORD64, ULONG64, UINT64;
typedef intptr_t INT_PTR, LONG_PTR, SSIZE_T, LPARAM;
typedef uintptr_t UINT_PTR, ULONG_PTR, DWORD_PTR, SIZE_T, WPARAM, *PSIZE_T, *PULONG_PTR, *PDWORD_PTR;
typedef wchar_t WCHAR, *PWCHAR;
typedef WCHAR *LPWSTR, *PWSTR, *PWCH, *LPWCH;
typedef const WCHAR *LPCWSTR, *PCWSTR, *LPCWCH;
typedef CHAR *LPSTR, *PSTR, *LPCH;
typedef const CHAR *LPCSTR, *PCSTR, *LPCCH;
typedef void *PVOID, *LPVOID;
typedef const void *LPCVOID, *PCVOID;
typedef float FLOAT;
typedef double DOUBLE;
typedef unsigned long long ULONGLONG_T;
typedef BYTE BOOLEAN, *PBOOLEAN;
typedef WORD ATOM;
typedef DWORD LCID, LANGID;
typedef LONG_PTR LRESULT;
typedef DWORD ACCESS_MASK;
typedef HANDLE HLOCAL_T;
typedef size_t* PSIZE_T_;
typedef ULONG_PTR KAFFINITY;
typedef DWORD (*PTHREAD_START_ROUTINE)(LPVOID);
typedef PTHREAD_START_ROUTINE LPTHREAD_START_ROUTINE;
typedef void (*PTIMERAPCROUTINE)(LPVOID, DWORD, DWORD);
typedef int (*FARPROC)();
typedef int (*PROC)();

#define TRUE 1
#define FALSE 0
#define MAX_PATH 260
#define INFINITE 0xFFFFFFFFu
#define INVALID_HANDLE_VALUE ((HANDLE)(LONG_PTR)-1)
#define INVALID_FILE_SIZE 0xFFFFFFFFu
#define INVALID_SET_FILE_POINTER ((DWORD)-1)
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define MAXDWORD 0xFFFFFFFFu
#define MAXLONG 0x7FFFFFFF
#define LOBYTE(w) ((BYTE)(((DWORD_PTR)(w)) & 0xff))
#define HIBYTE(w) ((BYTE)((((DWORD_PTR)(w)) >> 8) & 0xff))
#define LOWORD(l) ((WORD)(((DWORD_PTR)(l)) & 0xffff))
#define HIWORD(l) ((WORD)((((DWORD_PTR)(l)) >> 16) & 0xffff))
#define MAKELONG(a, b) ((LONG)(((WORD)(((DWORD_PTR)(a)) & 0xffff)) | ((DWORD)((WORD)(((DWORD_PTR)(b)) & 0xffff))) << 16))
#define MAKEWORD(a, b) ((WORD)(((BYTE)(((DWORD_PTR)(a)) & 0xff)) | ((WORD)((BYTE)(((DWORD_PTR)(b)) & 0xff))) << 8))
#define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))
#define _countof(a) (sizeof(a) / sizeof((a)[0]))
#define RTL_NUMBER_OF(a) ARRAYSIZE(a)
#define CONTAINING_RECORD(address, type, field) ((type*)((char*)(address) - offsetof(type, field)))

#define SUCCEEDED(hr) (((HRESULT)(hr)) >= 0)
#define FAILED(hr) (((HRESULT)(hr)) < 0)
#define S_OK ((HRESULT)0)
#define S_FALSE ((HRESULT)1)
#define E_FAIL ((HRESULT)0x80004005)
#define E_NOTIMPL ((HRESULT)0x80004001)
#define E_OUTOFMEMORY ((HRESULT)0x8007000E)
#define E_INVALIDARG ((HRESULT)0x80070057)
#define RPC_E_CHANGED_MODE ((HRESULT)0x80010106)
#define HRESULT_FROM_WIN32(x) ((HRESULT)(x) <= 0 ? (HRESULT)(x) : (HRESULT)(((x)&0x0000FFFF) | (7 << 16) | 0x80000000))
#define STATUS_SUCCESS ((NTSTATUS)0)
#define NT_SUCCESS(s) (((NTSTATUS)(s)) >= 0)

// ---- error codes ------------------------------------------------------------------------------------------------------------
#define ERROR_SUCCESS 0
#define NO_ERROR 0
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_PATH_NOT_FOUND 3
#define ERROR_ACCESS_DENIED 5
#define ERROR_INVALID_HANDLE 6
#define ERROR_NOT_ENOUGH_MEMORY 8
#define ERROR_INVALID_DATA 13
#define ERROR_OUTOFMEMORY 14
#define ERROR_NO_MORE_FILES 18
#define ERROR_SHARING_VIOLATION 32
#define ERROR_HANDLE_EOF 38
#define ERROR_NOT_SUPPORTED 50
#define ERROR_FILE_EXISTS 80
#define ERROR_INVALID_PARAMETER 87
#define ERROR_INSUFFICIENT_BUFFER 122
#define ERROR_CALL_NOT_IMPLEMENTED 120
#define ERROR_MOD_NOT_FOUND 126
#define ERROR_PROC_NOT_FOUND 127
#define ERROR_ALREADY_EXISTS 183
#define ERROR_ENVVAR_NOT_FOUND 203
#define ERROR_MORE_DATA 234
#define ERROR_TIMEOUT 1460
#define ERROR_NOT_FOUND 1168
#define ERROR_OPERATION_ABORTED 995
#define ERROR_IO_PENDING 997
#define ERROR_ARITHMETIC_OVERFLOW 534
#define WAIT_OBJECT_0 0
#define WAIT_ABANDONED 0x80
#define WAIT_ABANDONED_0 0x80
#define WAIT_TIMEOUT 258
#define WAIT_FAILED 0xFFFFFFFFu
#define STILL_ACTIVE 259
#define MAXIMUM_WAIT_OBJECTS 64

// ---- structures -------------------------------------------------------------------------------------------------------------
typedef union _LARGE_INTEGER {
    struct { DWORD LowPart; LONG HighPart; };
    struct { DWORD LowPart; LONG HighPart; } u;
    LONGLONG QuadPart;
} LARGE_INTEGER, *PLARGE_INTEGER;
typedef union _ULARGE_INTEGER {
    struct { DWORD LowPart; DWORD HighPart; };
    struct { DWORD LowPart; DWORD HighPart; } u;
    ULONGLONG QuadPart;
} ULARGE_INTEGER, *PULARGE_INTEGER;
typedef struct _FILETIME { DWORD dwLowDateTime; DWORD dwHighDateTime; } FILETIME, *PFILETIME, *LPFILETIME;
typedef struct _SYSTEMTIME {
    WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds;
} SYSTEMTIME, *PSYSTEMTIME, *LPSYSTEMTIME;
typedef struct _SECURITY_ATTRIBUTES { DWORD nLength; LPVOID lpSecurityDescriptor; BOOL bInheritHandle; } SECURITY_ATTRIBUTES, *PSECURITY_ATTRIBUTES, *LPSECURITY_ATTRIBUTES;
typedef struct _OVERLAPPED {
    ULONG_PTR Internal, InternalHigh;
    union { struct { DWORD Offset; DWORD OffsetHigh; }; PVOID Pointer; };
    HANDLE hEvent;
} OVERLAPPED, *LPOVERLAPPED;
typedef struct _GUID { uint32_t Data1; uint16_t Data2; uint16_t Data3; uint8_t Data4[8]; } GUID, IID, CLSID;
typedef const GUID& REFGUID;

typedef struct _SYSTEM_INFO {
    union { DWORD dwOemId; struct { WORD wProcessorArchitecture; WORD wReserved; }; };
    DWORD dwPageSize;
    LPVOID lpMinimumApplicationAddress, lpMaximumApplicationAddress;
    DWORD_PTR dwActiveProcessorMask;
    DWORD dwNumberOfProcessors, dwProcessorType, dwAllocationGranularity;
    WORD wProcessorLevel, wProcessorRevision;
} SYSTEM_INFO, *LPSYSTEM_INFO;
#define PROCESSOR_ARCHITECTURE_AMD64 9

#include "win32_structs.h"
#include "win32_api.h"
#include "win32_extra.h"
