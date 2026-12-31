// -identical: objects with the same bytes as those of plain GCC. Included by gccplus.cc.
//
// Nothing here is shared between files, and the compilers get the commands that g++ prints. The first edit of a file starts a
// compiler that reads the file up to a line below its last #include and waits there. For this edit and later ones a copy of it
// reads the rest (resident_wait in resident.cc). Whatever is not certain compiles from the start.
#include <sys/resource.h>

namespace identical {
struct Raw { // what is on disk, with comments
  bool recent = false;  // written so shortly before that the next write could have the same time
  timespec time{}, change{};
  off_t size = -1;
  ino_t inode = 0;
  uint64_t key = 0; // 0: there is no such file
  bool clock = false; // mentions the date or the time
  unsigned round = 0;
};
struct Input { string path; uint64_t key; };
struct Waiting {
  pid_t pid = 0;
  int fd = -1;
  unsigned used = 0;
  bool starting = false; // has not said yet that it waits
  timespec began{};
  vector<Input> inputs; // read above the split
  string messages;      // of the compiler for that part
};
struct Unit {
  vector<string> compiler, assembler;
  vector<Input> inputs; // all files that the object depends on, also places without a file
  bool built = false;
  uint64_t text = 0, object = 0; // of the source and of the object
  bool whole = false;            // cannot wait
  bool itself = false;           // includes itself, so it cannot wait after any edit
  unsigned edited = 0;           // the build that saw the last edit
  Waiting waiting;
  string messages, why; // it cannot wait
  double cpu = 0;
};
static vector<Unit> units;
static std::unordered_map<string, Raw> disk;
static std::mutex disk_lock;
static timespec newest; // change that look saw
static constexpr size_t most_waiting = 8;

static const Raw &look(const string &path) {
  std::lock_guard<std::mutex> hold(disk_lock);
  Raw &r = disk[path];
  if (r.round == g.round) return r;
  r.round = g.round;
  struct stat s;
  if (stat(path.c_str(), &s) || S_ISDIR(s.st_mode)) { r = {}, r.round = g.round; return r; }
  if (r.key && !r.recent && r.size == s.st_size && r.inode == s.st_ino && !memcmp(&r.time, &s.st_mtim, sizeof r.time) && !memcmp(&r.change, &s.st_ctim, sizeof r.change)) return r;
  string text;
  if (!read_file(path, text)) { r = {}, r.round = g.round; return r; }
  r.time = s.st_mtim, r.change = s.st_ctim, r.size = s.st_size, r.inode = s.st_ino, r.recent = just_now(s.st_ctim);
  r.key = hash(text, text.size() + 1) | 1;
  if (std::pair(r.change.tv_sec, r.change.tv_nsec) > std::pair(newest.tv_sec, newest.tv_nsec)) newest = r.change;
  r.clock = text.find("__TIME__") != text.npos || text.find("__DATE__") != text.npos || text.find("__TIMESTAMP__") != text.npos;
  return r;
}
static bool same(const vector<Input> &inputs) {
  return std::all_of(inputs.begin(), inputs.end(), [](const Input &i) { return look(i.path).key == i.key; });
}
// The file is what look saw, and has been since before START.
static bool settled(const string &path, const timespec &start) {
  const Raw &r = look(path);
  struct stat s;
  if (stat(path.c_str(), &s) || S_ISDIR(s.st_mode)) return !r.key;
  return r.key && s.st_ino == r.inode && s.st_size == r.size && !memcmp(&s.st_ctim, &r.change, sizeof r.change) && !memcmp(&s.st_mtim, &r.time, sizeof r.time) &&
         std::pair(r.change.tv_sec, r.change.tv_nsec) < std::pair(start.tv_sec, start.tv_nsec);
}
// Reads the list of a compiler that started at START. False if a file changed since, so that it is not known what was read.
// SOURCE is the file that a compiler waits in: its text may change, unless it also includes itself.
static bool read_inputs(const string &list, const timespec &start, vector<Input> &inputs, const string &source = "", bool *itself = nullptr) {
  string text;
  if (!read_file(list, text)) return false;
  int opened = 0;
  std::set<string> known;
  for (auto &i : inputs) known.insert(i.path);
  for (size_t at = 0, e; (e = text.find('\n', at)) != text.npos; at = e + 1) {
    const string path = text.substr(at + 1, e - at - 1);
    if (!source.empty() && (text[at] == '=' || path == source) && opened++) return *itself = true, false;
    if (path.empty() || path == source || !known.insert(path).second) continue;
    const uint64_t key = look(path).key;
    if ((text[at] == '+') != (key != 0) || !settled(path, start)) return false;
    inputs.push_back({path, key});
  }
  return true;
}
static timespec clock_of_files() { // the clock that files get their times from, which is behind the exact one
  timespec t;
  clock_gettime(CLOCK_REALTIME_COARSE, &t);
  return t;
}

// What GCC looks at besides files: which folders for headers there are, and which programs run. If that changes, all starts anew.
static uint64_t surroundings() {
  uint64_t h = 1;
  auto add = [&](const string &path, bool program) {
    struct stat s{};
    if (stat(path.c_str(), &s)) s = {};
    const uint64_t what[] = {h, s.st_dev, s.st_ino, program ? uint64_t(s.st_size) : 0, program ? uint64_t(s.st_mtim.tv_sec) : 0, program ? uint64_t(s.st_mtim.tv_nsec) : 0};
    h = hash({reinterpret_cast<const char *>(what), sizeof what});
  };
  if (units.empty()) return h;
  const vector<string> &c = units[0].compiler;
  add(c[0], true), add(units[0].assembler[0], true);
  for (size_t k = 1; k < c.size(); ++k)
    for (const char *o : {"-I", "-isystem", "-iquote", "-idirafter", "-isysroot", "-imultilib", "-iprefix"})
      if (c[k] == o && k + 1 < c.size()) add(c[k + 1], false);
      else if (c[k].starts_with(o)) add(c[k].substr(strlen(o)), false);
  return h;
}
// The part of the environment that GCC reads. A server only answers calls with the same.
static string environment() {
  string r;
  for (const char *n : {"PWD", "PATH", "CPATH", "CPLUS_INCLUDE_PATH", "GCC_EXEC_PREFIX", "COMPILER_PATH", "LIBRARY_PATH", "SOURCE_DATE_EPOCH", "LANG", "LANGUAGE", "LC_ALL", "LC_CTYPE", "LC_MESSAGES", "GCC_COLORS", "TMPDIR"})
    if (const char *v = getenv(n)) r += string(n) + "=" + v + '\0';
  std::error_code e;
  return r + fs::current_path(e).string() + '\0';
}

static bool commands() {
  vector<string> cmd = {g.gcc};
  for (auto &f : g.flags) if (f != "-pipe") cmd.push_back(f);
  cmd.push_back("-c"), cmd.push_back("-###");
  cmd.insert(cmd.end(), g.sources.begin(), g.sources.end());
  string out;
  run(cmd, &out);
  vector<vector<string>> compilers, assemblers;
  for (size_t at = 0, e; at < out.size(); at = e + 1) {
    e = std::min(out.find('\n', at), out.size());
    if (out[at] != ' ') continue;
    vector<string> w = words_of(string_view(out).substr(at, e - at));
    if (w.empty()) continue;
    const string name = fs::path(w[0]).filename();
    if (name != "cc1plus" && name != "as") continue;
    for (size_t k = 1; k + 1 < w.size(); ++k) if (w[k] == "-o") { w.erase(w.begin() + k, w.begin() + k + 2); break; }
    if (name == "as") w.pop_back(), assemblers.push_back(w); // the last one is the input
    else {
      if (const char *c = getenv("GCCPLUS_CC1")) w[0] = c;
      compilers.push_back(w);
    }
  }
  if (compilers.size() != g.sources.size() || assemblers.size() != g.sources.size()) {
    g.say += out + "gccplus: g++ does not name the commands for these files\n";
    return false;
  }
  units.clear(), units.resize(g.sources.size());
  for (size_t i = 0; i < units.size(); ++i) units[i].compiler = compilers[i], units[i].assembler = assemblers[i];
  return true;
}

static pid_t start(const vector<string> &cmd, int in, int out, int messages, const vector<string> &environment, int keep = -1) {
  vector<char *> a, e;
  for (auto &s : cmd) a.push_back(const_cast<char *>(s.c_str()));
  a.push_back(nullptr);
  for (char **v = environ; *v; ++v) e.push_back(*v);
  for (auto &s : environment) e.push_back(const_cast<char *>(s.c_str()));
  e.push_back(nullptr);
  pid_t p = vfork();
  if (p == 0) {
    if (in >= 0) dup2(in, 0);
    if (out >= 0) dup2(out, 1);
    if (messages >= 0) dup2(messages, 2);
    if (keep >= 0) dup2(keep, first_fd);
    execvpe(a[0], a.data(), e.data());
    _exit(127);
  }
  return p;
}
static int finish(pid_t p, double *cpu = nullptr) {
  int status = -1;
  rusage u{};
  while (p > 0 && wait4(p, &status, 0, &u) < 0 && errno == EINTR) {}
  if (cpu) *cpu += u.ru_utime.tv_sec + u.ru_stime.tv_sec + (u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e6;
  return status;
}
static int new_file(const string &path) { return open(path.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_APPEND | O_CLOEXEC, 0644); }

static void stop(Unit &u) {
  Waiting &w = u.waiting;
  if (w.fd >= 0) close(w.fd);
  if (w.pid > 0) kill(w.pid, SIGKILL), finish(w.pid);
  w = {};
}

// The usual way: the whole file.
static bool whole(size_t i, vector<Input> &inputs, bool &certain) {
  Unit &u = units[i];
  const string list = object(i, ".list"), log = object(i, ".log");
  unlink(list.c_str());
  const timespec began = clock_of_files();
  int ends[2];
  if (pipe2(ends, O_CLOEXEC)) return false;
  fcntl(ends[1], F_SETPIPE_SZ, 1 << 20);
  const int messages = new_file(log);
  vector<string> as = u.assembler, cc = u.compiler;
  as.push_back("-o"), as.push_back(object(i, ".new.o"));
  cc.push_back("-o"), cc.push_back("-");
  const pid_t a = start(as, ends[0], -1, messages, {});
  const pid_t c = start(cc, -1, ends[1], messages, {"GCCPLUS_INPUTS=" + list});
  close(ends[0]), close(ends[1]), close(messages);
  const int compiled = finish(c, &u.cpu), assembled = finish(a, &u.cpu);
  read_file(log, u.messages);
  inputs.clear();
  certain = read_inputs(list, began, inputs);
  return !compiled && !assembled;
}

static string hear(int fd) {
  char room[256];
  ssize_t n;
  while ((n = recv(fd, room, sizeof room - 1, 0)) < 0 && errno == EINTR) {}
  if (n <= 0) return "";
  room[n] = 0;
  return room;
}

// Starts a compiler that reads the headers and then waits.
static bool start_waiting(size_t i) {
  Unit &u = units[i];
  stop(u);
  string text;
  if (!read_file(g.sources[i], text)) return false;
  size_t place = 0;
  for (size_t at = 0, e; at < text.size(); at = e + 1) {
    e = std::min(text.find('\n', at), text.size());
    size_t k = text.find_first_not_of(" \t", at);
    if (k >= e || text[k] != '#') continue;
    k = text.find_first_not_of(" \t", k + 1);
    if (k < e && !text.compare(k, 7, "include")) place = std::min(e + 1, text.size());
  }
  if (!place) return false;
  int both[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, both)) return false;
  const string list = object(i, ".wait.list");
  unlink(list.c_str());
  u.waiting.began = clock_of_files();
  const int messages = new_file(object(i, ".wait.log"));
  vector<string> cc = u.compiler;
  cc.push_back("-o"), cc.push_back(object(i, ".s"));
  string as;
  for (auto &w : u.assembler) as += w + "\n";
  u.waiting.pid = start(cc, -1, -1, messages, {"GCCPLUS_INPUTS=" + list, format("GCCPLUS_SPLIT=%d %zu", first_fd, place), "GCCPLUS_AS=" + as}, both[1]);
  u.waiting.fd = both[0], u.waiting.starting = true;
  close(both[1]), close(messages);
  return u.waiting.pid > 0;
}
// Whether it waits now, with everything that it read as it is on disk.
static bool finish_waiting(size_t i) {
  Unit &u = units[i];
  u.waiting.starting = false;
  const string answer = hear(u.waiting.fd);
  bool good = answer.starts_with("W");
  u.why = good ? "" : "no place to wait: " + answer;
  if (!good) u.whole = true;
  // The compiler compares the text of the source itself, up to the split.
  if (good && !read_inputs(object(i, ".wait.list"), u.waiting.began, u.waiting.inputs, g.sources[i], &u.itself)) good = false, u.why = u.itself ? "it includes itself" : "a header changed meanwhile";
  for (auto &in : u.waiting.inputs) if (look(in.path).clock) good = false, u.why = in.path + " has the date or time"; // __TIME__ would be that of the start
  read_file(object(i, ".wait.log"), u.waiting.messages);
  if (!good) stop(u);
  return good;
}
static bool rest(size_t i, vector<Input> &inputs, bool &certain, bool &compiled) {
  Unit &u = units[i];
  const string list = object(i, ".list"), log = object(i, ".log");
  unlink(list.c_str());
  const timespec began = clock_of_files();
  string m = object(i, ".new.o") + '\0' + log + '\0' + list + '\0';
  if (send(u.waiting.fd, m.data(), m.size(), MSG_NOSIGNAL) < 0) return u.why = "the compiler is gone", stop(u), false;
  int status = 0;
  long cpu = 0;
  const string answer = hear(u.waiting.fd);
  if (sscanf(answer.c_str(), "D %d %ld", &status, &cpu) != 2 || status == 77) return u.why = "answer " + answer, stop(u), false;
  u.cpu += cpu / 1e6;
  u.waiting.used = g.round;
  read_file(log, u.messages);
  u.messages = u.waiting.messages + u.messages;
  inputs = u.waiting.inputs;
  inputs.push_back({g.sources[i], look(g.sources[i]).key});
  certain = read_inputs(list, began, inputs) && settled(g.sources[i], began);
  compiled = status == 0;
  return true;
}

static bool memory_left() {
  string m(8192, 0); // the size of this file is 0 for fstat
  const int fd = open("/proc/meminfo", O_RDONLY | O_CLOEXEC);
  const ssize_t n = read(fd, m.data(), m.size());
  close(fd);
  m.resize(std::max<ssize_t>(n, 0));
  auto value = [&](const char *name) { size_t at = m.find(name); return at == m.npos ? 0L : atol(m.c_str() + at + strlen(name)); };
  return value("MemAvailable:") * 4 > value("MemTotal:");
}

static bool compile_one(size_t i, bool edited, bool &changed) {
  Unit &u = units[i];
  u.cpu = 0, u.messages.clear();
  const uint64_t text = look(g.sources[i]).key;
  vector<Input> inputs;
  bool certain = false, good = false, done = false;
  if (u.waiting.starting && !(edited && finish_waiting(i))) stop(u);
  if (u.waiting.pid && !same(u.waiting.inputs)) stop(u);
  if (!look(g.sources[i]).clock && !g.once) {
    if (u.waiting.pid) done = rest(i, inputs, certain, good);
    if (!done && edited && !u.whole) {
      if (start_waiting(i) && finish_waiting(i)) done = rest(i, inputs, certain, good);
      else u.whole = true;
    }
  }
  if (!done) good = whole(i, inputs, certain);
  if (!good) { unlink(object(i, ".new.o").c_str()); u.built = false, u.text = text; return false; }
  string bytes;
  read_file(object(i, ".new.o"), bytes);
  const uint64_t made = hash(bytes, bytes.size());
  changed = made != u.object || access(object(i).c_str(), R_OK);
  if (rename(object(i, ".new.o").c_str(), object(i).c_str())) { u.messages += "gccplus: cannot write " + object(i) + "\n"; return false; }
  u.object = made, u.inputs = std::move(inputs), u.text = text, u.built = certain;
  return true;
}

static bool build() {
  const double began = now();
  ++g.round;
  static bool first = true;
  static uint64_t around = 0;
  if (const uint64_t h = surroundings(); units.empty() || h != around) {
    for (auto &u : units) stop(u);
    if (!commands()) return false;
    around = surroundings();
    g.link.clear(), g.relink = true;
    if (g.files.empty()) for (auto &s : g.sources) g.files.push_back({}), g.files.back().path = s;
  }
  vector<size_t> todo;
  vector<char> edited(units.size());
  size_t own = 0;
  for (size_t i = 0; i < units.size(); ++i) {
    Unit &u = units[i];
    if (u.built && same(u.inputs)) continue;
    todo.push_back(i);
    if (!first && look(g.sources[i]).key != u.text) edited[i] = own++ < most_waiting, u.whole = u.itself, u.edited = g.round;
  }
  // Room for new ones: those that waited longest end
  vector<Unit *> all;
  size_t more = 0;
  for (size_t i = 0; i < units.size(); ++i)
    if (units[i].waiting.pid) all.push_back(&units[i]);
    else more += edited[i];
  std::sort(all.begin(), all.end(), [](Unit *a, Unit *b) { return a->waiting.used < b->waiting.used; });
  for (size_t k = 0; k < all.size() && (all.size() - k + more > most_waiting || !memory_left()); ++k) stop(*all[k]);
  if (own && !memory_left()) {
    std::fill(edited.begin(), edited.end(), 0);
    if (g.verbose) g.say += "little memory is free: no compiler waits\n";
  }
  // A file that changed within the current tick of the clock could change again without a trace.
  for (int n = 0; n < 40 && !todo.empty(); ++n) {
    const timespec t = clock_of_files();
    if (std::pair(newest.tv_sec, newest.tv_nsec) < std::pair(t.tv_sec, t.tv_nsec)) break;
    usleep(500);
  }
  std::atomic<size_t> next = 0;
  std::atomic<bool> good = true, changed = false;
  vector<std::thread> workers;
  auto work = [&] {
    for (size_t n; (n = next++) < todo.size();) {
      bool other = false;
      if (!compile_one(todo[n], edited[todo[n]], other)) good = false;
      if (other) changed = true;
    }
  };
  for (size_t n = 0; n < std::min<size_t>(g.jobs, todo.size()); ++n) workers.emplace_back(work);
  for (auto &w : workers) w.join();
  double cpu = 0;
  for (size_t i : todo) g.say += units[i].messages, cpu += units[i].cpu;
  if (g.verbose) for (size_t i : todo) if (!units[i].why.empty()) g.say += g.sources[i] + " compiled as a whole: " + std::exchange(units[i].why, "") + "\n";
  first = false;
  if (changed) g.relink = true;
  if (!good) return false;
  const double compiled = now();
  bool ok = true;
  if (g.relink || access(g.out.c_str(), X_OK)) {
    string log;
    ok = link_program(log);
    if (!ok) log.clear(), link_program(log, true);
    g.say += log;
    g.relink = !ok;
  }
  if (g.verbose) {
    size_t waiting = 0;
    for (auto &u : units) waiting += u.waiting.pid != 0;
    g.say += format("identical: %zu files, compile %.2f s (%.1f s CPU), link %.2f s, all %.2f s, %zu compilers wait\n", todo.size(), compiled - began, cpu, now() - compiled, now() - began, waiting);
  }
  return ok;
}
static void end() { for (auto &u : units) stop(u); }

// After the answer: compilers for the files that are likely to change next. These are the ones that changed last, also before
// this server started. A new call does not have to wait for them.
static void prepare() {
  if (units.empty()) return;
  ++g.round;
  size_t count = 0;
  for (auto &u : units) count += u.waiting.pid != 0;
  vector<timespec> times(units.size());
  for (size_t i = 0; i < units.size(); ++i) {
    struct stat s;
    if (!stat(g.sources[i].c_str(), &s)) times[i] = s.st_mtim;
  }
  auto sorted = times;
  std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end(), [](auto &a, auto &b) { return a.tv_sec < b.tv_sec; });
  const time_t usual = sorted[sorted.size() / 2].tv_sec; // a checkout gives all files about the same time
  vector<size_t> next;
  for (size_t i = 0; i < units.size(); ++i)
    if (const Unit &u = units[i]; !u.waiting.pid && !u.whole && u.built && (u.edited || times[i].tv_sec > usual + 60) && !look(g.sources[i]).clock) next.push_back(i);
  std::sort(next.begin(), next.end(), [&](size_t a, size_t b) {
    if (units[a].edited != units[b].edited) return units[a].edited > units[b].edited;
    return std::pair(times[a].tv_sec, times[a].tv_nsec) > std::pair(times[b].tv_sec, times[b].tv_nsec);
  });
  const size_t most = std::min<size_t>(most_waiting, std::max(1u, g.jobs / 2));
  for (size_t k = 0, started = 0; k < next.size() && count < most_waiting && started < most && memory_left(); ++k)
    if (start_waiting(next[k])) ++count, ++started;
}

// Options that write other files next to the object, or read some.
static const char *unsupported() {
  for (auto &f : g.flags)
    for (const char *o : {"-gsplit-dwarf", "--coverage", "-fprofile", "-ftest-coverage", "-flto", "-save-temps", "-fdump", "-dump", "-M", "-S", "-E", "-fcallgraph-info", "-fstack-usage", "-fmodules", "-fplugin", "-specs", "-wrapper", "-frecord-gcc-switches", "@", "-x"})
      if (f.starts_with(o)) return f.c_str();
  return nullptr;
}
} // namespace identical
