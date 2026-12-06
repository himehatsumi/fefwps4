// Internals shared by the VM layer's files (vm_win32.cpp, vm_fault.cpp, vm_orbis.cpp). Not visible to runtime code.
#pragma once
#include "vm_core.h"

namespace nxw {

VmBackend* make_orbis_backend();       // vm_orbis.cpp
VmTracker& vm();                       // vm_win32.cpp: the process-wide tracker, created (and the fault handlers installed) on first use
VmTracker* vm_if_ready();              // null before the first VirtualAlloc: nothing can be lazily backed yet
void fault_install();                  // vm_fault.cpp: SIGSEGV / SIGBUS handlers
void log_once(const char* what);       // one stderr line per distinct `what` (ignored VirtualAlloc flags)

}  // namespace nxw
