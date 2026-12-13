// SPDX-License-Identifier: GPL-3.0-or-later
// File access of the merge. The plugin's definitions (src/modmerge/run.cpp) use kernel calls: std::ifstream crashed the
// game in Sony's fclose (2026-11-21). The host check (src/modmerge/test/merge_test.cpp) has its own.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace mm {
void log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// Throws std::runtime_error when the file cannot be opened or read. size 0 reads to the end.
std::vector<std::byte> read_file(const std::string &path, std::uint64_t offset = 0, std::uint64_t size = 0);
bool file_exists(const std::string &path);
// Creates or truncates. The parent directory must exist. Throws on failure.
void write_file(const std::string &path, std::span<const std::byte> data);
// Adds `data` at the end of the file, created when missing. Throws on failure.
void append_file(const std::string &path, std::span<const std::byte> data);
// read_file and append_file keep their files open (write_file and remove_tree let go of theirs); this closes them all.
void close_files();
// A clock in microseconds, and what the file calls took so far, summed over the threads: read and written bytes, and
// the microseconds spent reading and writing. For the merge's per-phase times.
std::uint64_t micros();
struct IoTimes {
    std::uint64_t read_bytes, read_us, write_bytes, write_us;
};
IoTimes io_times();
// Gives the file `from` the second name `to`, on the same file system (a hard link); false when that is refused. The
// merge thread only; never throws.
bool hard_link(const std::string &from, const std::string &to);
// Moves the file `from` to `to`, on the same file system; false when that is refused. Never throws.
bool rename_file(const std::string &from, const std::string &to);
// Removes a file or a folder tree; logs what stays. Never throws.
void remove_tree(const std::string &path);
// The merge's step, for the plugin's toast (modmerge_status): "Merging <what>...". Any thread may read it.
void progress(const std::string &what, std::size_t index = 0, std::size_t total = 0); // index from 1, 0: unknown
// fn(0) .. fn(n - 1), several at once: the calling thread and up to 5 more. Returns when all are done. fn must not throw,
// nor log (mm::log is the merge thread's).
void parallel(std::size_t n, const std::function<void(std::size_t)> &fn);
} // namespace mm
