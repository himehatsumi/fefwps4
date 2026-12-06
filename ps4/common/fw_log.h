// Logging hook used by the shared code. Each program provides logf() (the probe's triple-sink logger, the boot app's file logger).
#pragma once
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
