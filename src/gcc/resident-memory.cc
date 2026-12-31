// Memory for a program that forks: layers and compilers share what was allocated before the fork, and every page that one
// of them writes to is a page to copy. So a new process takes nothing from the gaps that its parent left, and it does not
// touch what it frees of its parent's. Its own blocks come from new memory on large pages, one after the other.
//
// One thread at a time, as in all of cc1plus.

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <unistd.h>

namespace memory {
constexpr size_t large = 2 << 20, step = 32 * large;
static size_t reserve = size_t(1) << 40; // less where the system does not give that much
// Classes of sizes: every 16 bytes up to 1 KB, then four between two powers of 2, up to the largest that is used again.
constexpr unsigned classes = 64 + 4 * 24;
static char *base, *next, *end; // next to end is free. All of it is still zero.
static char *own;                            // what this process allocated itself starts here
static void *gaps[classes];                  // freed blocks by class, linked

struct Head {
  size_t size; // of the block with its head, a multiple of 16. With 1 added it is not used again.
};
inline Head *head(void *p) { return reinterpret_cast<Head *>(p) - 1; }

inline unsigned class_of(size_t &size) { // rounds the size up to that of the class
  if (size <= 1024) return size / 16 - 1;
  unsigned power = 63 - __builtin_clzll(size - 1); // 2^power < size <= 2^(power + 1)
  size_t quarter = size_t(1) << (power - 2);
  unsigned n = (size - 1 - (size_t(1) << power)) / quarter;
  size = (size_t(1) << power) + (n + 1) * quarter;
  return 64 + (power - 10) * 4 + n;
}

// When the free memory is in small pieces, the kernel moves pages until it has a large one, and the process waits. That can
// cost more than large pages gain. The kernel counts these waits. While they come fast, all compilers use small pages.
struct Watch {
  long waits, at, until; // the counter at the last look, the time of it, and how long small pages stay, in milliseconds
};
static Watch *watch; // shared by all processes that come from this one
static bool small;

static void watch_large_pages() {
  if (!watch) return;
  timespec clock;
  clock_gettime(CLOCK_MONOTONIC, &clock);
  const long now = clock.tv_sec * 1000 + clock.tv_nsec / 1000000, passed = now - __atomic_load_n(&watch->at, __ATOMIC_RELAXED);
  if (passed >= 100) {
    __atomic_store_n(&watch->at, now, __ATOMIC_RELAXED);
    int f = open("/proc/vmstat", O_RDONLY | O_CLOEXEC);
    if (f < 0) return;
    char text[16384];
    size_t n = 0;
    for (ssize_t r; n < sizeof text - 1 && (r = read(f, text + n, sizeof text - 1 - n)) > 0;) n += r;
    close(f);
    text[n] = 0;
    const char *p = strstr(text, "\ncompact_stall ");
    if (!p) return;
    const long waits = atol(p + 15), before = __atomic_exchange_n(&watch->waits, waits, __ATOMIC_RELAXED);
    if (before && waits - before > 10 + passed * 30 / 1000) __atomic_store_n(&watch->until, now + 10000, __ATOMIC_RELAXED);
  }
  const bool now_small = now < __atomic_load_n(&watch->until, __ATOMIC_RELAXED);
  if (now_small != small && !prctl(PR_SET_THP_DISABLE, now_small ? 1UL : 0UL, 0UL, 0UL, 0UL)) small = now_small;
}

inline bool grow(size_t size) {
  if (!base) {
    void *room;
    while ((room = mmap(nullptr, reserve, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0)) == MAP_FAILED)
      if ((reserve /= 2) < 4 * step) return false;
    base = reinterpret_cast<char *>((reinterpret_cast<uintptr_t>(room) + large - 1) & ~uintptr_t(large - 1));
    own = next = end = base;
    void *shared = mmap(nullptr, sizeof(Watch), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (shared != MAP_FAILED) watch = static_cast<Watch *>(shared);
    next += 8; // so that what follows a head is a multiple of 16
  }
  size_t more = (size + step - 1) / step * step;
  if (end + more > base + reserve - large || mprotect(end, more, PROT_READ | PROT_WRITE)) return false;
  if (own != base) watch_large_pages(), madvise(end, more, MADV_HUGEPAGE);
  end += more;
  return true;
}

inline void *allocate(size_t n, bool zero) {
  size_t size = n < 24 ? 32 : (n + 8 + 15) & ~size_t(15);
  if (n > reserve / 4) return errno = ENOMEM, nullptr;
  unsigned c = class_of(size);
  if (c < classes && gaps[c]) {
    void *p = gaps[c];
    memcpy(&gaps[c], p, sizeof(void *));
    return zero ? memset(p, 0, size - 8) : p;
  }
  if (size_t(end - next) < size && !grow(size)) return errno = ENOMEM, nullptr;
  char *p = next;
  next += size;
  reinterpret_cast<Head *>(p)->size = size;
  return p + 8;
}

inline void release(void *p) {
  if (!p || static_cast<char *>(p) < own) return;
  size_t size = head(p)->size;
  if (size & 1) return; // aligned
  unsigned c = class_of(size);
  if (c >= classes) return;
  memcpy(p, &gaps[c], sizeof(void *));
  gaps[c] = p;
}

// In a new process: leave alone what there is.
static void start_process() {
  watch_large_pages();
  if (!base) return;
  memset(gaps, 0, sizeof gaps);
  uintptr_t at = (reinterpret_cast<uintptr_t>(next) + large - 1) & ~uintptr_t(large - 1);
  if (reinterpret_cast<char *>(at) >= end) grow(large);
  own = reinterpret_cast<char *>(at), next = own + 8;
  madvise(own, end - own, MADV_HUGEPAGE);
}
} // namespace memory

// Link-time optimisation must not look into these: it takes a block for as large as the caller asked for, and the link of a
// gap can be larger than that.
#define OPAQUE __attribute__((noipa))
extern "C" {
OPAQUE void *malloc(size_t n) { return memory::allocate(n, false); }
OPAQUE void free(void *p) { memory::release(p); }
OPAQUE void *calloc(size_t a, size_t b) {
  size_t n;
  return __builtin_mul_overflow(a, b, &n) ? (errno = ENOMEM, nullptr) : memory::allocate(n, true);
}
OPAQUE void *realloc(void *p, size_t n) {
  if (!p) return memory::allocate(n, false);
  if (!n) return memory::release(p), nullptr;
  size_t room = (memory::head(p)->size & ~size_t(15)) - 8;
  if (n <= room && (static_cast<char *>(p) >= memory::own || n > room / 2)) return p;
  void *q = memory::allocate(n, false);
  if (q) memcpy(q, p, n < room ? n : room), memory::release(p);
  return q;
}
OPAQUE void *memalign(size_t align, size_t n) {
  if (align <= 16) return memory::allocate(n, false);
  char *p = static_cast<char *>(memory::allocate(n + align, false));
  if (!p) return nullptr;
  char *q = reinterpret_cast<char *>((reinterpret_cast<uintptr_t>(p) + align - 1) & ~uintptr_t(align - 1));
  if (q != p) memory::head(q)->size = memory::head(p)->size - (q - p) + 1;
  return q;
}
void *aligned_alloc(size_t align, size_t n) { return memalign(align, n); }
int posix_memalign(void **p, size_t align, size_t n) { return (*p = memalign(align, n)) ? 0 : ENOMEM; }
OPAQUE size_t malloc_usable_size(void *p) { return p ? (memory::head(p)->size & ~size_t(15)) - 8 : 0; }
}

void
resident_start_memory (void)
{
  memory::start_process ();
}
