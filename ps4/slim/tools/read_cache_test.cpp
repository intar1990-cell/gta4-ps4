#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>
#include <filesystem>
#include <memory>
#include <mutex>
#include <list>
#include <unordered_map>
#include <atomic>
#include <chrono>
#include <new>
#include <random>
#include <vector>
#include <thread>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <fmt/format.h>
#define REX_PLATFORM_PS4 1
#define REXLOG_WARN(...) std::puts(fmt::format(__VA_ARGS__).c_str())
int g_cache_mb=1; bool g_stats=true;
#define REXCVAR_GET(x) (std::string(#x)=="ps4_read_cache_mb"? g_cache_mb : g_stats)
struct FileHandle { explicit FileHandle(const std::filesystem::path& p):path_(p){} virtual ~FileHandle()=default;
 virtual bool Read(size_t,void*,size_t,size_t*)=0; virtual bool Write(size_t,const void*,size_t,size_t*)=0; virtual bool SetLength(size_t)=0; virtual void Flush()=0;
 std::filesystem::path path_; };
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
int main(){
  std::filesystem::create_directories("/tmp/rc/game");
  const size_t N=3*1024*1024+12345; std::vector<uint8_t> ref(N); std::mt19937 r(1); for(auto&x:ref)x=r();
  {FILE*f=fopen("/tmp/rc/game/a.rpf","wb"); fwrite(ref.data(),1,N,f); fclose(f);}
  long bad=0;
  for (int mb : {0,1,2,64}) { g_cache_mb=mb;
    std::vector<std::thread> ts;
    for(int t=0;t<4;++t) ts.emplace_back([&,t]{
      int fd=open("/tmp/rc/game/a.rpf",O_RDONLY); PosixFileHandle h("/tmp/rc/game/a.rpf",fd,true);
      std::mt19937 rr(t+mb*10);
      for(int i=0;i<20000;++i){ size_t off=rr()%(N+5000); size_t len=(rr()%4==0)? rr()%(2*1024*1024): rr()%70000;
        std::vector<uint8_t> buf(len+1,0xCD); size_t got=999999999; bool ok=h.Read(off,buf.data(),len,&got);
        size_t exp= off>=N?0:std::min(len,N-off);
        if(!ok||got!=exp||memcmp(buf.data(),ref.data()+std::min(off,N),exp)||buf[len]!=0xCD){ if(bad++<5) printf("BAD mb=%d off=%zu len=%zu got=%zu exp=%zu\n",mb,off,len,got,exp);}
      }});
    for(auto&t:ts)t.join();
    printf("cache %d MB done, cached blocks %zu, bad so far %ld\n",mb,Cache().lru.size(),bad);
  }
  printf("TOTAL BAD %ld\n",bad);
}
