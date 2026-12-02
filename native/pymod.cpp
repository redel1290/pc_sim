// pymod: adds `python` / `py` commands to the in-game Terminal of PC Simulator 1.8.3 (arm64).
// RVAs/offsets come from Il2CppDumper dump.cs of this exact build.
#include <android/log.h>
#include <dlfcn.h>
#include <link.h>
#include <unistd.h>
#include <sys/stat.h>
#include <pthread.h>
#include <string>
#include <vector>
#include <cstring>
#include <cstdarg>
#include <dirent.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include "And64InlineHook.hpp"

#define TAG "pymod"
// function-local statics: plain globals got re-initialised (emptied) after our constructor ran
static std::string& S_pkg()    { static std::string s; return s; }
static std::string& S_files()  { static std::string s; return s; }
static std::string& S_home()   { static std::string s; return s; }
static std::string& S_natdir() { static std::string s; return s; }
#define g_pkg S_pkg()
#define g_files S_files()
#define g_home S_home()
#define g_natdir S_natdir()
static void LOG(const char* fmt, ...) {
    char b[2048]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
    __android_log_print(ANDROID_LOG_INFO, TAG, "%s", b);
    if (!g_files.empty()) { FILE* f = fopen((g_files + "/pymod.log").c_str(), "a"); if (f) { fprintf(f, "%s\n", b); fclose(f); } }
}

// ---- RVAs (dump.cs) ----
static const uintptr_t RVA_Terminal_Run        = 0x1018DB0; // IEnumerator Run(string)
static const uintptr_t RVA_Terminal_RunCommand = 0x1018E6C; // IEnumerator RunCommand(string)
static const uintptr_t RVA_Terminal_WriteLine  = 0x1018CC8; // void WriteLine(string)
static const uintptr_t RVA_Storage_Write       = 0x10085D8; // File Write(string path, string content)
// ---- field offsets ----
static const int OFF_App_system        = 0x58;  // App.system
static const int OFF_CS_AllStorage     = 0x38;  // ComputerSystem.<AllStorage>
static const int OFF_Storage_files     = 0x98;  // Storage.files
static const int OFF_File_path         = 0x10;
static const int OFF_File_content      = 0x18;
static const int OFF_File_hidden       = 0x20;
static const int OFF_Storage_name      = 0x88;

typedef void* (*fn_string_new)(const char*);
static fn_string_new il2cpp_string_new_;
typedef void  (*fn_WriteLine)(void*, void*, void*);
static fn_WriteLine Terminal_WriteLine;
typedef void* (*fn_Run)(void*, void*, void*);
static fn_Run orig_Run, orig_RunCommand;
typedef void* (*fn_SWrite)(void*, void*, void*, void*);
static fn_SWrite Storage_Write;

// ---- il2cpp helpers ----
static std::string s2u8(void* s) {
    std::string o; if (!s) return o;
    int len = *(int*)((char*)s + 0x10); const uint16_t* c = (const uint16_t*)((char*)s + 0x14);
    if (len < 0 || len > 1000000) return o;
    for (int i = 0; i < len; i++) {
        uint32_t u = c[i];
        if (u >= 0xD800 && u < 0xDC00 && i + 1 < len) { u = 0x10000 + ((u - 0xD800) << 10) + (c[++i] - 0xDC00); }
        if (u < 0x80) o += (char)u;
        else if (u < 0x800) { o += (char)(0xC0 | (u >> 6)); o += (char)(0x80 | (u & 63)); }
        else if (u < 0x10000) { o += (char)(0xE0 | (u >> 12)); o += (char)(0x80 | ((u >> 6) & 63)); o += (char)(0x80 | (u & 63)); }
        else { o += (char)(0xF0 | (u >> 18)); o += (char)(0x80 | ((u >> 12) & 63)); o += (char)(0x80 | ((u >> 6) & 63)); o += (char)(0x80 | (u & 63)); }
    }
    return o;
}
static void* rd(void* p, int off) { return p ? *(void**)((char*)p + off) : nullptr; }
// List<T>: _items @0x10, _size @0x18 ; T[] elements start @0x20
static int list_size(void* l) { return l ? *(int*)((char*)l + 0x18) : 0; }
static void* list_at(void* l, int i) { void* items = rd(l, 0x10); return items ? *(void**)((char*)items + 0x20 + 8 * i) : nullptr; }

static void say(void* term, const std::string& line) {
    if (!Terminal_WriteLine || !il2cpp_string_new_) return;
    Terminal_WriteLine(term, il2cpp_string_new_(line.c_str()), nullptr);
}

// ---- tar extract (GNU/ustar, regular files + dirs) ----
static void mkdirs(const std::string& p) {
    for (size_t i = 1; i < p.size(); i++) if (p[i] == '/') { std::string d = p.substr(0, i); mkdir(d.c_str(), 0755); }
    mkdir(p.c_str(), 0755);
}
static bool untar(const std::string& tarpath, const std::string& dest) {
    FILE* f = fopen(tarpath.c_str(), "rb"); if (!f) return false;
    char h[512]; std::string longname; long n = 0;
    while (fread(h, 1, 512, f) == 512) {
        if (h[0] == 0) break;
        std::string name(h, strnlen(h, 100));
        if (!memcmp(h + 257, "ustar", 5) && h[345]) { std::string pre(h + 345, strnlen(h + 345, 155)); name = pre + "/" + name; }
        long size = strtol(std::string(h + 124, 12).c_str(), nullptr, 8);
        char type = h[156];
        std::string data;
        if (type == 'L' || type == 'x' || type == '0' || type == 0 || type == '5') {
            if (type != '5') { data.resize(size); if (size && fread(&data[0], 1, size, f) != (size_t)size) break; }
            long pad = (512 - size % 512) % 512; if (type != '5' && pad) fseek(f, pad, SEEK_CUR);
        } else { fseek(f, ((size + 511) / 512) * 512, SEEK_CUR); continue; }
        if (type == 'L') { longname.assign(data.c_str()); continue; }
        if (type == 'x') continue;
        if (!longname.empty()) { name = longname; longname.clear(); }
        std::string full = dest + "/" + name;
        if (type == '5') { mkdirs(full); continue; }
        size_t sl = full.rfind('/'); if (sl != std::string::npos) mkdirs(full.substr(0, sl));
        FILE* o = fopen(full.c_str(), "wb"); if (o) { fwrite(data.data(), 1, data.size(), o); fclose(o); n++; }
    }
    fclose(f); LOG("untar: %ld files -> %s", n, dest.c_str()); return true;
}

// ---- Python ----
static void* g_py; static bool g_py_ready = false, g_py_failed = false;
#define PYSYM(name, type) static type name##_
typedef void (*t_InitEx)(int); typedef int (*t_Simple)(const char*); typedef void* (*t_Add)(const char*);
typedef void* (*t_Dict)(void*); typedef void* (*t_Get)(void*, const char*); typedef void* (*t_CallF)(void*, const char*, ...);
typedef const char* (*t_U8)(void*); typedef void (*t_Void)(); typedef void (*t_Dec)(void*);
static t_InitEx Py_InitializeEx_; static t_Simple PyRun_SimpleString_; static t_Add PyImport_AddModule_;
static t_Dict PyModule_GetDict_; static t_Get PyDict_GetItemString_; static t_CallF PyObject_CallFunction_;
static t_U8 PyUnicode_AsUTF8_; static t_Void PyErr_Print_; static t_Dec Py_DecRef_;

static const char* BOOT = R"PY(
import sys, io, os, traceback, importlib.machinery, importlib.util
_NAT = os.environ.get('PYMOD_NATDIR', '')
class _ExtFinder:
    @classmethod
    def find_spec(cls, name, path=None, target=None):
        if '.' in name: return None
        p = os.path.join(_NAT, 'libpyext_' + name + '.so')
        if os.path.exists(p):
            return importlib.util.spec_from_file_location(name, p, loader=importlib.machinery.ExtensionFileLoader(name, p))
        return None
sys.meta_path.append(_ExtFinder)
def __pc_run(sep_args, code, cwd):
    args = sep_args.split('\x1f')
    out = io.StringIO(); old = (sys.stdout, sys.stderr); sys.stdout = sys.stderr = out
    try:
        try: os.chdir(cwd)
        except Exception: pass
        sys.argv = args
        g = {'__name__': '__main__', '__file__': args[0], 'PC_FILES': cwd}
        exec(compile(code, args[0], 'exec'), g)
    except SystemExit: pass
    except BaseException: traceback.print_exc()
    finally: sys.stdout, sys.stderr = old
    return out.getvalue()
)PY";

static bool py_init() {
    if (g_py_ready) return true; if (g_py_failed) return false;
    g_py_failed = true;
    std::string marker = g_home + "/.installed_v1";
    if (access(marker.c_str(), F_OK) != 0) {
        mkdirs(g_home);
        if (!untar(g_natdir + "/libpystdlib.so", g_home)) { LOG("cannot read libpystdlib.so"); return false; }
        FILE* m = fopen(marker.c_str(), "w"); if (m) { fputs("ok", m); fclose(m); }
    }
    std::string pylib; { DIR* d = opendir(g_natdir.c_str()); if (d) { struct dirent* e; while ((e = readdir(d))) { std::string n = e->d_name; if (n.rfind("libpython3", 0) == 0 && n.size() > 3 && n.compare(n.size() - 3, 3, ".so") == 0) { pylib = g_natdir + "/" + n; break; } } closedir(d); } }
    if (pylib.empty()) { LOG("libpython3*.so not found in %s", g_natdir.c_str()); return false; }
    g_py = dlopen(pylib.c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (!g_py) { LOG("dlopen libpython failed: %s", dlerror()); return false; }
#define S(n) n##_ = (decltype(n##_))dlsym(g_py, #n); if (!n##_) { LOG("missing %s", #n); return false; }
    S(Py_InitializeEx) S(PyRun_SimpleString) S(PyImport_AddModule) S(PyModule_GetDict)
    S(PyDict_GetItemString) S(PyObject_CallFunction) S(PyUnicode_AsUTF8) S(PyErr_Print) S(Py_DecRef)
    setenv("PYTHONHOME", g_home.c_str(), 1);
    setenv("PYTHONDONTWRITEBYTECODE", "1", 1);
    setenv("PYTHONUTF8", "1", 1);
    setenv("HOME", g_files.c_str(), 1);
    setenv("TMPDIR", g_files.c_str(), 1);
    setenv("PYMOD_NATDIR", g_natdir.c_str(), 1);
    Py_InitializeEx_(0);
    if (PyRun_SimpleString_(BOOT) != 0) { LOG("boot script failed"); return false; }
    g_py_failed = false; g_py_ready = true; LOG("python ready"); return true;
}

static std::string py_exec(const std::vector<std::string>& argv, const std::string& code) {
    std::string a; for (size_t i = 0; i < argv.size(); i++) { if (i) a += '\x1f'; a += argv[i]; }
    void* main = PyImport_AddModule_("__main__"); void* d = PyModule_GetDict_(main);
    void* fn = PyDict_GetItemString_(d, "__pc_run");
    void* r = PyObject_CallFunction_(fn, "sss", a.c_str(), code.c_str(), g_files.c_str());
    if (!r) { PyErr_Print_(); return "python: internal error (see pymod.log)"; }
    const char* s = PyUnicode_AsUTF8_(r); std::string out = s ? s : ""; Py_DecRef_(r); return out;
}

// ---- virtual FS lookup ----
static std::string lower(std::string s) { for (auto& c : s) c = tolower((unsigned char)c); return s; }
static std::string base(const std::string& p) { size_t i = p.find_last_of("/\\"); return i == std::string::npos ? p : p.substr(i + 1); }
static void* find_file(void* term, const std::string& name, void** stOut) {
    void* sys = rd(term, OFF_App_system); void* all = rd(sys, OFF_CS_AllStorage);
    int ns = list_size(all); if (ns < 0 || ns > 64) return nullptr;
    std::string ln = lower(name), lb = lower(base(name));
    void* best = nullptr; void* bestSt = nullptr;
    for (int i = 0; i < ns; i++) {
        void* st = list_at(all, i); void* fl = rd(st, OFF_Storage_files); int nf = list_size(fl);
        if (nf < 0 || nf > 100000) continue;
        for (int j = 0; j < nf; j++) {
            void* f = list_at(fl, j); if (!f) continue;
            std::string p = lower(s2u8(rd(f, OFF_File_path)));
            if (p == ln) { if (stOut) *stOut = st; return f; }
            if (!best && lower(base(p)) == lb) { best = f; bestSt = st; }
        }
    }
    if (stOut) *stOut = bestSt;
    return best;
}
static bool find_vfile(void* term, const std::string& name, std::string& content) {
    void* f = find_file(term, name, nullptr); if (!f) return false;
    content = s2u8(rd(f, OFF_File_content)); return true;
}
static void* default_storage(void* term) {
    void* sys = rd(term, OFF_App_system); void* all = rd(sys, OFF_CS_AllStorage);
    int ns = list_size(all); if (ns < 0 || ns > 64) return nullptr;
    for (int i = 0; i < ns; i++) { void* st = list_at(all, i); if (st && rd(st, OFF_Storage_files)) return st; }
    return nullptr;
}
static bool vwrite(void* term, const std::string& path, const std::string& content) {
    void* st = nullptr; find_file(term, path, &st);
    if (!st) st = default_storage(term);
    if (!st || !Storage_Write) return false;
    Storage_Write(st, il2cpp_string_new_(path.c_str()), il2cpp_string_new_(content.c_str()), nullptr);
    return true;
}
static std::string unescape(const std::string& in) {
    std::string o; for (size_t i = 0; i < in.size(); i++) {
        if (in[i] == '\\' && i + 1 < in.size()) { char c = in[i + 1]; if (c == 'n') { o += '\n'; i++; continue; } if (c == 't') { o += '\t'; i++; continue; } if (c == '\\') { o += '\\'; i++; continue; } }
        o += in[i]; }
    return o;
}

static std::vector<std::string> split_ws(const std::string& s) {
    std::vector<std::string> v; std::string cur; bool q = false; char qc = 0;
    for (char c : s) {
        if (q) { if (c == qc) q = false; else cur += c; }
        else if (c == '"' || c == '\'') { q = true; qc = c; }
        else if (c == ' ' || c == '\t') { if (!cur.empty()) { v.push_back(cur); cur.clear(); } }
        else cur += c;
    }
    if (!cur.empty()) v.push_back(cur); return v;
}

// returns true if handled
static bool handle(void* term, const std::string& line) {
    std::string t = line; while (!t.empty() && (t[0] == ' ' || t[0] == '\t')) t.erase(0, 1);
    size_t sp = t.find_first_of(" \t"); std::string cmd = lower(t.substr(0, sp));
    std::string rest = sp == std::string::npos ? "" : t.substr(sp + 1);
    while (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
    if (cmd == "pyhelp") {
        say(term, "pymod commands:");
        say(term, " python <file> [args]   run a file (virtual FS or real path)");
        say(term, " python -c \"code\"       run one-liner");
        say(term, " ls                     list files    |  ls -a  show hidden");
        say(term, " cat <file>             print file");
        say(term, " touch <file>           create empty file");
        say(term, " write <file> <text>    write text (\\n = new line)");
        say(term, " append <file> <text>   append text line");
        say(term, " pylog                  show pymod.log");
        say(term, "Edit big files with the TextEditor app.");
        return true;
    }
    if (cmd == "pylog") {
        FILE* f = fopen((g_files + "/pymod.log").c_str(), "r"); if (!f) { say(term, "no log"); return true; }
        std::vector<std::string> L; char b[1024]; while (fgets(b, sizeof b, f)) { std::string l = b; while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back(); L.push_back(l); }
        fclose(f); for (size_t i = L.size() > 25 ? L.size() - 25 : 0; i < L.size(); i++) say(term, L[i]); return true;
    }
    if (cmd == "ls" || cmd == "dir") {
        bool all = rest.find("-a") != std::string::npos; int total = 0;
        void* sys = rd(term, OFF_App_system); void* al = rd(sys, OFF_CS_AllStorage); int ns = list_size(al);
        if (ns < 0 || ns > 64) { say(term, "ls: no storage"); return true; }
        for (int i = 0; i < ns; i++) {
            void* st = list_at(al, i); void* fl = rd(st, OFF_Storage_files); int nf = list_size(fl); if (nf < 0 || nf > 100000) continue;
            say(term, "[" + s2u8(rd(st, OFF_Storage_name)) + "]");
            for (int j = 0; j < nf; j++) { void* f = list_at(fl, j); if (!f) continue;
                if (*((char*)f + OFF_File_hidden) && !all) continue;
                say(term, "  " + s2u8(rd(f, OFF_File_path)) + "  (" + std::to_string(s2u8(rd(f, OFF_File_content)).size()) + " B)"); total++; }
        }
        if (!total) say(term, "(no files)"); return true;
    }
    if (cmd == "cat" || cmd == "type") {
        if (rest.empty()) { say(term, "usage: cat <file>"); return true; }
        std::string c; if (!find_vfile(term, rest, c)) { say(term, "cat: " + rest + ": no such file"); return true; }
        size_t p = 0; while (p <= c.size()) { size_t e = c.find('\n', p); if (e == std::string::npos) { if (p < c.size()) say(term, c.substr(p)); break; } say(term, c.substr(p, e - p)); p = e + 1; }
        return true;
    }
    if (cmd == "touch") {
        if (rest.empty()) { say(term, "usage: touch <file>"); return true; }
        if (find_file(term, rest, nullptr)) return true;
        say(term, vwrite(term, rest, "") ? "created " + rest : "touch: failed"); return true;
    }
    if (cmd == "write" || cmd == "append") {
        size_t q = rest.find(' '); std::string fn = rest.substr(0, q), txt = q == std::string::npos ? "" : unescape(rest.substr(q + 1));
        if (fn.empty()) { say(term, "usage: " + cmd + " <file> <text>"); return true; }
        if (cmd == "append") { std::string old; if (find_vfile(term, fn, old)) { if (!old.empty() && old.back() != '\n') old += "\n"; txt = old + txt; } }
        say(term, vwrite(term, fn, txt) ? "ok" : cmd + ": failed"); return true;
    }
    if (cmd != "python" && cmd != "py" && cmd != "python3") return false;
    LOG("cmd: %s", line.c_str());
    if (!py_init()) { say(term, "python: runtime failed to start. See " + g_files + "/pymod.log"); return true; }
    std::string code, name; std::vector<std::string> av;
    std::string r2 = rest; while (!r2.empty() && r2[0] == ' ') r2.erase(0, 1);
    if (r2.empty()) { say(term, "usage: python <file.py> [args]   |   python -c \"code\""); return true; }
    if (r2.compare(0, 2, "-c") == 0) { code = r2.substr(2); while (!code.empty() && code[0] == ' ') code.erase(0, 1);
        if (code.size() > 1 && (code[0] == '"' || code[0] == '\'') && code.back() == code[0]) code = code.substr(1, code.size() - 2);
        av = { "-c" }; }
    else {
        av = split_ws(r2); name = av[0];
        if (!find_vfile(term, name, code)) {
            FILE* f = fopen(name.c_str(), "rb");
            if (!f) { say(term, "python: can't open file '" + name + "'"); return true; }
            char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) code.append(b, n); fclose(f);
        }
    }
    std::string out = py_exec(av, code);
    if (out.size() > 20000) out = out.substr(0, 20000) + "\n...(truncated)";
    size_t p = 0; while (p <= out.size()) { size_t e = out.find('\n', p); if (e == std::string::npos) { if (p < out.size()) say(term, out.substr(p)); break; } say(term, out.substr(p, e - p)); p = e + 1; }
    return true;
}

static void* my_Run(void* self, void* cmd, void* mi) {
    std::string c = s2u8(cmd);
    if (handle(self, c)) cmd = il2cpp_string_new_("");
    return orig_Run(self, cmd, mi);
}
static void* my_RunCommand(void* self, void* cmd, void* mi) {
    std::string c = s2u8(cmd);
    if (handle(self, c)) cmd = il2cpp_string_new_("");
    return orig_RunCommand(self, cmd, mi);
}

// ---- bootstrap ----
static int phdr_cb(struct dl_phdr_info* i, size_t, void* d) {
    if (i->dlpi_name && strstr(i->dlpi_name, "libil2cpp.so")) { *(uintptr_t*)d = i->dlpi_addr; return 1; } return 0;
}
static void* worker(void*) {
    uintptr_t bias = 0;
    for (int i = 0; i < 1200 && !bias; i++) { dl_iterate_phdr(phdr_cb, &bias); if (!bias) usleep(100000); }
    if (!bias) { LOG("libil2cpp not found"); return nullptr; }
    void* h = dlopen("libil2cpp.so", RTLD_NOW | RTLD_NOLOAD);
    il2cpp_string_new_ = h ? (fn_string_new)dlsym(h, "il2cpp_string_new") : nullptr;
    if (!il2cpp_string_new_) { LOG("il2cpp_string_new missing"); return nullptr; }
    Terminal_WriteLine = (fn_WriteLine)(bias + RVA_Terminal_WriteLine);
    Storage_Write = (fn_SWrite)(bias + RVA_Storage_Write);
    A64HookFunction((void*)(bias + RVA_Terminal_Run), (void*)my_Run, (void**)&orig_Run);
    A64HookFunction((void*)(bias + RVA_Terminal_RunCommand), (void*)my_RunCommand, (void**)&orig_RunCommand);
    int r1 = orig_Run != nullptr, r2 = orig_RunCommand != nullptr;
    LOG("hooks installed: bias=%lx run=%d runcmd=%d", (unsigned long)bias, r1, r2);
    return nullptr;
}
__attribute__((constructor)) static void init() {
    char buf[256] = {0}; FILE* f = fopen("/proc/self/cmdline", "r"); if (f) { fread(buf, 1, 255, f); fclose(f); }
    g_pkg = buf; g_files = "/data/data/" + g_pkg + "/files"; g_home = g_files + "/pyhome";
    mkdirs(g_files);
    Dl_info di; if (dladdr((void*)&init, &di) && di.dli_fname) { std::string p = di.dli_fname; g_natdir = p.substr(0, p.find_last_of('/')); }
    LOG("pymod loaded: pkg=%s natdir=%s", g_pkg.c_str(), g_natdir.c_str());
    pthread_t t; pthread_create(&t, nullptr, worker, nullptr); pthread_detach(t);
}
