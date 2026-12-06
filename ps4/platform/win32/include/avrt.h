// avrt: MMCSS thread boost; no equivalent on the PS4, implemented as no-ops in misc.cpp.
#pragma once
#include <windows.h>
typedef enum { AVRT_PRIORITY_LOW = -1, AVRT_PRIORITY_NORMAL = 0, AVRT_PRIORITY_HIGH = 1, AVRT_PRIORITY_CRITICAL = 2 } AVRT_PRIORITY;
NXW_EXTERN_C_BEGIN
HANDLE AvSetMmThreadCharacteristicsW(LPCWSTR task, LPDWORD index);
BOOL AvSetMmThreadPriority(HANDLE h, AVRT_PRIORITY p);
BOOL AvRevertMmThreadCharacteristics(HANDLE h);
NXW_EXTERN_C_END
