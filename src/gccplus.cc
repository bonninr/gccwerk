// gccplus: fast C++ builds for quick iteration, made from GCC and mold.
//
//   gccplus [-j N] [-o app] [-objdir DIR] [-v] [-once] [-fresh] [-exact] [-identical] [-idle MINUTES] -- <g++ flags> a.cc b.cc ... [libraries]
//   gccplus -stop [-objdir DIR]
//
// The first call starts a server. It keeps cc1plus processes in memory, called layers, that have parsed the shared
// headers. Each layer is a fork of the one before it with more headers. A source file compiles in a fork of the last
// layer. After an edit, only the files that include something changed compile again.
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <chrono>
#include <cstdarg>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <elf.h>
#include <linux/futex.h>
#include <fcntl.h>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <poll.h>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <utility>
#include <unordered_set>
#include <vector>

using std::string, std::string_view, std::vector;
namespace fs = std::filesystem;

static double now() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static string format(const char *f, ...) {
  va_list a;
  va_start(a, f);
  char *s = nullptr;
  int n = vasprintf(&s, f, a);
  va_end(a);
  string r(s, n);
  free(s);
  return r;
}
static bool read_file(const string &path, string &text) {
  int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  struct stat s;
  fstat(fd, &s);
  text.resize(s.st_size);
  size_t at = 0;
  for (ssize_t n; at < text.size() && (n = read(fd, text.data() + at, text.size() - at)) > 0;) at += n;
  close(fd);
  text.resize(at);
  return true;
}
static bool write_file(const string &path, string_view text) {
  FILE *f = fopen(path.c_str(), "we");
  if (!f) return false;
  bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
  return !fclose(f) && ok;
}
static uint64_t hash(string_view s, uint64_t h = 0x9e3779b97f4a7c15) {
  for (; s.size() >= 8; s.remove_prefix(8)) {
    uint64_t w;
    memcpy(&w, s.data(), 8);
    h = (h ^ w) * 0xff51afd7ed558ccd, h ^= h >> 32;
  }
  for (unsigned char c : s) h = (h ^ c) * 0x100000001b3;
  h ^= h >> 29;
  return h * 0xc4ceb9fe1a85ec53;
}
// Runs a command and returns its status. Its messages go to `out`.
static int run(const vector<string> &cmd, string *out = nullptr) {
  int ends[2];
  if (pipe2(ends, O_CLOEXEC)) return -1;
  pid_t p = vfork();
  if (p == 0) {
    vector<char *> a;
    for (auto &s : cmd) a.push_back(const_cast<char *>(s.c_str()));
    a.push_back(nullptr);
    dup2(ends[1], 1), dup2(ends[1], 2);
    execvp(a[0], a.data());
    _exit(127);
  }
  close(ends[1]);
  char room[65536];
  for (ssize_t n; (n = read(ends[0], room, sizeof room)) > 0 || (n < 0 && errno == EINTR);)
    if (out && n > 0) out->append(room, n);
  close(ends[0]);
  int status;
  while (waitpid(p, &status, 0) < 0 && errno == EINTR) {}
  return status;
}
static bool ends_with_any(string_view s, std::initializer_list<const char *> all) {
  return std::any_of(all.begin(), all.end(), [&](const char *e) { return s.ends_with(e); });
}

// The text without comments. Line breaks stay, as code can use its line number.
static string without_comments(string_view s) {
  string r;
  r.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    if (s[i] == '/' && i + 1 < s.size() && s[i + 1] == '/') {
      while (i < s.size() && s[i] != '\n') i += s[i] == '\\' && i + 1 < s.size() ? 2 : 1;
      while (!r.empty() && (r.back() == ' ' || r.back() == '\t')) r.pop_back();
    } else if (s[i] == '/' && i + 1 < s.size() && s[i + 1] == '*') {
      size_t e = s.find("*/", i + 2);
      e = e == s.npos ? s.size() : e + 2;
      r += ' ';
      for (; i < e; ++i) if (s[i] == '\n') r += '\n';
    } else if (s[i] == 'R' && i + 1 < s.size() && s[i + 1] == '"') {
      size_t open = s.find('(', i);
      if (open == s.npos || open - i > 18) { r += s[i++]; continue; }
      string end = ")" + string(s.substr(i + 2, open - i - 2)) + "\"";
      size_t e = s.find(end, open);
      e = e == s.npos ? s.size() : e + end.size();
      r += s.substr(i, e - i), i = e;
    } else if (s[i] == '"' || (s[i] == '\'' && !(i && isalnum((unsigned char)s[i - 1])))) {
      const char q = s[i];
      r += s[i++];
      while (i < s.size() && s[i] != q && s[i] != '\n') {
        if (s[i] == '\\' && i + 1 < s.size()) r += s[i++];
        r += s[i++];
      }
      if (i < s.size()) r += s[i++];
    } else r += s[i++];
  }
  return r;
}

struct Text { // of a file on disk
  timespec time{};
  off_t size = -1;
  ino_t inode = 0;
  uint64_t key = 0; // without comments
  unsigned round = 0; // the build that looked at it last
  // If only bodies of functions changed since the shared headers loaded, bodies.o has the new ones and KEY stays the old one.
  uint64_t real = 0;     // the key of what is there now
  string text;           // that text
  string base;           // the text of the shared headers in memory, if it is another one
  uint64_t base_key = 0; // its key
};
static constexpr int max_layers = 10, first_fd = 64;
static constexpr int max_stay = 3; // compilers that stay for the next edit of a file
struct File {
  string path;
  uint64_t key = 0;            // what the object was made from
  vector<Text *> needs;        // all headers, also indirect ones
  unsigned needs_of = 0;       // the state of the include graph that they are from, 0 if not known
  vector<string> notes;        // headers that it includes itself
  std::set<string> shared;     // those of the layers that it needs, as the layers spell them
  int layer = 0;               // where it started the first time, see layer_of
  uint64_t includes = 0;       // its first #include lines
  bool plain = false;          // compiles without the shared headers
  int most = max_layers;       // starts from this layer at the latest: 0 to share no headers, 1 for those of the system
  bool fits = false;           // compiled with shared headers once, so an error now is one of the file
  bool built = false;
  uint64_t headers = 0;        // the part of the key for what it includes
  bool base = false;           // the object from before the first edit is in N.base.o, for functions from headers
  bool keep = false;           // compiles now with that
  string text;                 // what N.o was made from
  string edits;                // function mode: where the text differs from that
  string reads;                // the text that compiles now
  bool part = false;           // N.part.o has functions that changed since N.o, and N.old.o is N.o with jumps to them
  bool try_part = false;       // compiles now in function mode
  string made;                 // the object that the compiler writes
  bool again = false;          // has a copy of an inlined function that changed
  int stay = -1;               // compiles now in this compiler, which stayed from an edit before
  bool moved = false;          // lines moved since that one, and code after the edit still has the old numbers
  size_t size = 0;
  double start = 0, time = 0, user = 0, kernel = 0;
};
// A compiler that stays after an edit, see `stay` in resident.cc. The next edit of the file goes on from there.
struct Stay {
  size_t file = 0;
  pid_t pid = 0;       // when it is ready
  bool good = false;   // the file compiled, and nothing else compiled it since
  bool made = false;   // by the compiler that runs now
  string text, bodies; // what it has read: the file, and new bodies of functions in headers
  uint64_t headers = 0;
  unsigned used = 0;
};
struct Layer {
  int fd = -1;
  pid_t pid = 0;
  bool ready = false;
  vector<string> headers; // as in #include
};

#ifndef GCCPLUS_VERSION
#define GCCPLUS_VERSION "development"
#endif
static struct {
  string objdir = "gccplus.o", out = "a.out";
  unsigned jobs = std::max(1u, std::thread::hardware_concurrency());
  bool verbose = false, once = false, fresh = false, stop = false;
  double idle = 0; // minutes without a call after which the server ends, 0 for never
  vector<string> flags, libs, sources, dirs;
  string gcc = "g++", mold = "mold";
  string libraries;              // of the GCC in the package. Programs look there for libstdc++
  vector<File> files;
  vector<Layer> layers;
  vector<vector<string>> groups; // headers of the layers
  bool late = false;             // the last group has the headers that need others
  size_t lacking = 0;            // the first layer without some of its headers, as they have errors now
  bool changed = false;          // a file is another one than in the last build
  std::unordered_map<string, Text> texts;
  std::unordered_map<string, std::set<string>> graph; // who includes what
  unsigned graph_state = 1, round = 1;
  std::unordered_set<string> words;                   // in the shared headers
  vector<string> link;
  bool exact = false, identical = false, optimised = false, relink = false;
  bool bodies = false; // bodies.o is part of the program. With optimization there is none, but files compile with the bodies
  struct Body { string hash; bool inlined; };
  std::map<string, Body> applied; // the functions in it. Files compile with them too, for what is inlined
  int listener = -1; // a new call stops work in the background
  int fds[max_layers + max_stay][2];
  Stay stays[max_stay];
  string bodies_for;  // what `bodies` has
  pid_t root = 0;
  int claims_fd = -1;
  int reached_fd = -1;       // see live
  uint32_t *answers = nullptr;
  uint64_t *reached = nullptr;
  uint64_t *claims = nullptr;
  size_t slots = 0;
  string say; // for the client
  std::unordered_set<string> pending; // headers that no layer has yet, while the layers load for the first time
  std::deque<string> finished;        // answers of compilers that came meanwhile
} g;
static void start_early(int layer);
static int early_event();
static constexpr size_t live_files = 1 << 16, live_slots = 1 << 20; // of the table for what the program reaches

static void stamp(const char *what) {
  static const bool on = getenv("GCCPLUS_TIMES");
  if (on && g.verbose) g.say += format("at %.4f server: %s\n", fmod(now(), 1000), what);
}
static string object(size_t i, const char *ext = ".o") { return g.objdir + "/" + std::to_string(i) + ext; }

// Files get the time of a clock that moves every few milliseconds. The next write of this one could have the same time.
static bool just_now(const timespec &t) {
  timespec at;
  clock_gettime(CLOCK_REALTIME_COARSE, &at);
  return (at.tv_sec - t.tv_sec) * 1e3 + (at.tv_nsec - t.tv_nsec) / 1e6 < 20;
}
// Each build looks at a file once, at its start. So an edit during a build counts for the next one.
static uint64_t key_of(const string &path, Text &t) {
  if (t.round == g.round) return t.key;
  t.round = g.round;
  struct stat s;
  if (stat(path.c_str(), &s)) return t.size = -1, t.key = t.real = 1;
  if (t.size == s.st_size && t.inode == s.st_ino && t.time.tv_sec == s.st_mtim.tv_sec && t.time.tv_nsec == s.st_mtim.tv_nsec) return t.key;
  string text;
  read_file(path, text);
  if (t.size >= 0 && t.base.empty()) t.base = std::move(t.text), t.base_key = t.key;
  t.time = s.st_mtim, t.size = s.st_size, t.inode = s.st_ino;
  if (just_now(s.st_mtim)) t.time = {}; // look again in the next build
  t.key = t.real = hash(without_comments(text)), g.changed = true;
  if (t.real == t.base_key) t.base.clear();
  if (!path.starts_with("/usr/")) t.text = std::move(text);
  return t.key;
}
static uint64_t key_of(const string &path) { return key_of(path, g.texts[path]); }

// Everything that these include, directly or not, and these.
static std::set<string> closure(const vector<string> &from) {
  std::set<string> all;
  vector<string> todo = from;
  while (!todo.empty()) {
    string f = std::move(todo.back());
    todo.pop_back();
    if (!all.insert(f).second) continue;
    if (auto it = g.graph.find(f); it != g.graph.end())
      for (auto &h : it->second) if (!all.count(h)) todo.push_back(h);
  }
  return all;
}

// The words of a shell command as `g++ -###` prints it.
static vector<string> words_of(string_view line) {
  vector<string> r;
  string w;
  bool quoted = false, any = false;
  for (size_t i = 0; i < line.size(); ++i) {
    char c = line[i];
    if (c == '\\' && i + 1 < line.size()) w += line[++i], any = true;
    else if (c == '"') quoted = !quoted, any = true;
    else if (c == ' ' && !quoted) { if (any) r.push_back(w); w.clear(), any = false; }
    else w += c, any = true;
  }
  if (any) r.push_back(w);
  return r;
}
static vector<string> command_with(const vector<string> &cmd, const char *program) {
  string out;
  run(cmd, &out);
  for (size_t at = 0; at < out.size();) {
    size_t e = std::min(out.find('\n', at), out.size());
    if (string_view line(out.data() + at, e - at); line.starts_with(" ")) {
      vector<string> w = words_of(line);
      if (!w.empty() && fs::path(w[0]).filename() == program) return w;
    }
    at = e + 1;
  }
  return {};
}

struct Include { string name; bool angle; };
// What a text includes outside of any #if, and which macros it changes before that.
static vector<Include> includes_of(const string &text, vector<string> *macros = nullptr) {
  vector<Include> r;
  size_t last = 0;
  int depth = 0;
  vector<std::pair<size_t, string>> changed;
  const string s = without_comments(text);
  for (size_t at = 0; at < s.size();) {
    size_t e = std::min(s.find('\n', at), s.size());
    string_view l(s.data() + at, e - at);
    size_t p = l.find_first_not_of(" \t");
    if (p != l.npos && l[p] == '#') {
      l.remove_prefix(p + 1);
      l.remove_prefix(std::min(l.find_first_not_of(" \t"), l.size()));
      if (l.starts_with("if")) ++depth;
      else if (l.starts_with("endif")) --depth;
      else if (l.starts_with("include")) {
        last = at;
        if (size_t q = l.find_first_of("\"<"); q != l.npos && depth == 0) {
          size_t f = l.find(l[q] == '"' ? '"' : '>', q + 1);
          if (f != l.npos) r.push_back({string(l.substr(q + 1, f - q - 1)), l[q] == '<'});
        }
      } else if (l.starts_with("define") || l.starts_with("undef")) {
        l.remove_prefix(l.find_first_of(" \t") == l.npos ? l.size() : l.find_first_of(" \t"));
        l.remove_prefix(std::min(l.find_first_not_of(" \t"), l.size()));
        size_t n = 0;
        while (n < l.size() && (isalnum((unsigned char)l[n]) || l[n] == '_')) ++n;
        changed.push_back({at, string(l.substr(0, n))});
      }
    }
    at = e + 1;
  }
  if (macros) for (auto &[at, m] : changed) if (at < last) macros->push_back(m);
  return r;
}
static bool guarded(const string &text) {
  if (text.find("#pragma once") != text.npos) return true;
  const string s = without_comments(text);
  size_t p = s.find('#');
  if (p == s.npos) return false;
  p = s.find_first_not_of(" \t", p + 1);
  return p != s.npos && (!s.compare(p, 6, "ifndef") || !s.compare(p, 4, "if !"));
}

// The macro changes and includes of a file, in order, also those inside of #if. By text, as the file may never have compiled.
struct Directive { char kind; string name; }; // 'm' a macro, 'q' and 'a' an include with quotes and with angles
struct Scan { uint64_t key = 0; vector<Directive> all; std::unordered_set<string> words; };
static const Scan &scan(const string &path) {
  static std::unordered_map<string, Scan> known;
  Scan &r = known[path];
  const uint64_t key = key_of(path);
  if (r.key == key) return r;
  r = {key, {}, {}};
  string text;
  read_file(path, text);
  const string s = without_comments(text);
  auto word_at = [&](size_t &i) {
    size_t b = i;
    while (i < s.size() && (isalnum((unsigned char)s[i]) || s[i] == '_')) ++i;
    return s.substr(b, i - b);
  };
  for (size_t i = 0; i < s.size();) {
    if (string w = word_at(i); !w.empty()) r.words.insert(std::move(w)); else ++i;
  }
  for (size_t at = 0; at < s.size(); at = std::min(s.find('\n', at), s.size()) + 1) {
    size_t i = s.find_first_not_of(" \t", at);
    if (i == s.npos) break;
    if (s[i] != '#') continue;
    i = s.find_first_not_of(" \t", i + 1);
    if (i == s.npos) break;
    const string w = word_at(i);
    i = std::min(s.find_first_not_of(" \t", i), s.size());
    if (w == "define" || w == "undef") r.all.push_back({'m', word_at(i)});
    else if (w.starts_with("include") && i < s.size() && (s[i] == '"' || s[i] == '<'))
      if (size_t e = s.find(s[i] == '"' ? '"' : '>', i + 1); e != s.npos) r.all.push_back({s[i] == '"' ? 'q' : 'a', s.substr(i + 1, e - i - 1)});
  }
  return r;
}

// The headers that at least two files include, in groups of one layer each: first those of the system.
static void choose_headers() {
  struct Use { unsigned count = 0; size_t order = 0; bool system = false; };
  std::map<string, Use> uses;
  size_t order = 0;
  std::unordered_map<string, string> resolved;
  for (auto &f : g.files) {
    string text;
    read_file(f.path, text);
    f.size = text.size();
    std::set<string> seen;
    for (auto &i : includes_of(text)) {
      string path, spelled = i.angle ? "<" + i.name + ">" : "\"" + i.name + "\"";
      if (!i.angle)
        if (string p = (fs::path(f.path).parent_path() / i.name).string(); !access(p.c_str(), R_OK)) path = fs::absolute(p).lexically_normal().string(), spelled = "\"" + path + "\"";
      string found = path;
      for (auto &d : g.dirs) {
        if (!found.empty() && found != path) break;
        string p = d + "/" + i.name;
        if (access(p.c_str(), R_OK)) continue;
        string whole = fs::absolute(p).lexically_normal().string();
        if (path.empty() || whole == path) { found = whole, spelled = i.angle ? "<" + i.name + ">" : "\"" + i.name + "\""; break; }
      }
      if (found.empty() && !i.angle) continue;
      if (!found.empty()) {
        auto [it, added] = resolved.try_emplace(found, spelled);
        if (added) { string h; if (!read_file(found, h) || !guarded(h)) it->second = ""; }
        if (it->second.empty()) continue;
        spelled = it->second;
      }
      if (!seen.insert(spelled).second) continue;
      Use &u = uses[spelled];
      if (!u.count++) u.order = order++;
      u.system = found.empty();
    }
  }
  vector<std::pair<string, Use>> all(uses.begin(), uses.end());
  std::erase_if(all, [](auto &u) { return u.second.count < 2; });
  std::sort(all.begin(), all.end(), [](auto &a, auto &b) {
    if (a.second.system != b.second.system) return a.second.system;
    return a.second.count != b.second.count ? a.second.count > b.second.count : a.second.order < b.second.order;
  });
  g.groups.clear();
  vector<string> system, own;
  for (auto &[h, u] : all) (u.system ? system : own).push_back(h);
  if (!system.empty()) g.groups.push_back(system);
  // Which of them a file needs, also through headers that are not shared.
  const std::set<string> shared(own.begin(), own.end());
  for (auto &f : g.files) {
    f.shared.clear();
    std::unordered_set<string> seen;
    vector<string> todo = {fs::absolute(f.path).lexically_normal().string()};
    while (!todo.empty()) {
      const string from = std::move(todo.back());
      todo.pop_back();
      for (auto &[kind, name] : scan(from).all) {
        if (kind == 'm') continue;
        string path = kind == 'q' ? (fs::path(from).parent_path() / name).lexically_normal().string() : "";
        for (size_t d = 0; (path.empty() || access(path.c_str(), R_OK)) && d < g.dirs.size(); ++d)
          if (path = fs::absolute(g.dirs[d] + "/" + name).lexically_normal().string(); access(path.c_str(), R_OK)) path.clear();
        if (path.empty() || access(path.c_str(), R_OK) || !seen.insert(path).second) continue;
        if (auto it = resolved.find(path); it != resolved.end() && shared.count(it->second)) f.shared.insert(it->second);
        else todo.push_back(path);
      }
    }
  }
  const size_t parts = std::min<size_t>(own.size(), 5);
  for (size_t k = 0; k < parts; ++k) g.groups.emplace_back(own.begin() + own.size() * k / parts, own.begin() + own.size() * (k + 1) / parts);
}

// Absolute, so that a header has one name however it is included.
static const string &whole_path(const string &p) {
  static std::unordered_map<string, string> known;
  auto [it, added] = known.try_emplace(p);
  if (added) it->second = fs::absolute(p).lexically_normal().string();
  return it->second;
}
static void read_notes(const string &path, vector<string> *direct = nullptr, const string &self = "") {
  string text;
  if (!read_file(path, text)) return;
  for (size_t at = 0; at < text.size();) {
    size_t tab = text.find('\t', at), e = text.find('\n', at);
    if (tab == text.npos || e == text.npos) break;
    const string from = whole_path(text.substr(at, tab - at)), to = whole_path(text.substr(tab + 1, e - tab - 1));
    at = e + 1;
    if (to.ends_with(".o.cc") && from.ends_with("/gccplus-main.cc")) continue; // the text of changed functions, under a new name each time
    if (direct && from == self) direct->push_back(to);
    if (g.graph[from].insert(to).second) ++g.graph_state;
  }
}

static bool ask(int layer, const vector<string> &fields) {
  string m;
  for (auto &f : fields) m += f, m += '\0';
  return send(g.fds[layer][0], m.data(), m.size(), MSG_NOSIGNAL) >= 0;
}
static bool hear(int layer, string &m, int wait = -1) {
  pollfd p{g.fds[layer][0], POLLIN, 0};
  if (poll(&p, 1, wait) <= 0) return false;
  char room[8192];
  ssize_t n = recv(g.fds[layer][0], room, sizeof room, 0);
  if (n <= 0) return false;
  m.assign(room, n - 1);
  return true;
}

static void drop_stay(int s) {
  Stay &w = g.stays[s];
  for (string m; hear(max_layers + s, m, 0);) if (int pid; sscanf(m.c_str(), "R 0 %d", &pid) == 1) w.pid = pid;
  if (w.pid) kill(w.pid, SIGKILL);
  w = {};
}
// The one that can compile this file now.
static int stay_of(size_t i) {
  for (int s = 0; s < max_stay; ++s) {
    Stay &w = g.stays[s];
    if (!w.good || w.file != i) continue;
    for (string m; !w.pid && hear(max_layers + s, m, 0);) if (int pid; sscanf(m.c_str(), "R 0 %d", &pid) == 1) w.pid = pid;
    if (w.pid) return s;
  }
  return -1;
}
static void drop_layers(size_t from) {
  if (from < g.layers.size()) for (int s = 0; s < max_stay; ++s) drop_stay(s);
  for (size_t k = g.layers.size(); k-- > from;) {
    const pid_t p = k ? g.layers[k].pid : g.root;
    if (p && !kill(p, SIGKILL)) {
      if (k == 0) waitpid(p, nullptr, 0);
      else for (string m; hear(k - 1, m, 5000) && m != "X " + std::to_string(p);) if (m[0] == 'D' || m[0] == 'G') g.finished.push_back(m);
    }
    if (k == 0) g.root = 0;
    for (string m; hear(k, m, 0);) {}
  }
  if (from < g.layers.size()) g.layers.resize(from);
}

// Waits for the answer of a new layer: process and number of errors. The layer can end instead.
static int layer_ready(int k, vector<size_t> *without = nullptr) {
  int errors = -1;
  auto next = [&](int wait) { // a message of the layer; true when it is ready
    string m;
    if (!hear(k, m, wait)) return false;
    int pid;
    if (sscanf(m.c_str(), "P %d", &pid) == 1) g.layers[k].pid = pid; // the process that loads it now
    if (sscanf(m.c_str(), "R %d %d", &errors, &pid) != 2) return false;
    g.layers[k].pid = pid, g.layers[k].ready = true;
    std::istringstream rest(m.substr(2));
    size_t n;
    for (rest >> n >> n; without && rest >> n;) without->push_back(n);
    return true;
  };
  for (string m;;) {
    if (k) start_early(k - 1);
    pollfd all[max_layers + 1];
    for (int j = 0; j <= k; ++j) all[j] = {g.fds[j][0], POLLIN, 0};
    all[k + 1] = {early_event(), POLLIN, 0};
    poll(all, k + 2, 200);
    if (all[k].revents) {
      if (next(0)) return errors;
      continue;
    }
    if (waitpid(g.root, nullptr, WNOHANG) == g.root) { g.root = 0; return -1; }
    for (int j = 0; j < k; ++j) {
      if (!all[j].revents || !hear(j, m, 0)) continue;
      if (m[0] == 'D' || m[0] == 'G') { g.finished.push_back(m); continue; }
      if (j != k - 1 || m[0] != 'X') continue;
      // It can also be an assembler whose compiler was stopped. What the layer said before counts first.
      for (pollfd p{g.fds[k][0], POLLIN, 0}; poll(&p, 1, 0) > 0;)
        if (next(0)) return errors;
      if (m.substr(2) == std::to_string(g.layers[k].pid)) return -1; // as after a missing header
    }
  }
}

static bool start_root() {
  string text;
  for (int i = 0; i <= max_layers; ++i) text += "#pragma GCC gccplus_step\n";
  const string main_file = g.objdir + "/gccplus-main.cc";
  write_file(main_file, text);
  vector<string> cmd = {g.gcc};
  cmd.insert(cmd.end(), g.flags.begin(), g.flags.end());
  for (const char *a : {"-w", "-S", "-o", "/dev/null", "-###", "--param", "ggc-min-heapsize=16000000"}) cmd.push_back(a);
  if (std::find(g.flags.begin(), g.flags.end(), "-Wall") != g.flags.end()) std::erase(cmd, "-w");
  cmd.push_back(main_file);
  vector<string> cc1 = command_with(cmd, "cc1plus");
  if (cc1.empty()) { g.say += "gccplus: cannot run " + g.gcc + "\n"; return false; }
  cc1.push_back("-quiet");
  if (const char *c = getenv("GCCPLUS_CC1")) cc1[0] = c;
  // The compiler starts the assembler itself, with the options of g++ for these flags.
  vector<string> as = {g.gcc};
  as.insert(as.end(), g.flags.begin(), g.flags.end());
  for (const char *a : {"-c", "-o", "/dev/null", "-###"}) as.push_back(a);
  as.push_back(main_file), as = command_with(as, "as");
  string assembler;
  for (size_t k = 0; k < as.size(); ++k) {
    if (as[k] == "-o") { ++k; continue; }
    if (k + 1 < as.size()) assembler += as[k] + "\n"; // the last one is the input
  }
  g.root = fork();
  if (g.root == 0) {
    if (!assembler.empty()) setenv("GCCPLUS_AS", assembler.c_str(), 1);
    for (int k = 0; k < max_layers + max_stay; ++k) dup2(g.fds[k][1], first_fd + k);
    fcntl(g.claims_fd, F_SETFD, 0);
    if (g.answers) fcntl(g.reached_fd, F_SETFD, 0), setenv("GCCPLUS_REACHED", format("%d %zu %zu", g.reached_fd, live_files, live_slots).c_str(), 1);
    setenv("GCCPLUS_FD", std::to_string(first_fd).c_str(), 1);
    setenv("GCCPLUS_CLAIMS", format("%d %zu", g.claims_fd, g.slots).c_str(), 1);
    int log = open((g.objdir + "/layers.log").c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0644);
    dup2(log, 1), dup2(log, 2);
    vector<char *> a;
    for (auto &s : cc1) a.push_back(const_cast<char *>(s.c_str()));
    a.push_back(nullptr);
    execv(a[0], a.data());
    _exit(127);
  }
  g.layers.assign(1, {});
  if (layer_ready(0)) { g.say += "gccplus: this cc1plus cannot stay in memory\n"; return false; }
  return true;
}

static bool load(const vector<string> &headers, vector<size_t> &without) {
  const int k = g.layers.size();
  string text;
  for (size_t n = 0; n < headers.size(); ++n) text += format("#pragma GCC gccplus_header\n#ifndef GCCPLUS_SKIP_%d_%zu\n#include %s\n#endif\n", k, n, headers[n].c_str());
  const string list = format("%s/layer%d.h", g.objdir.c_str(), k), notes = format("%s/layer%d.notes", g.objdir.c_str(), k);
  write_file(list, text), unlink(notes.c_str());
  g.layers.push_back({});
  g.layers[k].headers = headers;
  ask(k - 1, {"L", list, notes});
  if (layer_ready(k, &without) == 0) return read_notes(notes), true;
  drop_layers(k);
  return false;
}
// Loads a group of headers. If they do not compile, finds the ones to leave out.
// Loads the headers without those that have errors, which it returns. The messages name them.
static vector<string> load_some(vector<string> headers) {
  vector<string> failed;
  const string log = g.objdir + "/layers.log", mark = format("/layer%zu.h:", g.layers.size());
  while (!headers.empty() && g.layers.size() < max_layers) {
    std::error_code e;
    const size_t before = fs::file_size(log, e);
    vector<size_t> without; // the compiler went on without these
    const bool good = load(headers, without);
    if (g.layers.empty()) break;
    std::set<size_t> lines(without.begin(), without.end());
    if (!good) { // an error that shows after the last header, as in a template
      string text;
      read_file(log, text);
      for (size_t at = e ? 0 : before; (at = text.find(mark, at)) != text.npos;)
        if (size_t n = strtoul(text.c_str() + (at += mark.size()), nullptr, 10); n && (n - 1) / 4 < headers.size()) lines.insert((n - 1) / 4);
      if (lines.empty()) lines.insert(headers.size() - 1);
    }
    for (size_t n : lines) failed.push_back(headers[n]);
    for (auto n = lines.rbegin(); n != lines.rend(); ++n) headers.erase(headers.begin() + *n);
    if (!good) continue;
    if (headers.empty()) drop_layers(g.layers.size() - 1);
    else g.layers.back().headers = headers;
    break;
  }
  return failed;
}
static void load_layers() {
  if (g.layers.empty() && !start_root()) return;
  g.words.clear(), g.lacking = 0;
  static bool first = true; // later, a header with an error stays in its group for when that is fixed
  vector<string> late; // may need headers of a later group
  g.pending.clear();
  if (first) for (auto &group : g.groups) g.pending.insert(group.begin(), group.end());
  for (size_t n = g.layers.size() - 1; n < g.groups.size() && g.layers.size() < max_layers;) {
    const size_t k = g.layers.size();
    const double t = now();
    const bool last = n + 1 == g.groups.size();
    vector<string> failed = load_some(g.groups[n]);
    if (first) {
      if (g.layers.size() > k) for (auto &h : g.layers[k].headers) g.pending.erase(h);
      if (g.late) for (auto &h : failed) g.pending.erase(h); // no layer will have these
    }
    if (g.verbose) g.say += format("layer %zu: %zu headers, %.2f s, %zu not usable\n", k, g.groups[n].size(), now() - t, failed.size());
    if (!first && !failed.empty() && !g.lacking) g.lacking = k;
    if (g.layers.size() == k && !first) break; // the groups after it wait
    if (first) {
      if (g.layers.size() == k) g.groups.erase(g.groups.begin() + n);
      else g.groups[n++] = g.layers[k].headers;
      if (!g.late) late.insert(late.end(), failed.begin(), failed.end());
      if (last && !late.empty()) g.groups.push_back(late), late.clear(), g.late = true;
    } else ++n;
  }
  first = false;
  g.pending.clear(), g.words.clear();
}

static string find_header(const Directive &d, const string &from) {
  if (d.kind == 'q')
    if (string p = (fs::path(from).parent_path() / d.name).string(); !access(p.c_str(), R_OK)) return whole_path(p);
  for (auto &dir : g.dirs)
    if (string p = dir + "/" + d.name; !access(p.c_str(), R_OK)) return whole_path(p);
  return "";
}
// Adds a header and all that it includes. Those of the system have no path here and stay names.
static void add_headers(const Directive &d, const string &from, std::set<string> &own, std::set<string> &system) {
  const string p = find_header(d, from);
  if (p.empty()) { system.insert(d.name); return; }
  if (!own.insert(p).second) return;
  for (auto &i : scan(p).all) if (i.kind != 'm') add_headers(i, p, own, system);
}

// Shared headers were read before the file. That is wrong if the file changes a macro and later includes one of them for the
// first time that mentions it.
static bool misfit(const File &f) {
  const auto &all = scan(f.path).all;
  size_t last = all.size();
  while (last && all[last - 1].kind == 'm') --last;
  if (std::none_of(all.begin(), all.begin() + last, [](auto &d) { return d.kind == 'm'; })) return false;
  std::set<string> shared, own, system;
  for (size_t k = 1; k < g.layers.size(); ++k)
    for (auto &h : closure({whole_path(format("%s/layer%zu.h", g.objdir.c_str(), k))})) shared.insert(h);
  if (g.words.empty())
    for (auto &h : shared) if (h.starts_with("/usr/") || h.find("/include/c++/") != h.npos || h.find("/lib/gcc/") != h.npos)
      for (auto &w : scan(h).words) g.words.insert(w);
  std::set<string> changed;
  for (size_t i = 0; i < last; ++i) {
    if (all[i].kind == 'm') { changed.insert(all[i].name); continue; }
    std::set<string> before = own, before_system = system;
    add_headers(all[i], f.path, own, system);
    if (changed.empty()) continue;
    for (auto &h : own) if (!before.count(h) && shared.count(h))
      for (auto &m : changed) if (scan(h).words.count(m)) return true;
    if (system.size() > before_system.size())
      for (auto &m : changed) if (g.words.count(m)) return true;
  }
  return false;
}

// Files without shared headers compile in processes of their own, next to the others. A thread waits for each.
struct Plain { std::thread thread; string log; bool good = false; };
static struct {
  std::mutex lock;
  std::deque<size_t> done;
  int event = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
} plain_ones;

static std::unique_ptr<Plain> start_plain(size_t i) {
  vector<string> cmd = {g.gcc};
  static const string own = [] { // once: another g++ may just start this compiler
    const char *c = getenv("GCCPLUS_CC1");
    if (!c) return string();
    const string folder = fs::absolute(g.objdir) / "cc1";
    std::error_code e;
    fs::create_directories(folder, e), fs::remove(folder + "/cc1plus", e), fs::create_symlink(c, folder + "/cc1plus", e);
    return "-B" + folder;
  }();
  if (!own.empty()) cmd.push_back(own); // the same compiler as for the other files
  cmd.insert(cmd.end(), g.flags.begin(), g.flags.end());
  for (string a : {string("-c"), string("-MD"), string("-MF"), object(i, ".d"), string("-o"), object(i, ".new.o"), g.files[i].path}) cmd.push_back(a);
  auto r = std::make_unique<Plain>();
  r->thread = std::thread([i, cmd, p = r.get()] {
    p->good = !run(cmd, &p->log);
    std::lock_guard<std::mutex> hold(plain_ones.lock);
    plain_ones.done.push_back(i);
    if (eventfd_write(plain_ones.event, 1)) {}
  });
  return r;
}
// Takes over what such a compiler wrote.
static bool plain_result(size_t i) {
  File &f = g.files[i];
  string text;
  read_file(object(i, ".d"), text);
  f.notes.clear(), f.needs_of = 0;
  for (size_t at = text.find(':') + 1; at < text.size();) {
    at = text.find_first_not_of(" \\\n", at);
    if (at == text.npos) break;
    size_t e = std::min(text.find_first_of(" \n", at), text.size());
    f.notes.push_back(whole_path(text.substr(at, e - at))), at = e;
  }
  return !rename(object(i, ".new.o").c_str(), object(i).c_str());
}

static uint64_t key_of_headers(File &f) {
  if (f.needs_of != g.graph_state) {
    f.needs.clear();
    for (auto &p : closure(f.notes)) if (!p.starts_with("/usr/")) key_of(p), f.needs.push_back(&g.texts[p]);
    f.needs_of = g.graph_state;
  }
  uint64_t h = 1;
  for (Text *t : f.needs) h = (h ^ t->key) * 0x100000001b3, h ^= h >> 31;
  return h;
}

static uint64_t key_with_headers(File &f) { return hash("source", key_of(f.path) ^ key_of_headers(f) * 31); }

// Gives back what these files emit. The next file that needs it claims it. With RESERVE, each file has the first right to what
// it had: with optimization, the same functions then get the same code, see resident-reuse.cc.
static constexpr uint64_t since_edit = 0x800000, too_large = 0x400000, reserved = 0x200000, owner = 0xffffff & ~too_large & ~reserved; // see resident.cc
static bool any_reserved = false;
static void leave_claims(const vector<size_t> &files, bool reserve = false) {
  if (reserve) any_reserved = true;
  std::unordered_set<uint64_t> all;
  for (size_t i : files) {
    all.insert((i + 1) | since_edit);
    if (!g.files[i].keep) all.insert(i + 1);
  }
  for (size_t k = 0; k < g.slots; ++k)
    if (uint64_t c = g.claims[k]; (c & owner) && all.count(c & owner)) g.claims[k] = reserve ? c | reserved : c & ~owner & ~reserved;
}
// What the files did not take again is free.
static void end_reserved() {
  if (!std::exchange(any_reserved, false)) return;
  for (size_t k = 0; k < g.slots; ++k)
    if (uint64_t c = g.claims[k]; c & reserved) g.claims[k] = c & ~owner & ~reserved;
}

// Makes the object from before an edit into one that has only its functions from headers. The new object has all the others,
// so their symbols become undefined here, and the start-up code goes.
static bool make_base(size_t i) {
  string o;
  if (!read_file(object(i), o) || o.size() < sizeof(Elf64_Ehdr)) return false;
  auto *e = reinterpret_cast<Elf64_Ehdr *>(o.data());
  auto *s = reinterpret_cast<Elf64_Shdr *>(o.data() + e->e_shoff);
  if (!e->e_shnum) return false; // more than 65,279 sections
  const char *names = o.data() + s[e->e_shstrndx].sh_offset;
  vector<char> dead(e->e_shnum);
  for (int k = 1; k < e->e_shnum; ++k) {
    if (s[k].sh_flags & SHF_GROUP) continue;
    dead[k] = true;
    string_view n = names + s[k].sh_name;
    if (s[k].sh_type == SHT_INIT_ARRAY || s[k].sh_type == SHT_FINI_ARRAY || n.starts_with(".ctors") || n.starts_with(".dtors")) s[k].sh_type = SHT_PROGBITS, s[k].sh_flags = SHF_EXCLUDE;
  }
  for (int k = 1; k < e->e_shnum; ++k) {
    if (s[k].sh_type == SHT_SYMTAB_SHNDX) return false;
    if (s[k].sh_type != SHT_SYMTAB) continue;
    auto *y = reinterpret_cast<Elf64_Sym *>(o.data() + s[k].sh_offset);
    for (size_t n = s[k].sh_info; n < s[k].sh_size / sizeof *y; ++n)
      if (y[n].st_shndx == SHN_COMMON || (y[n].st_shndx != SHN_UNDEF && y[n].st_shndx < e->e_shnum && dead[y[n].st_shndx]))
        y[n].st_shndx = SHN_UNDEF, y[n].st_value = y[n].st_size = 0, y[n].st_info = ELF64_ST_INFO(ELF64_ST_BIND(y[n].st_info), STT_NOTYPE);
  }
  return write_file(object(i, ".base.o"), o);
}

// Which lines of A are not in B, and the other way round, by the algorithm of Myers. False if there are too many.
static bool find_changes(const string_view *a, size_t n, const string_view *b, size_t m, vector<char> &gone, vector<char> &added) {
  constexpr int most = 500;
  gone.assign(n, 0), added.assign(m, 0);
  vector<vector<int>> all;
  vector<int> v(2 * most + 3, 0);
  int *const at = v.data() + most + 1; // by x - y: the largest x
  int x = 0, y = 0, d = 0;
  for (;; ++d) {
    if (d > most) return false;
    all.push_back(v);
    bool done = false;
    for (int k = -d; k <= d && !done; k += 2) {
      x = k == -d || (k != d && at[k - 1] < at[k + 1]) ? at[k + 1] : at[k - 1] + 1, y = x - k;
      while (x < int(n) && y < int(m) && a[x] == b[y]) ++x, ++y;
      at[k] = x, done = x >= int(n) && y >= int(m);
    }
    if (done) break;
  }
  for (x = int(n), y = int(m); d > 0; --d) {
    const int *old = all[d].data() + most + 1, k = x - y;
    const bool down = k == -d || (k != d && old[k - 1] < old[k + 1]);
    x = old[down ? k + 1 : k - 1], y = x - (down ? k + 1 : k - 1);
    if (down) { if (y < int(m)) added[y] = 1; }
    else if (x < int(n)) gone[x] = 1;
  }
  return true;
}

// Where a text differs from the old one, as "line:column-line:column;" from the first new character to after the last.
// With BOTH, the same place in the old text and "=" come first. Empty if function mode would not do.
static string find_edits(const string &old_text, const string &new_text, bool both = false) {
  const string olds = without_comments(old_text), news = without_comments(new_text);
  auto lines = [](const string &s) {
    vector<string_view> r;
    for (size_t at = 0; at < s.size();) {
      size_t e = std::min(s.find('\n', at), s.size());
      r.emplace_back(s.data() + at, e - at), at = e + 1;
    }
    return r;
  };
  const vector<string_view> a = lines(olds), b = lines(news), raw = lines(new_text), old_raw = lines(old_text);
  size_t p = 0, s = 0;
  while (p < a.size() && p < b.size() && a[p] == b[p]) ++p;
  while (s < a.size() - p && s < b.size() - p && a[a.size() - 1 - s] == b[b.size() - 1 - s]) ++s;
  const size_t n = a.size() - p - s, m = b.size() - p - s;
  struct Hunk { size_t a0, a1, b0, b1; };
  vector<Hunk> hunks;
  vector<char> gone, added;
  if (!n || !m || (n * m > 4000000 && !find_changes(&a[p], n, &b[p], m, gone, added))) hunks.push_back({p, p + n, p, p + m});
  else if (!gone.empty())
    for (size_t i = 0, j = 0; i < n || j < m;) {
      Hunk h{p + i, 0, p + j, 0};
      while ((i < n && gone[i]) || (j < m && added[j])) if (i < n && gone[i]) ++i; else ++j;
      h.a1 = p + i, h.b1 = p + j;
      if (h.a0 == h.a1 && h.b0 == h.b1) ++i, ++j;
      else hunks.push_back(h);
    }
  else {
    vector<unsigned> best((n + 1) * (m + 1)); // longest common subsequence
    auto at = [&](size_t i, size_t j) -> unsigned & { return best[i * (m + 1) + j]; };
    for (size_t i = n; i-- > 0;)
      for (size_t j = m; j-- > 0;) at(i, j) = a[p + i] == b[p + j] ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
    for (size_t i = 0, j = 0; i < n || j < m;) {
      if (i < n && j < m && a[p + i] == b[p + j]) { ++i, ++j; continue; }
      Hunk h{p + i, 0, p + j, 0};
      while ((i < n || j < m) && !(i < n && j < m && a[p + i] == b[p + j])) {
        if (j == m || (i < n && at(i + 1, j) >= at(i, j + 1))) ++i; else ++j;
      }
      h.a1 = p + i, h.b1 = p + j, hunks.push_back(h);
    }
  }
  if (hunks.size() > 12) return "";
  // Directives need the whole file. So does a change in how the braces nest.
  auto directive = [](const vector<string_view> &l, size_t from, size_t to) {
    for (size_t i = from; i < to; ++i) {
      size_t c = l[i].find_first_not_of(" \t");
      if ((c != string_view::npos && l[i][c] == '#') || l[i].ends_with('\\')) return true;
    }
    return from > 0 && l[from - 1].ends_with('\\');
  };
  auto nesting = [](const vector<string_view> &l, size_t from, size_t to) {
    int depth = 0, least = 0;
    for (size_t i = from; i < to; ++i)
      for (size_t c = 0; c < l[i].size(); ++c) {
        char x = l[i][c];
        if (x == '"' || (x == '\'' && !(c && isalnum((unsigned char)l[i][c - 1])))) {
          for (++c; c < l[i].size() && l[i][c] != x; ++c) if (l[i][c] == '\\') ++c;
        } else if (x == '{') ++depth;
        else if (x == '}') least = std::min(least, --depth);
      }
    return std::pair(least, depth);
  };
  // Lines next to each other can be in different functions.
  vector<Hunk> single;
  for (auto &h : hunks) {
    bool each = h.a1 - h.a0 == h.b1 - h.b0;
    for (size_t i = 0; each && i < h.a1 - h.a0; ++i) each = nesting(a, h.a0 + i, h.a0 + i + 1) == nesting(b, h.b0 + i, h.b0 + i + 1);
    if (!each) { single.push_back(h); continue; }
    for (size_t i = 0; i < h.a1 - h.a0; ++i)
      if (a[h.a0 + i] != b[h.b0 + i]) single.push_back({h.a0 + i, h.a0 + i + 1, h.b0 + i, h.b0 + i + 1});
  }
  if (single.size() <= 12) hunks = std::move(single);
  string r;
  for (auto &h : hunks) {
    if (directive(a, h.a0, h.a1) || directive(b, h.b0, h.b1)) return "";
    auto x = nesting(a, h.a0, h.a1), y = nesting(b, h.b0, h.b1);
    if (x != y && (x != std::pair(0, 0) || y != std::pair(0, 0))) return "";
    size_t l1 = h.b0, c1 = 0, l2 = h.b1, c2 = 0, o1 = h.a0, o2 = h.a1, d2 = 0;
    if (h.a0 < h.a1 && h.b0 < h.b1) {
      string_view f = old_raw[h.a0], g1 = raw[h.b0], e = old_raw[h.a1 - 1], g2 = raw[h.b1 - 1];
      while (c1 < f.size() && c1 < g1.size() && f[c1] == g1[c1]) ++c1;
      size_t back = 0, most = std::min(e.size() - (h.a1 - h.a0 == 1 ? c1 : 0), g2.size() - (h.b1 - h.b0 == 1 ? c1 : 0));
      while (back < most && e[e.size() - 1 - back] == g2[g2.size() - 1 - back]) ++back;
      l2 = h.b1 - 1, c2 = g2.size() - back, o2 = h.a1 - 1, d2 = e.size() - back;
    }
    if (both) r += format("%zu:%zu-%zu:%zu=", o1 + 1, c1 + 1, o2 + 1, d2 + 1);
    r += format("%zu:%zu-%zu:%zu;", l1 + 1, c1 + 1, l2 + 1, c2 + 1);
  }
  return r;
}

// The names that an object defines, one in each line. A local one that is there twice does not count.
static void names_in(const string &path, string &names) {
  string o;
  if (!read_file(path, o) || o.size() < sizeof(Elf64_Ehdr)) return;
  auto *e = reinterpret_cast<const Elf64_Ehdr *>(o.data());
  auto *s = reinterpret_cast<const Elf64_Shdr *>(o.data() + e->e_shoff);
  for (int i = 0; i < e->e_shnum; ++i) {
    if (s[i].sh_type != SHT_SYMTAB) continue;
    auto *y = reinterpret_cast<const Elf64_Sym *>(o.data() + s[i].sh_offset);
    const char *text = o.data() + s[s[i].sh_link].sh_offset;
    std::unordered_map<string_view, int> locals;
    for (size_t k = 0; k < s[i].sh_info; ++k) ++locals[text + y[k].st_name];
    for (size_t k = 1; k < s[i].sh_size / sizeof *y; ++k)
      if (y[k].st_shndx != SHN_UNDEF && y[k].st_shndx < SHN_LORESERVE && y[k].st_name && ELF64_ST_TYPE(y[k].st_info) != STT_SECTION && (k >= s[i].sh_info || locals[text + y[k].st_name] == 1))
        names += text + y[k].st_name, names += '\n';
  }
}

// The jump from old code to new code: its bytes, where the relocation goes, and that relocation.
struct Jump { string_view code; size_t at; uint32_t type; int64_t add; };
static const Jump *jump_for(int machine) {
  using namespace std::literals;
  static const std::map<int, Jump> all = {
    {62, {"\xe9\0\0\0\0"sv, 1, 4, -4}},                   // x86-64: jmp, R_X86_64_PLT32
    {183, {"\0\0\0\x14"sv, 0, 282, 0}},                    // AArch64: b, R_AARCH64_JUMP26
    {243, {"\x17\x03\0\0\x67\0\x03\0"sv, 0, 19, 0}},      // RISC-V: auipc t1; jr t1, R_RISCV_CALL_PLT
    {21, {"\0\0\0\x48"sv, 0, 10, 0}},                      // POWER, little endian: b, R_PPC64_REL24
    {22, {"\xc0\xf4\0\0\0\0"sv, 2, 20, 2}},                // z/Architecture: jg, R_390_PLT32DBL
    {258, {"\0\0\0\x50"sv, 0, 66, 0}},                     // LoongArch: b, R_LARCH_B26
  };
  auto it = all.find(machine);
  return it == all.end() ? nullptr : &it->second;
}

// N.old.o: the object from before the edits. Its local names get public ones too, for the new code, and each function
// that has new code starts with a jump to that.
static bool make_old(size_t i, const std::set<string> &changed) {
  string o;
  if (!read_file(object(i), o) || o.size() < sizeof(Elf64_Ehdr)) return false;
  auto sections = [&] { return reinterpret_cast<Elf64_Shdr *>(o.data() + reinterpret_cast<Elf64_Ehdr *>(o.data())->e_shoff); };
  const int count = reinterpret_cast<Elf64_Ehdr *>(o.data())->e_shnum, machine = reinterpret_cast<Elf64_Ehdr *>(o.data())->e_machine;
  const Jump *jump = jump_for(machine);
  if (!jump) return false;
  int table = 0;
  for (int k = 1; k < count; ++k) {
    if (sections()[k].sh_type == SHT_SYMTAB_SHNDX) return false;
    if (sections()[k].sh_type == SHT_SYMTAB) table = k;
  }
  if (!count || !table) return false;
  const Elf64_Shdr st = sections()[table], ss = sections()[st.sh_link];
  vector<Elf64_Sym> y(st.sh_size / sizeof(Elf64_Sym));
  memcpy(y.data(), o.data() + st.sh_offset, st.sh_size);
  string text = o.substr(ss.sh_offset, ss.sh_size);
  std::unordered_map<string, int> locals;
  for (size_t k = 1; k < st.sh_info; ++k) ++locals[text.c_str() + y[k].st_name];
  std::map<int, vector<Elf64_Rela>> more;
  size_t done = 0;
  const size_t before = y.size();
  auto add = [&](const string &name, Elf64_Sym s) { s.st_name = text.size(), text += name, text += '\0', y.push_back(s); };
  for (size_t k = 1; k < before; ++k) {
    const Elf64_Sym s = y[k];
    const int type = ELF64_ST_TYPE(s.st_info);
    if (s.st_shndx == SHN_UNDEF || s.st_shndx >= SHN_LORESERVE || !s.st_name || (type != STT_FUNC && type != STT_OBJECT && type != STT_TLS)) continue;
    const string name = text.c_str() + s.st_name;
    if (k < st.sh_info && locals[name] == 1) {
      Elf64_Sym a = s;
      a.st_info = ELF64_ST_INFO(STB_GLOBAL, type), a.st_other = (s.st_other & ~3) | STV_HIDDEN;
      add(name + ".gp" + std::to_string(i), a);
    }
    if (type != STT_FUNC || !changed.count(name)) continue;
    // On POWER a function has a second entry, after the code that finds its data. Both entries have to reach the jump.
    const size_t entry = machine == 21 ? ((1u << (s.st_other >> 5)) >> 2) << 2 : 0, start = s.st_value + entry;
    if (s.st_size < entry + jump->code.size()) return false;
    ++done;
    Elf64_Sym u{};
    u.st_info = ELF64_ST_INFO(STB_GLOBAL, STT_NOTYPE), u.st_other = STV_HIDDEN;
    add(name + ".gp" + std::to_string(i) + "n", u);
    o.replace(sections()[s.st_shndx].sh_offset + start, jump->code.size(), jump->code);
    more[s.st_shndx].push_back({start + jump->at, ELF64_R_INFO(y.size() - 1, jump->type), jump->add});
  }
  if (done != changed.size()) return false;
  auto put = [&](int k, const void *data, size_t size) {
    o.resize((o.size() + 15) & ~size_t(15));
    sections()[k].sh_offset = o.size(), sections()[k].sh_size = size;
    o.append(static_cast<const char *>(data), size);
  };
  for (auto &[section, added] : more) {
    int k = 1;
    while (k < count && !(sections()[k].sh_type == SHT_RELA && int(sections()[k].sh_info) == section)) ++k;
    if (k == count) return false;
    vector<Elf64_Rela> all(sections()[k].sh_size / sizeof(Elf64_Rela));
    memcpy(all.data(), o.data() + sections()[k].sh_offset, sections()[k].sh_size);
    std::set<uint64_t> starts;
    for (auto &r : added) starts.insert(r.r_offset - jump->at);
    std::erase_if(all, [&](auto &r) { auto it = starts.upper_bound(r.r_offset); return it != starts.begin() && r.r_offset < *--it + jump->code.size(); });
    all.insert(all.end(), added.begin(), added.end());
    std::sort(all.begin(), all.end(), [](auto &p, auto &q) { return p.r_offset < q.r_offset; });
    put(k, all.data(), all.size() * sizeof all[0]);
  }
  put(table, y.data(), y.size() * sizeof y[0]);
  put(st.sh_link, text.data(), text.size());
  return write_file(object(i, ".old.o"), o);
}

// The compiler names the functions that it made in function mode.
static bool finish_part(size_t i, string &log) {
  std::set<string> changed;
  string rest;
  const string mark = "gccplus: new code: ";
  for (size_t at = 0; at < log.size();) {
    size_t e = std::min(log.find('\n', at), log.size());
    if (!log.compare(at, mark.size(), mark)) changed.insert(log.substr(at + mark.size(), e - at - mark.size()));
    else rest += log.substr(at, e + 1 - at);
    at = e + 1;
  }
  log = rest;
  return !changed.empty() && make_old(i, changed);
}

// Files that compile. The first build starts with them while the layers still load.
static uint64_t owners_mark() {
  uint64_t h = hash("owners 1");
  for (auto &a : g.flags) h = hash(a, h);
  for (auto &f : g.files) h = hash(f.path, h);
  return h;
}
static bool link_command(string &log) {
  if (g.link.empty()) {
    vector<string> cmd = {g.gcc};
    cmd.insert(cmd.end(), g.flags.begin(), g.flags.end());
    for (const char *a : {"-###", "-fuse-ld=mold", "-o", "GCCPLUS_OUT", "GCCPLUS_OBJECTS.o"}) cmd.push_back(a);
    cmd.insert(cmd.end(), g.libs.begin(), g.libs.end());
    vector<string> found = command_with(cmd, "collect2");
    if (found.empty()) { log = "gccplus: g++ names no linker\n"; return false; }
    found[0] = g.mold;
    if (!g.libraries.empty()) found.insert(found.begin() + 1, {"-rpath", g.libraries});
    for (size_t i = 0; i < found.size(); ++i) {
      if (found[i] == "-plugin") { ++i; continue; }
      if (found[i].starts_with("-plugin-opt") || found[i] == "-fuse-ld=mold") continue;
      g.link.push_back(found[i]);
    }
  }
  return true;
}

// What the program reaches from its start on. Before the optimizations each compiler writes what the functions and
// variables of its file use, and leaves out what nothing reaches. The first build waits until all files are known. Later
// ones start from the names of before, and compile a file again when an edit reaches something that it left out.
//
// A virtual table needs only the functions at places that some code calls. A place has a key that all files with the table
// agree on, see slot_key in resident.cc. The other places get the function that ends the program after a pure virtual call.
namespace live {
struct Slot { uint32_t table, function; uint64_t key; }; // the function at a place of the table, if that is called
struct Call { uint32_t from, unused; uint64_t key; };    // of a place, in the function FROM or in any
struct Graph {
  vector<uint64_t> names;       // of the definitions, then of what else they use; 0 for a local one
  vector<uint32_t> first, uses; // uses of definition d: uses[first[d]] to uses[first[d + 1] - 1]
  vector<uint32_t> roots;
  string kinds;                 // 0 local, 1 one for the program, 2 in each file that uses it, 3 in this one for all
  vector<Slot> slots;           // by table
  vector<Call> calls;           // by function
  vector<char> seen;
  size_t work = 0;              // a guess for the time to compile what is reached
  bool answered = false;
};
struct Place { uint32_t file, node, next; };
static vector<std::unique_ptr<Graph>> graphs; // by file
static vector<Place> places(1);               // the public definitions
static std::unordered_map<uint64_t, uint32_t> where;
static std::unordered_set<uint64_t> roots, in_libraries, wanted_by_libraries;
static vector<std::pair<uint32_t, uint32_t>> todo;
static std::set<size_t> again; // left out something that is reached now
static size_t count = 0;
static bool known = false;     // the names of an earlier build are there
static bool open = false;      // a library can call virtual functions
static std::unordered_map<uint64_t, vector<std::pair<uint32_t, uint32_t>>> not_called; // key: file and place in slots
static constexpr size_t most_files = live_files, slots = live_slots;

static uint64_t key(string_view s) { // as in resident.cc
  uint64_t h = 0xcbf29ce484222325;
  for (unsigned char c : s) h = (h ^ c) * 0x100000001b3;
  h ^= h >> 32;
  return (h * 0x9e3779b97f4a7c15) | 1;
}
static bool possible() {
  if (!g.optimised || g.identical || g.exact || getenv("GCCPLUS_KEEP_UNUSED")) return false;
  static const vector<string_view> harmless = {"-Wl,-rpath", "-Wl,--as-needed", "-Wl,--no-as-needed", "-Wl,-O", "-Wl,--gc-sections", "-Wl,--build-id", "-Wl,--start-group", "-Wl,--end-group",
                                               "-Wl,-z", "-Wl,-s", "-Wl,--strip", "-Wl,-Bstatic", "-Wl,-Bdynamic", "-Wl,--hash-style", "-Wl,-L", "-Wl,-l", "-Wl,--threads", "-Wl,-Map", "-Wl,--no-undefined"};
  for (auto *all : {&g.flags, &g.libs})
    for (string_view a : *all) {
      if (a == "-shared" || a == "-r" || a == "-rdynamic" || a == "-c" || a == "-S" || a == "-E" || a == "--coverage" || a == "-Xlinker" || a == "-pg") return false;
      for (string_view p : {"-flto", "-fprofile", "-ftest-coverage", "-fkeep", "-fplugin", "-u", "-T", "-specs", "-fwhole", "-fopenmp-target", "-foffload"}) if (a.starts_with(p)) return false;
      if (a.starts_with("-Wl,") && std::none_of(harmless.begin(), harmless.end(), [&](auto h) { return a.starts_with(h); })) return false;
      if (a.starts_with("-Wl,") && (a.find("dynamic-list") != a.npos || a.find("export") != a.npos || a.find("version-script") != a.npos)) return false;
    }
  return true;
}
static void prepare() {
  g.reached_fd = memfd_create("reached", MFD_CLOEXEC);
  if (ftruncate(g.reached_fd, most_files * 4 + slots * 8)) perror("gccplus"), exit(1);
  g.answers = static_cast<uint32_t *>(mmap(nullptr, most_files * 4 + slots * 8, PROT_READ | PROT_WRITE, MAP_SHARED, g.reached_fd, 0));
  g.reached = reinterpret_cast<uint64_t *>(g.answers + most_files);
  setenv("GCCPLUS_CALLS", fs::absolute(g.objdir).c_str(), 1);
  for (auto *all : {&g.flags, &g.libs})
    for (string_view a : *all) if (a.starts_with("-nostd") || a.starts_with("-nodefault") || a.starts_with("-fvtable-verify")) open = true;
  if (getenv("GCCPLUS_KEEP_VIRTUAL")) open = true;
}
static bool on() { return g.answers && g.files.size() < most_files; }
static bool has(uint64_t h) {
  for (size_t i = h & (slots - 1);; i = (i + 1) & (slots - 1))
    if (g.reached[i] == h) return true;
    else if (!g.reached[i]) return false;
}
static void visit(uint32_t file, uint32_t node) {
  Graph &x = *graphs[file];
  if (node < x.seen.size() && !std::exchange(x.seen[node], true)) todo.push_back({file, node});
}
static void reach(uint64_t h) {
  if (!h || has(h) || count > slots / 4 * 3) return;
  size_t i = h & (slots - 1);
  while (g.reached[i]) i = (i + 1) & (slots - 1);
  __atomic_store_n(&g.reached[i], h, __ATOMIC_RELEASE), ++count;
  auto w = where.find(h);
  if (w == where.end()) return;
  for (uint32_t p = w->second; p; p = places[p].next) {
    if (!graphs[places[p].file]) continue;
    Graph &x = *graphs[places[p].file];
    if (x.answered && x.kinds[places[p].node] != 2) again.insert(places[p].file);
    visit(places[p].file, places[p].node);
  }
}
static void use(uint32_t file, uint32_t node) { visit(file, node), reach(graphs[file]->names[node]); }
static void call(uint64_t key) {
  if (has(key)) return;
  reach(key);
  if (auto w = not_called.extract(key); !w.empty())
    for (auto [file, k] : w.mapped()) {
      if (!graphs[file] || k >= graphs[file]->slots.size() || graphs[file]->slots[k].key != key) continue; // of before
      if (graphs[file]->answered) again.insert(file);
      use(file, graphs[file]->slots[k].function);
    }
}
static void walk() {
  while (!todo.empty()) {
    auto [file, node] = todo.back();
    todo.pop_back();
    Graph &x = *graphs[file];
    if (x.kinds[node]) reach(x.names[node]);
    x.work += 4 + x.first[node + 1] - x.first[node];
    for (uint32_t u = x.first[node]; u < x.first[node + 1]; ++u) use(file, x.uses[u]);
    for (auto c = std::lower_bound(x.calls.begin(), x.calls.end(), node, [](auto &a, uint32_t n) { return a.from < n; }); c != x.calls.end() && c->from == node; ++c) call(c->key);
    for (auto s = std::lower_bound(x.slots.begin(), x.slots.end(), node, [](auto &a, uint32_t n) { return a.table < n; }); s != x.slots.end() && s->table == node; ++s)
      if (open || has(s->key)) use(file, s->function);
      else not_called[s->key].push_back({file, uint32_t(s - x.slots.begin())});
  }
}
static void root(uint64_t h) {
  if (roots.insert(h).second && known) reach(h), walk();
}
static void start_at(size_t i) {
  Graph &x = *graphs[i];
  for (uint32_t r : x.roots) visit(i, r);
  for (auto c = x.calls.rbegin(); c != x.calls.rend() && c->from == ~0u; ++c) call(c->key);
  for (uint32_t d = 0; d < x.kinds.size(); ++d)
    if (x.kinds[d] && (has(x.names[d]) || (x.kinds[d] == 1 ? in_libraries : wanted_by_libraries).count(x.names[d]))) visit(i, d);
  walk();
}
// The names that an object or a library has, and those that it lacks.
static void names_of(string_view o, bool all, bool own = true) {
  if (o.size() < sizeof(Elf64_Ehdr) || o.substr(0, 4) != ELFMAG) return;
  auto *e = reinterpret_cast<const Elf64_Ehdr *>(o.data());
  if (e->e_shoff + e->e_shnum * sizeof(Elf64_Shdr) > o.size()) return;
  auto *s = reinterpret_cast<const Elf64_Shdr *>(o.data() + e->e_shoff);
  for (int i = 0; i < e->e_shnum; ++i) {
    if (s[i].sh_type != (e->e_type == ET_DYN ? SHT_DYNSYM : SHT_SYMTAB)) continue;
    for (size_t k = 0; k < s[i].sh_size / sizeof(Elf64_Sym); ++k) {
      Elf64_Sym y;
      memcpy(&y, o.data() + s[i].sh_offset + k * sizeof y, sizeof y);
      if (!y.st_name || ELF64_ST_BIND(y.st_info) == STB_LOCAL) continue;
      const char *name = o.data() + s[s[i].sh_link].sh_offset + y.st_name;
      const uint64_t h = key(name);
      if (!own && !strncmp(name, "_Z", 2) && strncmp(name, "_ZGV", 4)) open = true; // not the vector functions of the C library
      if (!all) { if (y.st_shndx == SHN_UNDEF) root(h); continue; }
      in_libraries.insert(h);
      if (y.st_shndx == SHN_UNDEF) wanted_by_libraries.insert(h);
    }
  }
}
static void read_library(const string &path, const vector<string> &dirs, int depth = 0) {
  static std::set<string> done;
  if (!done.insert(path).second || depth > 3) return;
  string text;
  if (!read_file(path, text)) return;
  // The ones that belong to the compiler call virtual functions only of classes in system headers.
  const string file = fs::path(path).filename();
  const bool own = file.starts_with("libstdc++") || file.starts_with("libsupc++") || file.starts_with("libgcc") || file.starts_with("crt");
  if (text.starts_with("!<arch>\n")) {
    for (size_t at = 8; at + 60 <= text.size();) {
      const size_t size = strtoul(text.c_str() + at + 48, nullptr, 10);
      string part = text.substr(at + 60, size); // for the alignment
      names_of(part, true, own), at += 60 + size + size % 2;
    }
  } else if (text.starts_with(ELFMAG)) names_of(text, true, own);
  else if (text.size() < 65536) // a script of the linker that names the libraries
    for (auto &w : words_of(text)) {
      if (w[0] == '/') read_library(w, dirs, depth + 1);
      if (w.starts_with("-l")) for (auto &d : dirs) if (!access((d + "/lib" + w.substr(2) + ".so").c_str(), R_OK)) { read_library(d + "/lib" + w.substr(2) + ".so", dirs, depth + 1); break; }
    }
}
static void read_libraries() {
  static bool done = false;
  if (std::exchange(done, true)) return;
  string log;
  if (!link_command(log)) return;
  vector<string> dirs;
  bool only_static = false;
  for (auto &a : g.link) if (a.starts_with("-L")) dirs.push_back(a.substr(2));
  for (size_t i = 1; i < g.link.size(); ++i) {
    const string &a = g.link[i];
    if (a == "-static" || a == "-Bstatic") only_static = true;
    if (a == "-Bdynamic") only_static = false;
    if (a.starts_with("-l")) {
      for (auto &d : dirs) {
        const string so = d + "/lib" + a.substr(2) + ".so", ar = d + "/lib" + a.substr(2) + ".a";
        if (!only_static && !access(so.c_str(), R_OK)) { read_library(so, dirs); break; }
        if (!access(ar.c_str(), R_OK)) { read_library(ar, dirs); break; }
      }
    } else if (a[0] != '-' && a.find('/') != a.npos && g.link[i - 1] != "-dynamic-linker" && g.link[i - 1] != "-o") read_library(a, dirs);
    else if (a[0] != '-' && ends_with_any(a, {".a", ".o", ".so"}) && a != "GCCPLUS_OBJECTS.o") read_library(a, dirs);
  }
  root(key("main")), root(key("_start"));
}
static bool add(size_t i) {
  if (graphs.size() < g.files.size()) graphs.resize(g.files.size());
  graphs[i].reset(), again.erase(i);
  string b;
  uint32_t head[7];
  if (!read_file(object(i, ".log.nothrow.graph"), b) || b.size() < sizeof head) return false;
  memcpy(head, b.data(), sizeof head);
  auto [d, n, u, r, words, slots_there, calls_there] = head;
  if (b.size() != sizeof head + 8ull * (n + words) + 4ull * (d + 1) + 4ull * u + 4ull * r + d + sizeof(Slot) * slots_there + sizeof(Call) * calls_there) return false;
  auto x = std::make_unique<Graph>();
  const char *at = b.data() + sizeof head;
  auto take = [&](auto &v, size_t k) { v.resize(k), memcpy(v.data(), at, k * sizeof v[0]), at += k * sizeof v[0]; };
  vector<uint64_t> in_asm;
  take(x->names, n), take(in_asm, words), take(x->first, d + 1), take(x->uses, u), take(x->roots, r), take(x->kinds, d), take(x->slots, slots_there), take(x->calls, calls_there);
  x->seen.assign(d, false);
  for (uint32_t k = 0; k < d; ++k) {
    if (!x->kinds[k]) continue;
    uint32_t &head_of = where[x->names[k]];
    places.push_back({uint32_t(i), k, head_of}), head_of = places.size() - 1;
  }
  graphs[i] = std::move(x);
  for (uint64_t h : in_asm) root(h);
  return true;
}
static void answer(size_t i, uint32_t what) {
  if (what == 1 && i < graphs.size() && graphs[i]) graphs[i]->answered = true;
  if (what == 1 && open) what = 4;
  __atomic_store_n(&g.answers[i], count > slots / 4 * 3 ? 2 : what, __ATOMIC_RELEASE);
  syscall(SYS_futex, &g.answers[i], FUTEX_WAKE, 1, nullptr, nullptr, 0);
}
// The places that a file without shared headers calls.
static string calls_of(size_t i) {
  char name[32];
  snprintf(name, sizeof name, "/%016llx.calls", static_cast<unsigned long long>(key(g.files[i].path)));
  return g.objdir + name;
}
static void add_plain(size_t i) {
  if (string o; read_file(object(i), o)) names_of(o, false);
  string text;
  if (!read_file(calls_of(i), text) && !std::exchange(open, true)) { // it can call any
    vector<uint64_t> all;
    for (auto &[h, where] : not_called) all.push_back(h);
    for (uint64_t h : all) call(h);
  }
  for (size_t at = 0; at + 8 <= text.size(); at += 8) {
    uint64_t h;
    memcpy(&h, text.data() + at, 8), call(h);
  }
  if (known) walk();
}
// All files are there.
static void decide() {
  read_libraries();
  known = true;
  for (uint64_t h : roots) reach(h);
  for (size_t i = 0; i < graphs.size(); ++i) if (graphs[i]) start_at(i);
}
static uint64_t mark() { return owners_mark() ^ 0x72656163; }
static void save() {
  if (!on() || !known) return;
  string text(8, 0);
  const uint64_t m = mark();
  memcpy(text.data(), &m, 8);
  for (size_t i = 0; i < slots; ++i) if (g.reached[i]) text.append(reinterpret_cast<const char *>(&g.reached[i]), 8);
  write_file(g.objdir + "/reached", text);
}
static void load() {
  string text;
  if (!on() || known || !read_file(getenv("GCCPLUS_REACHED_FILE") ? getenv("GCCPLUS_REACHED_FILE") : g.objdir + "/reached", text) || text.size() < 16) return;
  vector<uint64_t> all(text.size() / 8);
  memcpy(all.data(), text.data(), all.size() * 8);
  if (all[0] != mark()) return;
  known = true;
  for (size_t i = 1; i < all.size(); ++i) reach(all[i]);
}
// Names that the linker did not find, and that a file left out.
static void missing(std::set<string> &names) {
  if (!on() || !known) return;
  for (auto n = names.begin(); n != names.end();) {
    const uint64_t h = key(*n);
    const size_t before = again.size();
    if (!has(h) && where.count(h)) roots.insert(h), reach(h), walk();
    n = again.size() > before ? names.erase(n) : std::next(n);
  }
}
} // namespace live

struct Jobs {
  vector<size_t> todo;   // the largest first
  vector<char> begun;    // by place in todo
  std::set<size_t> running;
  std::set<size_t> waiting;  // of those, for what the program reaches
  vector<size_t> ready;      // of those, when it is known: the one with the most work last
  vector<size_t> later;      // stopped as too many waited
  std::deque<size_t> next;   // places in todo that come before the others
  std::deque<size_t> plain; // to compile without shared headers
  std::map<size_t, std::unique_ptr<Plain>> running_plain;
  bool good = true;      // no error in those
  bool background = false, stopped = false;
};
static Jobs prepare_jobs(vector<size_t> todo, bool whole, bool background) {
  std::sort(todo.begin(), todo.end(), [](size_t a, size_t b) { return g.files[a].size > g.files[b].size; });
  for (size_t i : todo) {
    File &f = g.files[i];
    const bool only_source = !whole && !f.again && !g.optimised && f.built && !f.plain && f.headers == key_of_headers(f);
    f.edits.clear();
    if (only_source && !g.exact && !background) {
      read_file(f.path, f.reads);
      f.edits = find_edits(f.text, f.reads);
    }
    f.try_part = !f.edits.empty();
    f.keep = only_source;
    f.stay = -1;
    if (const int s = g.optimised && !whole && !background && !f.again && f.built && !f.plain ? stay_of(i) : -1; s >= 0)
      if (Stay &w = g.stays[s]; w.headers == key_of_headers(f) && w.bodies == g.bodies_for) {
        read_file(f.path, f.reads);
        if (const string e = find_edits(w.text, f.reads, true); !e.empty()) {
          write_file(object(i, ".edits"), f.path + "\t" + e + "\n");
          f.stay = s, f.moved = false, w.used = g.round;
          unsigned l[8];
          for (size_t at = 0; at < e.size(); at = e.find(';', at) + 1)
            f.moved |= sscanf(e.c_str() + at, "%u:%u-%u:%u=%u:%u-%u:%u", l, l + 1, l + 2, l + 3, l + 4, l + 5, l + 6, l + 7) != 8 || l[0] != l[4] || l[2] != l[6];
        }
      }
    if (f.try_part) {
      if (string names; access(object(i, ".names").c_str(), R_OK)) {
        names_in(object(i), names);
        if (f.base) names_in(object(i, ".base.o"), names);
        write_file(object(i, ".names"), names);
      }
    } else if (f.keep) f.keep = f.base || (f.base = make_base(i));
  }
  if (g.optimised && todo.size() == 1 && g.files[todo[0]].stay < 0 && g.verbose && getenv("GCCPLUS_TIMES")) {
    File &f = g.files[todo[0]];
    const int s = stay_of(todo[0]);
    g.say += format("from the headers on: whole %d background %d again %d built %d plain %d stay %d", whole, background, f.again, f.built, f.plain, s);
    if (s >= 0) g.say += format(" headers %d bodies %d edits %s", g.stays[s].headers == key_of_headers(f), g.stays[s].bodies == g.bodies_for, find_edits(g.stays[s].text, f.reads, true).c_str());
    for (auto &w : g.stays) g.say += format(" (file %zu pid %d good %d made %d)", w.file, int(w.pid), w.good, w.made);
    g.say += "\n";
  }
  vector<size_t> anew;
  for (size_t i : todo) if (g.files[i].stay < 0) anew.push_back(i);
  leave_claims(anew, g.optimised && !whole && todo.size() > 1);
  Jobs r;
  r.todo = std::move(todo), r.begun.resize(r.todo.size()), r.background = background;
  return r;
}
static Jobs *early = nullptr;

// Which file has which function, and where each file starts: for the next server, so that files get the same code again.
static void save_owners() {
  if (!g.optimised || g.exact) return;
  vector<uint64_t> all{owners_mark(), g.files.size()};
  for (auto &f : g.files) all.push_back(f.layer), all.push_back(f.includes);
  for (size_t k = 0; k < g.slots; ++k)
    if (g.claims[k]) all.push_back(k), all.push_back(g.claims[k]);
  const string path = g.objdir + "/owners";
  write_file(path + ".new", string(reinterpret_cast<const char *>(all.data()), all.size() * 8)), rename((path + ".new").c_str(), path.c_str());
}
static void load_owners() {
  string text;
  if (!g.optimised || g.exact || !read_file(g.objdir + "/owners", text) || text.size() < 16) return;
  vector<uint64_t> all(text.size() / 8);
  memcpy(all.data(), text.data(), all.size() * 8);
  const size_t n = all[1], start = 2 + 2 * n;
  if (all[0] != owners_mark() || n != g.files.size() || all.size() < start) return;
  for (size_t i = 0; i < n; ++i) g.files[i].layer = int(all[2 + 2 * i]), g.files[i].includes = all[3 + 2 * i];
  for (size_t i = start; i + 1 < all.size(); i += 2)
    if (all[i] < g.slots) g.claims[all[i]] = all[i + 1] & owner ? all[i + 1] | reserved : all[i + 1];
  any_reserved = true;
}

// The first layer that has all shared headers of a file. With optimization a file always starts there: headers that it does not
// include can have variables with constructors, and more functions in a file change what GCC inlines, see resident-reuse.cc.
static int layer_of(const File &f) {
  int r = 0;
  for (auto &h : f.shared)
    for (int k = int(g.layers.size()) - 1; k > r; --k)
      if (auto &own = g.layers[k].headers; std::find(own.begin(), own.end(), h) != own.end()) r = k;
  return r;
}
// A place for a compiler of file I that stays: an empty one, or the one that was not used for the longest time.
static double free_memory();
static int place_to_stay(const Jobs &jobs, size_t i) {
  static const bool on = !getenv("GCCPLUS_NO_STAY");
  if (!on || !g.optimised || g.exact || jobs.todo.size() > 2 || !live::on() || !live::known || free_memory() < 0.3) return -1;
  int r = 0;
  for (int s = 0; s < max_stay; ++s) {
    const bool own = g.stays[s].file == i && g.stays[s].text.size();
    if (own && !(jobs.background && g.stays[s].good)) return s;
    if (own ? r == s : g.stays[s].used < g.stays[r].used || (g.stays[r].file == i && g.stays[r].text.size())) r = own ? (s + 1) % max_stay : s;
  }
  return r;
}
static void start_job(Jobs &jobs, size_t place, int layer) {
  const size_t i = jobs.todo[place];
  File &f = g.files[i];
  jobs.begun[place] = true;
  f.built = false, f.start = now();
  if (live::on()) g.answers[i] = 0;
  static unsigned number = 0;
  f.made = object(i, format(".new%u.o", ++number).c_str()); // a compiler that was stopped can still write to its own
  if (f.stay >= 0) {
    if (ask(max_layers + f.stay, {"E", std::to_string(i), f.path, f.made, object(i, ".log"), object(i, ".notes"), object(i, ".edits")})) {
      jobs.running.insert(i);
      return;
    }
    f.stay = -1, leave_claims({i});
  }
  if (!f.try_part) read_file(f.path, f.reads);
  if (g.optimised && layer > 0) {
    uint64_t includes = 1;
    for (size_t at = 0; (at = f.reads.find("#include", at)) != f.reads.npos;) {
      const size_t e = std::min(f.reads.find('\n', at), f.reads.size());
      includes = hash(string_view(f.reads).substr(at, e - at), includes), at = e;
    }
    if (!f.includes) f.includes = includes;
    if (f.includes == includes) layer = std::min(layer, f.layer ? f.layer : layer_of(f));
    if (f.includes == includes) f.layer = layer;
  }
  if (g.optimised && !f.plain && f.most && misfit(f)) f.most = 0;
  layer = std::min(layer, f.most);
  if (g.optimised && f.layer > layer && layer > 0) f.layer = layer;
  const int stay = place_to_stay(jobs, i);
  for (int s = 0; s < max_stay; ++s) if (s == stay || (!jobs.background && g.stays[s].file == i && g.stays[s].text.size())) drop_stay(s);
  if (stay >= 0) g.stays[stay] = {i, 0, false, true, f.reads, g.bodies_for, 0, g.round};
  f.moved = false;
  if (layer < 0 || f.plain || (f.most && (f.plain = misfit(f))) ||
      !ask(layer, {f.try_part ? "F" : f.keep ? "K" : "C", std::to_string(i), f.path, f.made, object(i, ".log"), object(i, ".notes"), f.try_part ? f.edits : "", object(i, ".names"), g.bodies ? g.objdir + "/bodies.txt" : "", stay >= 0 ? std::to_string(stay) : ""}))
    jobs.plain.push_back(i);
  else jobs.running.insert(i);
}
static void job_done(size_t i) {
  File &f = g.files[i];
  f.key = key_with_headers(f), f.headers = key_of_headers(f), f.built = true, f.again = false;
  // Saved while it compiled: nobody knows which text the compiler read, so the next build makes all of it again.
  if (string text; !read_file(f.path, text) || text != f.reads) f.built = f.base = f.part = false, f.key = 0, f.keep = f.try_part = false;
  if (f.try_part) {
    if (g.verbose) g.say += "only functions of " + f.path + "\n";
    f.part = true;
    return;
  }
  if (f.stay >= 0 && g.verbose) g.say += "from the compiler that stayed: " + f.path + "\n";
  if (f.stay < 0)
    for (int s = 0; s < max_stay; ++s)
      if (Stay &w = g.stays[s]; w.file == i && w.text.size()) {
        if (w.made && f.built) w.good = true, w.made = false, w.headers = f.headers;
        else drop_stay(s);
      }
  f.stay = -1;
  if (!f.keep) f.base = false;
  f.part = false, f.text = std::move(f.reads), f.reads.clear();
  unlink(object(i, ".names").c_str());
}
static size_t active(const Jobs &jobs) { return jobs.running.size() - jobs.waiting.size() + jobs.running_plain.size(); }
// How much memory is free, as a part of all of it.
static double free_memory() {
  string text;
  char room[4096];
  const int fd = open("/proc/meminfo", O_RDONLY | O_CLOEXEC);
  const ssize_t n = fd < 0 ? 0 : read(fd, room, sizeof room - 1);
  if (fd >= 0) close(fd);
  text.assign(room, std::max<ssize_t>(n, 0));
  auto field = [&](const char *name) { const size_t at = text.find(name); return at == text.npos ? 0 : strtod(text.c_str() + at + strlen(name), nullptr); };
  const double all = field("MemTotal:");
  return all > 0 ? field("MemAvailable:") / all : 1;
}
// The compiler of file I wrote what the file uses, and waits for what the program reaches.
static void graph_ready(Jobs &jobs, size_t i) {
  if (!jobs.running.count(i)) return;
  if (!live::on() || !live::add(i)) { live::answer(i, 2); return; }
  if (live::known) { live::start_at(i), live::answer(i, 1); return; }
  live::read_libraries();
  static const double least = getenv("GCCPLUS_LEAST_MEMORY") ? atof(getenv("GCCPLUS_LEAST_MEMORY")) : 0.2;
  // What it uses is known, and that is enough for now. A file that took long to read stays while there is some memory.
  if (free_memory() < (now() - g.files[i].start < 1 ? least : least / 2)) { live::answer(i, 3); return; }
  jobs.waiting.insert(i);
}
static void go_on_waiting(Jobs &jobs, bool all_started) {
  if (!live::known) {
    if (!all_started || active(jobs) || !jobs.plain.empty() || (jobs.waiting.empty() && jobs.later.empty())) return;
    stamp("all files known");
    live::decide();
    stamp(live::open ? "knows what the program reaches, with all virtual functions" : "knows what the program reaches");
    jobs.ready.assign(jobs.waiting.begin(), jobs.waiting.end());
    std::sort(jobs.ready.begin(), jobs.ready.end(), [](size_t a, size_t b) { return live::graphs[a]->work < live::graphs[b]->work; });
    for (size_t i : std::exchange(jobs.later, {})) jobs.todo.push_back(i), jobs.begun.push_back(false);
  }
  for (; !jobs.ready.empty() && active(jobs) < g.jobs; jobs.ready.pop_back()) jobs.waiting.erase(jobs.ready.back()), live::answer(jobs.ready.back(), 1);
}
static void finish_job(Jobs &jobs, const string &m) {
  size_t i;
  int status;
  long user, kernel, faults;
  if (sscanf(m.c_str(), "G %zu", &i) == 1) { graph_ready(jobs, i); return; }
  if (sscanf(m.c_str(), "D %zu %d %ld %ld %ld", &i, &status, &user, &kernel, &faults) != 5 || !jobs.running.erase(i)) return;
  jobs.waiting.erase(i), std::erase(jobs.ready, i);
  if (WIFEXITED(status) && WEXITSTATUS(status) == 78) { jobs.later.push_back(i), unlink(g.files[i].made.c_str()); return; }
  if (jobs.todo.size() == 1) stamp("compiler ended");
  File &f = g.files[i];
  f.time = now() - f.start, f.user = user * 1e-6, f.kernel = kernel * 1e-6;
  if (static const bool on = getenv("GCCPLUS_TIMES"); on && g.verbose) g.say += format("file %.3f %.3f %.3f %s\n", fmod(f.start, 1000), f.time, f.user + f.kernel, f.path.c_str());
  string log;
  read_file(object(i, ".log"), log);
  if (f.try_part && (status || !finish_part(i, log))) { // the next larger way
    unlink(f.made.c_str());
    if (g.verbose) g.say += log;
    f.try_part = false, f.keep = f.base || (f.base = make_base(i));
    if (!f.keep) leave_claims({i});
    jobs.todo.push_back(i), jobs.begun.push_back(false);
    return;
  }
  if (f.stay >= 0 && status) { // not simple enough, so from the headers on
    unlink(f.made.c_str());
    if (g.verbose) g.say += log;
    f.stay = -1, leave_claims({i});
    jobs.todo.push_back(i), jobs.begun.push_back(false);
    return;
  }
  if (status) for (int s = 0; s < max_stay; ++s) if (g.stays[s].made && g.stays[s].file == i) drop_stay(s);
  // Saved during a background compile: what it made is of no use, and what was there before still is.
  string text;
  const bool late = jobs.background && (!read_file(f.path, text) || text != f.reads);
  if (!status) f.fits = true;
  if (status && g.optimised && f.most && !late && !f.fits) { // perhaps because of the shared headers
    if (g.verbose) g.say += log;
    f.most = std::min(f.layer, f.most) / 2, unlink(f.made.c_str()), leave_claims({i});
    jobs.next.push_back(jobs.todo.size()), jobs.todo.push_back(i), jobs.begun.push_back(false);
    return;
  }
  if (status || late) { unlink(f.made.c_str()), jobs.plain.push_back(i); return; }
  f.notes.clear(), f.needs_of = 0;
  read_notes(object(i, ".notes"), &f.notes, whole_path(f.path));
  rename(f.made.c_str(), object(i, f.try_part ? ".part.o" : ".o").c_str());
  g.say += log;
  job_done(i);
}
// Files that do not fit the shared headers, or that have an error with them: to be sure of the error, they compile without.
static void care_for_plain(Jobs &jobs, size_t limit) {
  eventfd_t n;
  if (eventfd_read(plain_ones.event, &n)) {}
  std::deque<size_t> done;
  { std::lock_guard<std::mutex> hold(plain_ones.lock); done.swap(plain_ones.done); }
  for (size_t i : done) {
    const auto p = std::move(jobs.running_plain.extract(i).mapped());
    p->thread.join();
    File &f = g.files[i];
    g.say += p->log;
    f.time = now() - f.start;
    if (!p->good || !plain_result(i)) { jobs.good = false, f.most = max_layers; continue; }
    if (live::on()) live::add_plain(i);
    if (g.verbose && f.plain) g.say += "a macro of the shared headers changes in " + f.path + "\n";
    else if (g.verbose) {
      string log;
      read_file(object(i, ".log"), log);
      g.say += "without shared headers: " + f.path + "\n" + log.substr(0, 600) + "\n";
    }
    if (static const bool on = getenv("GCCPLUS_TIMES"); on && g.verbose) g.say += format("file %.3f %.3f 0 %s\n", fmod(f.start, 1000), f.time, f.path.c_str());
    f.plain = true, f.keep = false;
    job_done(i);
  }
  for (; !jobs.plain.empty() && active(jobs) < limit; jobs.plain.pop_front()) {
    const size_t i = jobs.plain.front();
    g.files[i].keep = g.files[i].try_part = false, g.files[i].start = now();
    leave_claims({i}); // what the first try claimed is free
    jobs.running_plain[i] = start_plain(i);
  }
}

// How much text of headers a file still has to read itself if it starts before all layers are there.
static struct {
  std::unordered_map<string, int> number;
  vector<vector<int>> includes;
  vector<size_t> size;
  vector<vector<int>> of_file; // all that it includes, by its place in g.files
  vector<vector<int>> of_group;
  vector<char> loaded;
} reach;

static int reach_number(const string &path) {
  const auto [it, added] = reach.number.try_emplace(path, int(reach.size.size()));
  const int n = it->second;
  if (!added) return n;
  reach.size.push_back(0), reach.includes.push_back({});
  std::error_code e;
  const size_t size = fs::file_size(path, e);
  vector<int> direct;
  for (auto &d : vector<Directive>(scan(path).all))
    if (d.kind != 'm')
      if (const string p = find_header(d, path); !p.empty()) direct.push_back(reach_number(p));
  reach.size[n] = e ? 0 : size, reach.includes[n] = std::move(direct);
  return n;
}
static vector<int> reached_from(vector<int> todo) {
  vector<char> seen(reach.size.size());
  vector<int> all;
  while (!todo.empty()) {
    const int n = todo.back();
    todo.pop_back();
    if (std::exchange(seen[n], 1)) continue;
    all.push_back(n);
    todo.insert(todo.end(), reach.includes[n].begin(), reach.includes[n].end());
  }
  return all;
}
static void measure_reach() {
  vector<int> files;
  for (auto &f : g.files) files.push_back(reach_number(whole_path(f.path)));
  vector<vector<int>> groups;
  for (auto &group : g.groups) {
    groups.emplace_back();
    for (auto &h : group)
      if (const string p = h[0] == '"' ? h.substr(1, h.size() - 2) : find_header({'a', h.substr(1, h.size() - 2)}, ""); !p.empty()) groups.back().push_back(reach_number(p));
  }
  for (size_t i = 0; i < files.size(); ++i) reach.of_file.push_back(reached_from(reach.includes[files[i]]));
  for (auto &group : groups) reach.of_group.push_back(reached_from(group));
  reach.loaded.assign(reach.size.size(), 0);
  if (g.verbose && getenv("GCCPLUS_TIMES")) {
    vector<char> there = reach.loaded;
    for (auto &group : reach.of_group) {
      size_t all = 0;
      for (int n : group) if (!std::exchange(there[n], 1)) all += reach.size[n];
      g.say += format("layer with %zu bytes\n", all);
    }
  }
}

// While the layers after this one load: files that need none of their headers, and those that fit no shared headers.
static void start_early(int layer) {
  if (!early || g.pending.empty()) return;
  for (; !g.finished.empty(); g.finished.pop_front()) finish_job(*early, g.finished.front());
  if (static size_t looked = 0; looked != g.layers.size()) {
    looked = g.layers.size(), g.words.clear();
    for (size_t p = 0; p < early->todo.size(); ++p)
      if (!early->begun[p] && misfit(g.files[early->todo[p]])) g.optimised ? void(g.files[early->todo[p]].most = 0) : void(g.files[early->todo[p]].plain = true), start_job(*early, p, layer);
    g.words.clear();
  }
  care_for_plain(*early, g.jobs - 1);
  for (; !early->next.empty() && active(*early) + 1 < g.jobs; early->next.pop_front()) start_job(*early, early->next.front(), layer);
  for (size_t p = 0; p < early->todo.size() && active(*early) + 1 < g.jobs; ++p) {
    if (early->begun[p]) continue;
    auto &own = g.files[early->todo[p]].shared;
    if (std::none_of(own.begin(), own.end(), [](auto &h) { return g.pending.count(h); })) start_job(*early, p, layer), g.words.clear();
  }
  // Processors that have nothing to do until the next layer is there: files that need only a little more than what is loaded.
  static const size_t most = getenv("GCCPLUS_EARLY") ? atoi(getenv("GCCPLUS_EARLY")) : 100000;
  if (layer < 1 || reach.of_file.empty()) return;
  for (size_t k = 0; int(k) < layer && k < reach.of_group.size(); ++k) for (int n : reach.of_group[k]) reach.loaded[n] = 1;
  while (active(*early) + 1 < g.jobs) {
    size_t best = early->todo.size(), least = most;
    for (size_t p = 0; p < early->todo.size(); ++p) {
      if (early->begun[p] || g.files[early->todo[p]].layer > layer) continue;
      size_t own = 0;
      for (int n : reach.of_file[early->todo[p]]) if (!reach.loaded[n]) own += reach.size[n];
      if (own < least) best = p, least = own;
    }
    if (best == early->todo.size()) break;
    if (g.verbose && getenv("GCCPLUS_TIMES")) g.say += format("early in layer %d, %zu bytes more: %s\n", layer, least, g.files[early->todo[best]].path.c_str());
    start_job(*early, best, layer), g.words.clear();
  }
}
static int early_event() { return early ? plain_ones.event : -1; }

// The file that it compiled, if any, compiles from the headers on.
static void stay_ended(Jobs &jobs, int s) {
  const size_t i = g.stays[s].file;
  g.stays[s].pid = 0, drop_stay(s);
  if (File &f = g.files[i]; f.stay == s && jobs.running.erase(i))
    f.stay = -1, leave_claims({i}), jobs.todo.push_back(i), jobs.begun.push_back(false);
}

static bool compile(vector<size_t> todo, bool whole = false, bool background = false, Jobs *begun = nullptr) {
  Jobs own;
  if (!begun) own = prepare_jobs(std::move(todo), whole, background), begun = &own;
  Jobs &jobs = *begun;
  if (jobs.todo.size() == 1) stamp("asks");
  const int k = int(g.layers.size()) - 1;
  if (k < 0) jobs.plain.insert(jobs.plain.end(), jobs.running.begin(), jobs.running.end()), jobs.running.clear(); // they ended with it
  for (size_t next = 0;;) {
    for (; !g.finished.empty(); g.finished.pop_front()) finish_job(jobs, g.finished.front());
    if (!background) care_for_plain(jobs, g.jobs);
    for (; !jobs.next.empty() && active(jobs) < g.jobs; jobs.next.pop_front())
      if (!jobs.begun[jobs.next.front()]) start_job(jobs, jobs.next.front(), k);
    for (; next < jobs.todo.size() && active(jobs) < g.jobs; ++next)
      if (!jobs.begun[next]) start_job(jobs, next, k);
    if (!jobs.waiting.empty() || !jobs.later.empty()) {
      go_on_waiting(jobs, next == jobs.todo.size());
      if (next < jobs.todo.size() && active(jobs) < g.jobs) continue;
    }
    if (!active(jobs) && next == jobs.todo.size() && (background || jobs.plain.empty())) break;
    if (!active(jobs) || (!background && !jobs.plain.empty() && active(jobs) < g.jobs)) continue;
    pollfd all[max_layers + 1 + max_stay];
    for (int j = 0; j <= k; ++j) all[j] = {g.fds[j][0], POLLIN, 0};
    all[k + 1] = {background ? g.listener : plain_ones.event, POLLIN, 0};
    for (int s = 0; s < max_stay; ++s) all[k + 2 + s] = {g.fds[max_layers + s][0], POLLIN, 0};
    const int n = poll(all, k + 2 + max_stay, background || jobs.running.size() == jobs.waiting.size() ? -1 : 60000);
    if (background && all[k + 1].revents && !jobs.stopped) {
      jobs.stopped = true;
      for (int j = 0; j <= k; ++j) ask(j, {"Z"}); // with optimization a file starts from the layer that has what it needs
    }
    if (!n) {
      g.say += "gccplus: the compiler process does not answer\n";
      for (auto &[i, p] : jobs.running_plain) p->thread.join();
      jobs.running_plain.clear(), plain_ones.done.clear();
      drop_layers(0);
      return false;
    }
    for (int j = 0; j <= k; ++j)
      if (string m; all[j].revents && hear(j, m, 0)) {
        if (int pid; sscanf(m.c_str(), "X %d", &pid) == 1)
          for (int s = 0; s < max_stay; ++s) if (g.stays[s].pid == pid) stay_ended(jobs, s);
        finish_job(jobs, m);
      }
    for (int s = 0; s < max_stay; ++s)
      if (string m; all[k + 2 + s].revents && hear(max_layers + s, m, 0)) {
        if (int pid; sscanf(m.c_str(), "R 0 %d", &pid) == 1) g.stays[s].pid = pid;
        else finish_job(jobs, m);
      }
  }
  end_reserved();
  return background ? !jobs.stopped && jobs.plain.empty() : jobs.good;
}

// For headers where only bodies of functions changed: compiles those functions once for the program, as every other object
// calls them by name. Then the headers in memory and all objects can stay.
// With optimization, what a file got from a function can be anywhere in its object. Its graph shows if it had the function.
static bool has_one(size_t i, const std::set<string> &names) {
  static std::set<string> of;
  static std::unordered_set<uint64_t> keys;
  if (of != names) {
    of = names, keys.clear();
    for (auto &n : names) keys.insert(live::key(n));
  }
  if (i >= live::graphs.size() || !live::graphs[i]) return true;
  auto &x = *live::graphs[i];
  return std::any_of(x.names.begin(), x.names.begin() + x.first.size() - 1, [](uint64_t h) { return keys.count(h); });
}
static void apply_bodies(std::map<string, decltype(g)::Body> now_there) {
  std::set<string> changed; // among those that are copied into callers
  for (auto &[name, b] : now_there)
    if (auto it = g.applied.find(name); b.inlined && (it == g.applied.end() || it->second.hash != b.hash)) changed.insert(name);
  for (auto &[name, b] : g.applied) if (b.inlined && !now_there.count(name)) changed.insert(name);
  g.applied = std::move(now_there);
  g.bodies_for.clear();
  for (auto &[name, b] : g.applied) g.bodies_for += name + " " + b.hash + "\n";
  if (changed.empty()) return;
  for (size_t i = 0; i < g.files.size(); ++i) {
    string names;
    if (g.optimised) {
      g.files[i].again = g.files[i].again || g.files[i].plain || has_one(i, changed);
      continue;
    }
    if (g.files[i].plain || !read_file(object(i, ".log.nothrow.inlined"), names)) { g.files[i].again = true; continue; }
    for (size_t at = 0, e; !g.files[i].again && (e = names.find('\n', at)) != names.npos; at = e + 1)
      g.files[i].again = changed.count(names.substr(at, e - at));
  }
}
static void new_bodies(const std::unordered_map<string, uint64_t> &loaded, bool anew = false) {
  static string made_for; // what bodies.o has
  if (anew) made_for.clear();
  vector<std::pair<string, Text *>> changed;
  string now_for, list;
  bool good = (!g.optimised || (live::on() && live::known && !getenv("GCCPLUS_ALL_HEADERS"))) && !g.exact && g.layers.size() > 1;
  for (auto &[p, t] : g.texts) {
    if (t.base.empty()) continue;
    if (auto it = loaded.find(p); it == loaded.end() || it->second != t.base_key) continue;
    changed.push_back({p, &t}), now_for += p + format(" %llx %llx\n", (unsigned long long)t.base_key, (unsigned long long)t.real);
  }
  std::sort(changed.begin(), changed.end());
  if (changed.empty() || !good) {
    if (g.bodies) g.bodies = false, g.relink = true;
    made_for.clear();
    apply_bodies({});
    for (auto &[p, t] : changed) t->key = t->real;
    return;
  }
  if (!g.bodies || now_for != made_for) {
    for (auto &[p, t] : changed) {
      const string e = find_edits(t->base, t->text, true);
      if (e.empty()) { good = false; break; }
      list += p + "\t" + e + "\n";
    }
    const size_t me = g.files.size(); // its number for the claims
    const int k = int(g.layers.size()) - 1;
    const string at = g.objdir + "/bodies";
    if (good) {
      for (size_t n = 0; n < g.slots; ++n)
        if (uint64_t c = g.claims[n]; (c & (reserved - 1)) == me + 1) g.claims[n] = c & ~owner & ~reserved;
      write_file(at + ".txt", list);
      good = ask(k, {"B", std::to_string(me), at + ".cc", at + ".new.o", at + ".log", at + ".notes", at + ".txt"});
    }
    std::map<string, decltype(g)::Body> there;
    for (string m; good;) {
      size_t i;
      int status;
      if (!hear(k, m, 60000)) { drop_layers(0), good = false; break; }
      if (sscanf(m.c_str(), "D %zu %d", &i, &status) != 2 || i != me) continue;
      string log;
      read_file(at + ".log", log);
      if (g.verbose && (status || getenv("GCCPLUS_TIMES"))) g.say += log;
      const string mark = "gccplus: body: ";
      for (size_t from = 0; (from = log.find(mark, from)) != log.npos;) {
        char name[4096], hash[32];
        int inlined;
        if (sscanf(log.c_str() + (from += mark.size()), "%4095s %31s %d", name, hash, &inlined) == 3) there[name] = {hash, inlined || g.optimised};
      }
      good = !status && (g.optimised || !rename((at + ".new.o").c_str(), (at + ".o").c_str()));
      if (good && g.verbose) g.say += format("only functions of %zu headers\n", changed.size());
      break;
    }
    made_for = good ? now_for : "";
    if (good) apply_bodies(std::move(there));
    else apply_bodies({});
    g.relink = true, g.bodies = good;
  }
  for (auto &[p, t] : changed) t->key = good ? t->base_key : t->real;
}

static bool link_program(string &log, bool plain_names = false) {
  if (!link_command(log)) return false;
  vector<string> cmd;
   for (auto &a : g.link) {
    if (a == "GCCPLUS_OUT") cmd.push_back(g.out + ".new");
    else if (a == "GCCPLUS_OBJECTS.o") {
      if (g.bodies && !g.optimised) cmd.push_back(g.objdir + "/bodies.o"); // first, so that its functions win
      for (size_t i = 0; i < g.files.size(); ++i) {
        if (g.files[i].part) cmd.push_back(object(i, ".part.o"));
        cmd.push_back(object(i, g.files[i].part ? ".old.o" : ".o"));
      }
      for (size_t i = 0; i < g.files.size(); ++i) if (g.files[i].base) cmd.push_back(object(i, ".base.o")); // last, so that new code wins
    }
    else cmd.push_back(a);
  }
  if (!plain_names) cmd.push_back("--no-demangle"); // see users_of_missing
  if (run(cmd, &log)) return false;
  return !rename((g.out + ".new").c_str(), g.out.c_str());
}

// The names that an object uses without defining them.
static void undefined_in(const string &path, const std::set<string> &wanted, std::set<string> &found) {
  string o;
  if (!read_file(path, o) || o.size() < sizeof(Elf64_Ehdr)) return;
  auto *e = reinterpret_cast<const Elf64_Ehdr *>(o.data());
  auto *s = reinterpret_cast<const Elf64_Shdr *>(o.data() + e->e_shoff);
  for (int i = 0; i < e->e_shnum; ++i)
    if (s[i].sh_type == SHT_SYMTAB)
      for (size_t k = 0; k < s[i].sh_size / sizeof(Elf64_Sym); ++k) {
        auto &y = reinterpret_cast<const Elf64_Sym *>(o.data() + s[i].sh_offset)[k];
        if (y.st_shndx == SHN_UNDEF && y.st_name)
          if (string n = o.data() + s[s[i].sh_link].sh_offset + y.st_name; wanted.count(n)) found.insert(n);
      }
}
// After an edit a file can lack a function that others took from it. One of those files compiles again and claims it.
static vector<size_t> users_of_missing(const string &log, bool &bodies) {
  std::set<string> missing;
  for (size_t at = 0; (at = log.find("undefined symbol: ", at)) != log.npos;) {
    at += 18;
    size_t e = log.find('\n', at);
    missing.insert(log.substr(at, e - at));
  }
  live::missing(missing);
  if (g.bodies && !g.optimised) {
    std::set<string> found;
    undefined_in(g.objdir + "/bodies.o", missing, found);
    bodies = !found.empty();
    for (auto &n : found) missing.erase(n);
  }
  vector<size_t> r;
  for (size_t i = 0; i < g.files.size() && !missing.empty(); ++i) {
    if (g.files[i].plain) continue;
    std::set<string> found;
    undefined_in(object(i), missing, found);
    if (g.files[i].base) undefined_in(object(i, ".base.o"), missing, found);
    if (found.empty()) continue;
    r.push_back(i);
    for (auto &n : found) missing.erase(n);
  }
  return r;
}

static bool build() {
  const double start = now();
  ++g.round;
  for (auto &[p, t] : g.texts) key_of(p, t);
  const bool changed = std::exchange(g.changed, false); // also since the last build
  stamp("build");
  Jobs first;
  if (g.files.empty()) {
    for (auto &s : g.sources) g.files.push_back({}), g.files.back().path = s;
    choose_headers();
    load_owners(), live::load();
    vector<size_t> all(g.files.size());
    std::iota(all.begin(), all.end(), size_t(0));
    first = prepare_jobs(std::move(all), false, false), early = &first;
    measure_reach();
    stamp("headers chosen");
    load_layers();
    early = nullptr;
  }
  static std::unordered_map<string, uint64_t> loaded; // the headers in memory
  new_bodies(loaded);
  // Layers with a changed header load again.
  size_t stale = g.layers.size();
  const string own = whole_path(g.objdir) + "/";
  for (size_t k = 1; k < g.layers.size() && stale == g.layers.size(); ++k)
    for (auto &h : closure({whole_path(format("%s/layer%zu.h", g.objdir.c_str(), k))})) {
      if (h.starts_with("/usr/") || h.starts_with(own)) continue; // load_layers writes the files with the lists itself
      auto [it, added] = loaded.try_emplace(h, key_of(h));
      if (!added && it->second != key_of(h)) stale = std::min(stale, k);
    }
  if (g.lacking && changed) stale = std::min(stale, g.lacking);
  if (stale < g.layers.size() || (g.lacking && changed)) {
    drop_layers(stale), load_layers();
    for (auto &[h, k] : loaded) k = key_of(h), g.texts[h].base.clear();
  }
  const double layers = now();
  vector<size_t> todo;
  for (size_t i = 0; i < g.files.size(); ++i)
    if (!first.todo.empty() || !g.files[i].built || g.files[i].again || g.files[i].key != key_with_headers(g.files[i])) todo.push_back(i);
  const bool linked = !access(g.out.c_str(), X_OK);
  if (todo.empty() && linked && !g.relink) return true;
  if (!todo.empty() && !compile(todo, false, false, first.todo.empty() ? nullptr : &first)) return false;
  for (int round = 0; !live::again.empty() && round < 8; ++round) {
    vector<size_t> more(live::again.begin(), live::again.end());
    if (g.verbose) g.say += format("%zu files compile again for functions that are used now\n", more.size());
    if (!compile(more)) return false;
  }
  // The files together found all includes. The keys from before that would not match in the next build.
  for (auto &f : g.files)
    if (f.built && f.key && f.needs_of != g.graph_state) f.key = key_with_headers(f), f.headers = key_of_headers(f);
  const double compiled = now();
  stamp("links");
  string log;
  bool ok = link_program(log);
  for (int round = 0; !ok && round < 8; ++round) {
    bool bodies = false;
    vector<size_t> more = users_of_missing(log, bodies);
    more.insert(more.end(), live::again.begin(), live::again.end());
    std::sort(more.begin(), more.end()), more.erase(std::unique(more.begin(), more.end()), more.end());
    if (more.empty() && !bodies) break;
    if (bodies) new_bodies(loaded, true);
    if (g.verbose) {
      g.say += format("%zu files compile again for functions that are missing\n", more.size());
      for (size_t i : more) g.say += "  " + g.files[i].path + "\n";
      for (size_t at = 0, n = 0; n < 8 && (at = log.find("undefined symbol: ", at)) != log.npos; ++n) at += 18, g.say += "  " + log.substr(at, log.find('\n', at) - at) + "\n";
    }
    if (!more.empty() && !compile(more, true)) return false;
    log.clear(), ok = link_program(log);
  }
  if (!ok) log.clear(), link_program(log, true);
  stamp("linked");
  if (ok) g.relink = false;
  g.say += log;
  if (g.verbose) {
    double user = 0, kernel = 0;
    size_t plain = 0;
    for (size_t i : todo) user += g.files[i].user, kernel += g.files[i].kernel, plain += g.files[i].plain;
    g.say += format("%zu files (%zu without shared headers): layers %.2f s, compile %.2f s (%.1f + %.1f s CPU), link %.2f s, all %.2f s\n", todo.size(), plain,
                    layers - start, compiled - layers, user, kernel, now() - compiled, now() - start);
  }
  return ok;
}

// After the answer: compiles files as a whole that have only new functions, for line numbers and the next edits. A new call
// stops it.
static void refresh() {
  ++g.round;
  for (auto &[p, t] : g.texts) key_of(p, t);
  for (auto &f : g.files) key_of_headers(f); // ready for the next call
  for (size_t i = 0; i < g.files.size(); ++i) {
    File &f = g.files[i];
    if (!f.part && !f.moved) continue;
    pollfd p{g.listener, POLLIN, 0};
    if (poll(&p, 1, 0) > 0) return;
    if (f.key != key_with_headers(f)) continue;
    if (compile({i}, false, true)) g.relink = true;
    else if (f.key) f.built = true; // the parts are still there
  }
}

#include "identical.h"

static void parse(const vector<string> &args) {
  size_t i = 0;
  for (; i < args.size() && args[i] != "--"; ++i) {
    const string &a = args[i];
    if (a == "-o" && i + 1 < args.size()) g.out = args[++i];
    else if (a == "-objdir" && i + 1 < args.size()) g.objdir = args[++i];
    else if (a == "-j" && i + 1 < args.size()) g.jobs = std::max(1, atoi(args[++i].c_str()));
    else if (a == "-v") g.verbose = true;
    else if (a == "-once") g.once = true;
    else if (a == "-fresh") g.fresh = true;
    else if (a == "-stop") g.stop = true;
    else if (a == "-exact") g.exact = true;
    else if (a == "-identical") g.identical = true;
    else if (a == "-idle" && i + 1 < args.size()) g.idle = atof(args[++i].c_str());
    else if (a == "-version") puts("gccplus " GCCPLUS_VERSION ", made from GCC 16.2.0"), exit(0);
    else fprintf(stderr, "gccplus: unknown option %s\n", a.c_str()), exit(2);
  }
  for (++i; i < args.size(); ++i) {
    const string &a = args[i];
    const bool pair = a == "-I" || a == "-D" || a == "-U" || a == "-isystem" || a == "-iquote" || a == "-include" || a == "--param" || a == "-x";
    if (pair && i + 1 < args.size()) {
      if (a == "-I" || a == "-iquote") g.dirs.push_back(args[i + 1]);
      g.flags.push_back(a), g.flags.push_back(args[++i]);
    } else if (a[0] != '-' && ends_with_any(a, {".cc", ".cpp", ".cxx", ".C", ".c++"})) g.sources.push_back(a);
    else if (a.starts_with("-l") || a.starts_with("-L") || a.starts_with("-Wl,") || a[0] != '-') g.libs.push_back(a);
    else {
      if (a.starts_with("-I")) g.dirs.push_back(a.substr(2));
      if (a.starts_with("-O") && a != "-O0") g.optimised = true;
      g.flags.push_back(a);
    }
  }
}

static bool send_all(int fd, string_view s) {
  while (!s.empty()) {
    ssize_t n = send(fd, s.data(), s.size(), MSG_NOSIGNAL);
    if (n <= 0) return false;
    s.remove_prefix(n);
  }
  return true;
}
static string receive_all(int fd) {
  string r;
  char room[65536];
  for (ssize_t n; (n = recv(fd, room, sizeof room, 0)) > 0;) r.append(room, n);
  return r;
}
static void prepare() {
  if (live::possible()) live::prepare();
  g.slots = 1 << 20;
  g.claims_fd = memfd_create("claims", MFD_CLOEXEC);
  if (ftruncate(g.claims_fd, g.slots * 8)) perror("gccplus"), exit(1);
  g.claims = static_cast<uint64_t *>(mmap(nullptr, g.slots * 8, PROT_READ | PROT_WRITE, MAP_SHARED, g.claims_fd, 0));
  for (auto &f : g.fds) if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, f)) perror("gccplus"), exit(1);
}

// In a package, bin/gccplus has its GCC and its linker in lib/gccwerk.
static void find_package() {
  std::error_code e;
  const fs::path own = fs::read_symlink("/proc/self/exe", e).parent_path().parent_path() / "lib/gccwerk";
  if (e) return;
  if (!access((own / "bin/mold").c_str(), X_OK)) g.mold = own / "bin/mold";
  if (access((own / "bin/g++").c_str(), X_OK)) return;
  g.gcc = own / "bin/g++";
  for (const char *d : {"lib64", "lib"})
    if (g.libraries.empty() && !access((own / d / "libstdc++.so.6").c_str(), R_OK)) g.libraries = own / d;
}

int main(int argc, char **argv) {
  signal(SIGPIPE, SIG_IGN);
  find_package();
  if (const char *c = getenv("GCCPLUS_CXX")) g.gcc = c, g.libraries.clear();
  vector<string> args(argv + 1, argv + argc);
  parse(args);
  if (!g.stop && g.sources.empty()) return fprintf(stderr, "usage: gccplus [-j N] [-o app] [-objdir DIR] [-v] [-once] [-fresh] [-exact] [-identical] [-idle MINUTES] -- <g++ flags> a.cc b.cc ... [libraries]\n"), 2;
  if (const char *f = g.identical ? identical::unsupported() : nullptr) return fprintf(stderr, "gccplus: -identical does not support %s\n", f), 2;
  fs::create_directories(g.objdir);
  if (g.fresh) // also no code from before
    for (auto &f : fs::directory_iterator(g.objdir))
      if (const string n = f.path().filename(); n == "owners" || n == "reached" || n.ends_with(".functions") || n.ends_with(".unit") || n.ends_with(".small")) unlink(f.path().c_str());
  if (g.once) {
    prepare();
    bool ok = g.identical ? identical::build() : build();
    fputs(g.say.c_str(), stderr);
    if (ok && !g.identical) save_owners(), live::save();
    drop_layers(0);
    return !ok;
  }
  // The call without -v and -fresh: a server for other flags or files has to end.
  string call;
  for (size_t i = 0, own = 1; i < args.size(); ++i) { // own: before the --
    if (args[i] == "--") own = 0;
    if (own && args[i] == "-idle") ++i;
    else if (!own || (args[i] != "-v" && args[i] != "-fresh")) call += args[i], call += '\0';
  }
  if (g.identical) call += identical::environment();
  sockaddr_un where{AF_UNIX, {}};
  const string name = g.objdir + "/server";
  if (name.size() >= sizeof where.sun_path) return fprintf(stderr, "gccplus: the name of the object directory is too long\n"), 2;
  strcpy(where.sun_path, name.c_str());
  auto request = [&](char kind) -> int { // 0 or 1 is the result of a build, -1 without a server
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (connect(s, reinterpret_cast<sockaddr *>(&where), sizeof where)) return close(s), -1;
    send_all(s, string(1, kind) + (g.verbose ? 'v' : '-') + std::to_string(g.idle) + '\0' + call), shutdown(s, SHUT_WR);
    string r = receive_all(s);
    close(s);
    if (r.empty() || r[0] == '?') return -1;
    fwrite(r.data() + 1, 1, r.size() - 1, stderr);
    return r[0] == '0' ? 0 : 1;
  };
  if (g.stop) return request('s'), 0;
  if (g.fresh) request('s');
  if (int r = request('b'); r >= 0) return r;
  unlink(name.c_str());
  int l = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (bind(l, reinterpret_cast<sockaddr *>(&where), sizeof where) || listen(l, 8)) return perror("gccplus"), 1;
  if (pid_t p = fork(); p > 0) return close(l), std::max(0, request('b'));
  setsid();
  int null = open("/dev/null", O_RDWR), log = open((g.objdir + "/server.log").c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0644);
  dup2(null, 0), dup2(log, 1), dup2(log, 2);
  prepare();
  g.listener = l;
  // Nobody can call a server whose socket is gone, for example with its directory. An inode alone can come back in a new file.
  struct stat own{};
  stat(name.c_str(), &own);
  auto reachable = [&] {
    struct stat s;
    if (stat(name.c_str(), &s)) return errno != ENOENT && errno != ENOTDIR;
    return s.st_ino == own.st_ino && s.st_dev == own.st_dev && s.st_ctim.tv_sec == own.st_ctim.tv_sec && s.st_ctim.tv_nsec == own.st_ctim.tv_nsec;
  };
  for (double last = now();;) {
    if (pollfd p{l, POLLIN, 0}; poll(&p, 1, 5000) <= 0) {
      const bool mine = reachable();
      if (mine && (g.idle <= 0 || now() - last < g.idle * 60)) continue;
      identical::end(), drop_layers(0);
      if (mine) unlink(name.c_str());
      return 0;
    }
    int c = accept4(l, nullptr, nullptr, SOCK_CLOEXEC);
    if (c < 0) continue;
    string r = receive_all(c);
    const size_t text = r.find('\0');
    if (r.size() < 2 || text == string::npos) { close(c); continue; }
    if (r[0] == 's' || r.substr(text + 1) != call) {
      identical::end(), drop_layers(0), unlink(name.c_str()), send_all(c, "?"), close(c);
      return 0;
    }
    g.verbose = r[1] == 'v', g.idle = atof(r.c_str() + 2), g.say.clear();
    bool ok = g.identical ? identical::build() : build();
    send_all(c, (ok ? "0" : "1") + g.say), close(c);
    if (g.identical) identical::prepare();
    else if (ok) save_owners(), live::save(), refresh();
    last = now();
  }
}
