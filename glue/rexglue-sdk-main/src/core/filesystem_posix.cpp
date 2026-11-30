/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <iostream>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <rex/assert.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/platform/env.h>
#include <rex/string.h>

#if REX_PLATFORM_PS4
#include <atomic>
#include <chrono>
#include <list>
#include <memory>
#include <mutex>
#include <new>
#include <unordered_map>
#include <rex/cvar.h>
#endif

#include <dirent.h>
#include <dlfcn.h>
#include <ftw.h>
#include <libgen.h>
#include <pwd.h>

namespace rex {

std::string path_to_utf8(const std::filesystem::path& path) {
  return path.string();
}

std::u16string path_to_utf16(const std::filesystem::path& path) {
  return rex::string::to_utf16(path.string());
}

std::filesystem::path to_path(const std::string_view source) {
  return source;
}

std::filesystem::path to_path(const std::u16string_view source) {
  return rex::string::to_utf8(source);
}

namespace filesystem {

std::filesystem::path GetExecutablePath() {
#if defined(__ANDROID__)
  // /proc/self/exe is app_process. The runtime and its GPU plugins are shared
  // libraries unpacked side by side into nativeLibraryDir, so report the
  // library holding this code instead.
  Dl_info info{};
  if (dladdr(reinterpret_cast<const void*>(&GetExecutablePath), &info) && info.dli_fname) {
    return info.dli_fname;
  }
#elif REX_PLATFORM_PS5
  // [ps5 port] the app package is mounted at /app0.
  return std::filesystem::path("/app0/eboot.bin");
#endif
  char buff[FILENAME_MAX] = "";
  readlink("/proc/self/exe", buff, FILENAME_MAX);
  std::string s(buff);
  return s;
}

std::filesystem::path GetExecutableFolder() {
  return GetExecutablePath().parent_path();
}

#if REX_PLATFORM_ANDROID
// The host supplies real paths; content:// URIs are not resolved on Android.
void AndroidInitialize() {}

void AndroidShutdown() {}

bool IsAndroidContentUri(const std::string_view source) {
  return source.starts_with("content://");
}

int OpenAndroidContentFileDescriptor(const std::string_view uri, const char*) {
  REXLOG_ERROR("content:// URIs are not supported: {}", uri);
  return -1;
}
#endif  // REX_PLATFORM_ANDROID

std::filesystem::path GetUserFolder() {
#if REX_PLATFORM_PS4
  // PS4 homebrew apps do not have a passwd entry or HOME environment variable.
  // Keep writable application data under the console's shared /data directory.
  return std::filesystem::path("/data");
#endif
#if REX_PLATFORM_PS5
  // [ps5 port] No HOME and no passwd database (getpwuid_r finds nothing):
  // user data lives in the app's own folder.
  return std::filesystem::path("/app0/UserData");
#endif
  // get preferred data home
  if (auto xdg = rex::platform::env::get("XDG_DATA_HOME")) {
    return std::filesystem::path(*xdg);
  }

  // if XDG_DATA_HOME not set, fallback to HOME directory
  if (auto home = rex::platform::env::get("HOME")) {
    return std::filesystem::path(*home) / ".local" / "share";
  }

  // if HOME not set, fall back to passwd entry
  struct passwd pw1;
  struct passwd* pw;
  char buf[4096];  // could potentionally lower this
  getpwuid_r(getuid(), &pw1, buf, sizeof(buf), &pw);
  assert(&pw1 == pw);  // sanity check
  return std::filesystem::path(pw->pw_dir) / ".local" / "share";
}

FILE* OpenFile(const std::filesystem::path& path, const std::string_view mode) {
  return fopen(path.c_str(), std::string(mode).c_str());
}

bool Seek(FILE* file, int64_t offset, int origin) {
  return fseeko64(file, off64_t(offset), origin) == 0;
}

int64_t Tell(FILE* file) {
  return int64_t(ftello64(file));
}

bool TruncateStdioFile(FILE* file, uint64_t length) {
  if (fflush(file)) {
    return false;
  }
  int64_t position = Tell(file);
  if (position < 0) {
    return false;
  }
  if (ftruncate64(fileno(file), off64_t(length))) {
    return false;
  }
  if (uint64_t(position) > length) {
    if (!Seek(file, 0, SEEK_END)) {
      return false;
    }
  }
  return true;
}

static int removeCallback(const char* fpath, const struct stat* sb, int typeflag,
                          struct FTW* ftwbuf) {
  int rv = remove(fpath);
  return rv;
}

static uint64_t convertUnixtimeToWinFiletime(time_t unixtime) {
  // Linux uses number of seconds since 1/1/1970, and Windows uses
  // number of nanoseconds since 1/1/1601
  // so we convert linux time to nanoseconds and then add the number of
  // nanoseconds from 1601 to 1970
  // see https://msdn.microsoft.com/en-us/library/ms724228
  uint64_t filetime = filetime = (unixtime * 10000000) + 116444736000000000;
  return filetime;
}

bool CreateEmptyFile(const std::filesystem::path& path) {
  int file = creat(path.c_str(), 0774);
  if (file >= 0) {
    close(file);
    return true;
  }
  return false;
}

#if REX_PLATFORM_PS4
// [ps4 slim] Log 015: the remaining freezes were the game reading its data
// files from the Slim's hard drive (the main thread itself in pread for up to
// half a second; the streaming thread reading in 9 of 33 slow frames). Reads
// from the game data (read-only handles under /game/) go through a block
// cache: a miss reads the whole aligned 256 KiB block around the request (one
// seek, the rest of the block comes nearly free), later reads of it come from
// memory. Blocks are allocated one by one (>= 128 KiB: direct memory, not the
// small flexible pool). Large requests (1 MiB and up) bypass it.
REXCVAR_DEFINE_INT32(ps4_read_cache_mb, 0, "PS4",
                     "Memory for the game data read cache in MiB (0 = off)")
    .range(0, 512);
REXCVAR_DEFINE_BOOL(ps4_read_stats, false, "PS4",
                    "Every 10 s: game data reads, bytes, cache hits, time in the disk, slowest read");
namespace {
constexpr size_t kReadBlock = 256 * 1024;
constexpr size_t kReadBypass = 1024 * 1024;
uint64_t ReadNowUs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}
struct ReadStats {
  std::mutex mutex;
  uint64_t window_start_us = 0, reads = 0, bytes = 0, hits = 0, misses = 0, bypass = 0,
           disk_us = 0, slow = 0, worst_us = 0, worst_size = 0;
  std::string worst_file;
  uint32_t lines = 0;
  void Note(uint64_t now_us) {
    if (!window_start_us) window_start_us = now_us;
    if (now_us - window_start_us < 10000000 || lines >= 400) return;
    ++lines;
    REXLOG_WARN(
        "ps4 reads: {} in 10 s ({} KB), cache {} hits / {} misses, {} large; {} ms in the disk, "
        "{} reads over 30 ms, slowest {} ms ({} KB, {})",
        reads, bytes / 1024, hits, misses, bypass, disk_us / 1000, slow, worst_us / 1000,
        worst_size / 1024, worst_file);
    window_start_us = now_us;
    reads = bytes = hits = misses = bypass = disk_us = slow = worst_us = worst_size = 0;
    worst_file.clear();
  }
  void Disk(uint64_t us, size_t size, const std::filesystem::path& path) {
    disk_us += us;
    if (us >= 30000) ++slow;
    if (us > worst_us) worst_us = us, worst_size = size, worst_file = path.filename().string();
  }
};
ReadStats& Stats() {
  static ReadStats* stats = new ReadStats;
  return *stats;
}
struct BlockKey {
  uint64_t dev, ino, block;
  bool operator==(const BlockKey& o) const { return dev == o.dev && ino == o.ino && block == o.block; }
};
struct BlockKeyHash {
  size_t operator()(const BlockKey& k) const {
    uint64_t h = k.ino * 0x9E3779B97F4A7C15ull ^ (k.dev + 0x632BE59BD9B4E019ull);
    h ^= k.block * 0xC2B2AE3D27D4EB4Full;
    return size_t(h ^ (h >> 29));
  }
};
struct BlockCache {
  struct Block {
    BlockKey key;
    std::unique_ptr<uint8_t[]> data;
    size_t size;
  };
  std::mutex mutex;
  std::list<Block> lru;  // front: most recent
  std::unordered_map<BlockKey, std::list<Block>::iterator, BlockKeyHash> map;
  size_t capacity = 0;
  bool alloc_failed = false;
};
BlockCache& Cache() {
  static BlockCache* cache = new BlockCache;
  return *cache;
}
}  // namespace
#endif

class PosixFileHandle : public FileHandle {
 public:
  PosixFileHandle(std::filesystem::path path, int handle, bool read_only = false)
      : FileHandle(std::move(path)), handle_(handle) {
#if REX_PLATFORM_PS4
    // Game data only: read-only handles under a /game/ directory.
    const std::string text = path_.string();
    if (read_only && text.find("/game/") != std::string::npos) {
      struct stat st {};
      if (fstat(handle_, &st) == 0) {
        cacheable_ = true;
        file_size_ = uint64_t(st.st_size);
        // Blocks are keyed by device and inode: another handle on the same file finds them.
        file_dev_ = uint64_t(st.st_dev);
        file_ino_ = uint64_t(st.st_ino);
      }
    }
#endif
  }
  ~PosixFileHandle() override {
    close(handle_);
    handle_ = -1;
  }
  bool Read(size_t file_offset, void* buffer, size_t buffer_length,
            size_t* out_bytes_read) override {
#if REX_PLATFORM_PS4
    const bool stats = REXCVAR_GET(ps4_read_stats);
    const int cache_mb = REXCVAR_GET(ps4_read_cache_mb);
    if (cacheable_ && (stats || cache_mb > 0)) {
      return ReadGameData(file_offset, static_cast<uint8_t*>(buffer), buffer_length,
                          out_bytes_read, stats, size_t(cache_mb) * 1024 * 1024);
    }
#endif
    ssize_t out = pread(handle_, buffer, buffer_length, file_offset);
    *out_bytes_read = out;
    return out >= 0 ? true : false;
  }
  bool Write(size_t file_offset, const void* buffer, size_t buffer_length,
             size_t* out_bytes_written) override {
    ssize_t out = pwrite(handle_, buffer, buffer_length, file_offset);
    *out_bytes_written = out;
    return out >= 0 ? true : false;
  }
  bool SetLength(size_t length) override { return ftruncate(handle_, length) >= 0 ? true : false; }
  void Flush() override { fsync(handle_); }

 private:
#if REX_PLATFORM_PS4
  ssize_t TimedPread(void* buffer, size_t length, size_t offset, bool stats) {
    const uint64_t start = ReadNowUs();
    const ssize_t out = pread(handle_, buffer, length, offset);
    if (stats) {
      ReadStats& s = Stats();
      std::lock_guard lock(s.mutex);
      s.Disk(ReadNowUs() - start, length, path_);
    }
    return out;
  }
  bool ReadGameData(size_t offset, uint8_t* buffer, size_t length, size_t* out_bytes_read,
                    bool stats, size_t capacity) {
    if (stats) {
      ReadStats& s = Stats();
      std::lock_guard lock(s.mutex);
      ++s.reads, s.bytes += length;
      s.Note(ReadNowUs());
    }
    BlockCache& cache = Cache();
    bool use_cache = capacity >= kReadBlock && length < kReadBypass;
    if (use_cache) {
      std::lock_guard lock(cache.mutex);
      cache.capacity = capacity;
      if (cache.alloc_failed) use_cache = false;
    }
    if (!use_cache) {
      if (stats && capacity) {
        ReadStats& s = Stats();
        std::lock_guard lock(s.mutex);
        ++s.bypass;
      }
      const ssize_t out = TimedPread(buffer, length, offset, stats);
      *out_bytes_read = out;
      return out >= 0;
    }
    size_t done = 0;
    while (done < length) {
      const uint64_t position = uint64_t(offset) + done;
      if (position >= file_size_) break;
      const uint64_t block_index = position / kReadBlock;
      const BlockKey key{file_dev_, file_ino_, block_index};
      const size_t in_block = size_t(position - block_index * kReadBlock);
      size_t copied = 0;
      bool hit = false;
      {
        std::lock_guard lock(cache.mutex);
        auto it = cache.map.find(key);
        if (it != cache.map.end()) {
          cache.lru.splice(cache.lru.begin(), cache.lru, it->second);
          const BlockCache::Block& block = *it->second;
          if (in_block < block.size) {
            copied = std::min(length - done, block.size - in_block);
            std::memcpy(buffer + done, block.data.get() + in_block, copied);
            hit = true;
          }
        }
      }
      if (!hit) {
        std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[kReadBlock]);
        if (!data) {
          std::lock_guard lock(cache.mutex);
          cache.alloc_failed = true;  // no memory: plain reads from now on
          REXLOG_WARN("ps4 reads: no memory for the read cache; reading directly from now on");
        }
        if (!data) {
          const ssize_t out = TimedPread(buffer + done, length - done, position, stats);
          if (out < 0) return done ? (*out_bytes_read = done, true) : (*out_bytes_read = 0, false);
          done += size_t(out);
          break;
        }
        const ssize_t got = TimedPread(data.get(), kReadBlock, size_t(block_index * kReadBlock), stats);
        if (got <= 0 || size_t(got) <= in_block) {
          if (got < 0 && !done) {
            *out_bytes_read = 0;
            return false;
          }
          break;
        }
        copied = std::min(length - done, size_t(got) - in_block);
        std::memcpy(buffer + done, data.get() + in_block, copied);
        std::lock_guard lock(cache.mutex);
        if (!cache.map.count(key)) {
          cache.lru.push_front(BlockCache::Block{key, std::move(data), size_t(got)});
          cache.map[key] = cache.lru.begin();
          while (cache.lru.size() * kReadBlock > cache.capacity && !cache.lru.empty()) {
            cache.map.erase(cache.lru.back().key);
            cache.lru.pop_back();
          }
        }
      }
      if (stats) {
        ReadStats& s = Stats();
        std::lock_guard lock(s.mutex);
        if (hit) ++s.hits; else ++s.misses;
      }
      done += copied;
    }
    *out_bytes_read = done;
    return true;
  }
  bool cacheable_ = false;
  uint64_t file_dev_ = 0, file_ino_ = 0;
  uint64_t file_size_ = 0;
#endif
  int handle_ = -1;
};

std::unique_ptr<FileHandle> FileHandle::OpenExisting(const std::filesystem::path& path,
                                                     uint32_t desired_access,
                                                     bool /*allow_share_delete*/) {
  // POSIX allows unlinking/replacing an open file, so there is no share-delete
  // analog to thread through here.
  int open_access = 0;
  if (desired_access & FileAccess::kGenericRead) {
    open_access |= O_RDONLY;
  }
  if (desired_access & FileAccess::kGenericWrite) {
    open_access |= O_WRONLY;
  }
  if (desired_access & FileAccess::kGenericExecute) {
    open_access |= O_RDONLY;
  }
  if (desired_access & FileAccess::kGenericAll) {
    open_access |= O_RDWR;
  }
  if (desired_access & FileAccess::kFileReadData) {
    open_access |= O_RDONLY;
  }
  if (desired_access & FileAccess::kFileWriteData) {
    open_access |= O_WRONLY;
  }
  if (desired_access & FileAccess::kFileAppendData) {
    open_access |= O_APPEND;
  }
  int handle = open(path.c_str(), open_access);
  if (handle == -1) {
    // TODO(benvanik): pick correct response.
    return nullptr;
  }
  const bool read_only = (open_access & (O_WRONLY | O_RDWR | O_APPEND)) == 0;
  return std::make_unique<PosixFileHandle>(path, handle, read_only);
}

bool GetInfo(const std::filesystem::path& path, FileInfo* out_info) {
  struct stat st;
  if (stat(path.c_str(), &st) == 0) {
    if (S_ISDIR(st.st_mode)) {
      out_info->type = FileInfo::Type::kDirectory;
      out_info->total_size = 0;
    } else {
      out_info->type = FileInfo::Type::kFile;
      out_info->total_size = st.st_size;
    }
    out_info->path = path.parent_path();
    out_info->name = path.filename();
    out_info->create_timestamp = convertUnixtimeToWinFiletime(st.st_ctime);
    out_info->access_timestamp = convertUnixtimeToWinFiletime(st.st_atime);
    out_info->write_timestamp = convertUnixtimeToWinFiletime(st.st_mtime);
    return true;
  }
  return false;
}

std::vector<FileInfo> ListFiles(const std::filesystem::path& path) {
  std::vector<FileInfo> result;

  DIR* dir = opendir(path.c_str());
  if (!dir) {
    return result;
  }

  while (auto ent = readdir(dir)) {
    if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
      continue;
    }

    FileInfo info;

    info.name = ent->d_name;
    struct stat st;
    stat((path / info.name).c_str(), &st);
    info.create_timestamp = convertUnixtimeToWinFiletime(st.st_ctime);
    info.access_timestamp = convertUnixtimeToWinFiletime(st.st_atime);
    info.write_timestamp = convertUnixtimeToWinFiletime(st.st_mtime);
    info.path = path;
    if (ent->d_type == DT_DIR) {
      info.type = FileInfo::Type::kDirectory;
      info.total_size = 0;
    } else {
      info.type = FileInfo::Type::kFile;
      info.total_size = st.st_size;
    }
    result.push_back(info);
  }
  closedir(dir);
  return result;
}

}  // namespace filesystem
}  // namespace rex
