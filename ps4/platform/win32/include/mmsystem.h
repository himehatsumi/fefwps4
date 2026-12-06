// mmsystem: the timer-resolution calls only (no-ops in misc.cpp).
#pragma once
#include <windows.h>
typedef UINT MMRESULT;
#define TIMERR_NOERROR 0
NXW_EXTERN_C_BEGIN
MMRESULT timeBeginPeriod(UINT ms);
MMRESULT timeEndPeriod(UINT ms);
NXW_EXTERN_C_END
