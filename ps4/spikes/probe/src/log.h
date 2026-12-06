// Triple-sink logger: screen ring, log file (fsync per line) and an in-memory buffer served over TCP.
#pragma once
#include <stddef.h>
#include <string>
#include <vector>

void log_init();
bool log_open_file();                       // tries the candidate paths in order
const char* log_file_path();                // "" if no file
const char* log_file_dir();                 // directory of the log file ("" if none)
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
std::string log_snapshot();                 // whole log so far (TCP server)
void log_screen_tail(std::vector<std::string>& out, size_t max_lines);
