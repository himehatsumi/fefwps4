// bcrypt: BCryptGenRandom only (implemented with getentropy/arc4random in misc.cpp).
#pragma once
#include <windows.h>
#define BCRYPT_USE_SYSTEM_PREFERRED_RNG 0x2
typedef PVOID BCRYPT_ALG_HANDLE;
NXW_EXTERN_C_BEGIN
NTSTATUS BCryptGenRandom(BCRYPT_ALG_HANDLE alg, PUCHAR buf, ULONG n, ULONG flags);
NXW_EXTERN_C_END
