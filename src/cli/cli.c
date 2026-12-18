#include "common.h"
#include "packer.h"
#include "resource.h"
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define RC_OK    0
#define RC_BUILD 1
#define RC_USAGE 2

typedef struct {
  const WCHAR* name;
  const WCHAR* exe;
  const WCHAR* source;
  const WCHAR* url;
  const WCHAR* out;
  const WCHAR* version;
  const WCHAR* publisher;
  const WCHAR* description;
  const WCHAR* icon;
  const WCHAR* logo;
  const WCHAR* banner;
  const WCHAR* sha256;
  const WCHAR* context_label;
  const WCHAR* config;
  int all_users;
  int no_desktop;
  int launch;
  int context_menu;
  int force;
  int quiet;
  int help;
} Opts;

static const struct { const WCHAR* flag; size_t off; } k_values[] = {
  { L"--name",          offsetof(Opts, name) },
  { L"--exe",           offsetof(Opts, exe) },
  { L"--source",        offsetof(Opts, source) },
  { L"--url",           offsetof(Opts, url) },
  { L"--out",           offsetof(Opts, out) },
  { L"--version",       offsetof(Opts, version) },
  { L"--publisher",     offsetof(Opts, publisher) },
  { L"--description",   offsetof(Opts, description) },
  { L"--icon",          offsetof(Opts, icon) },
  { L"--logo",          offsetof(Opts, logo) },
  { L"--banner",        offsetof(Opts, banner) },
  { L"--sha256",        offsetof(Opts, sha256) },
  { L"--context-label", offsetof(Opts, context_label) },
  { L"--config",        offsetof(Opts, config) }
};

static const size_t k_paths[] = {
  offsetof(Opts, source),
  offsetof(Opts, out),
  offsetof(Opts, icon),
  offsetof(Opts, logo),
  offsetof(Opts, banner)
};

static WCHAR g_paths[ARRAYSIZE(k_values)][MAX_PATH];

static const struct { const WCHAR* flag; size_t off; } k_flags[] = {
  { L"--all-users",    offsetof(Opts, all_users) },
  { L"--no-desktop",   offsetof(Opts, no_desktop) },
  { L"--launch",       offsetof(Opts, launch) },
  { L"--context-menu", offsetof(Opts, context_menu) },
  { L"--force",        offsetof(Opts, force) },
  { L"--quiet",        offsetof(Opts, quiet) },
  { L"--help",         offsetof(Opts, help) },
  { L"-h",             offsetof(Opts, help) },
  { L"/?",             offsetof(Opts, help) }
};

static const WCHAR k_usage[] =
L"Usage:\n"
L"  installer-maker-cli --name <text> --exe <path> --out <file> (--source <folder> | --url <link>) [options]\n"
L"  installer-maker-cli --config <file> [options]\n"
L"\n"
L"Required:\n"
L"  --name <text>            Product name\n"
L"  --exe <path>             Main program, relative to the app folder\n"
L"  --out <file>             Installer to create\n"
L"  --source <folder>        App folder to pack\n"
L"  --url <link>             HTTPS link to download at install time (instead of --source)\n"
L"\n"
L"Options:\n"
L"  --version <text>         Version shown in setup (default 1.0.0)\n"
L"  --publisher <text>       Publisher name\n"
L"  --description <text>     Short description\n"
L"  --icon <file.ico>        Installer icon\n"
L"  --logo <image>           Logo image\n"
L"  --banner <image>         Sidebar banner image\n"
L"  --sha256 <hex>           Expected checksum of the download (with --url)\n"
L"  --all-users              Default to an all-users install\n"
L"  --no-desktop             Do not create a desktop shortcut by default\n"
L"  --launch                 Offer to launch the app when setup finishes\n"
L"  --context-menu           Add an Explorer right-click entry\n"
L"  --context-label <text>   Right-click entry text (implies --context-menu)\n"
L"  --force                  Replace the output file if it exists\n"
L"  --quiet                  Print errors only\n"
L"  --config <file>          Read options from a config file (command-line options win)\n"
L"  --help                   Show this help\n"
L"\n"
L"Config file (UTF-8 or UTF-16), one key=value per line. Keys are the option names\n"
L"without the leading dashes; switches may be written as all-users=1 or just all-users.\n"
L"Lines starting with ; or # are ignored. Relative paths are resolved from the\n"
L"config file's folder.\n"
L"\n"
L"  name=My App\n"
L"  exe=bin\\MyApp.exe\n"
L"  source=build\n"
L"  out=dist\\MyAppSetup.exe\n"
L"  all-users=1\n"
L"\n"
L"Exit codes: 0 success, 1 build failed, 2 invalid arguments\n";

static int g_quiet;

static void emit(DWORD which, const WCHAR* s)
{
  HANDLE h = GetStdHandle(which);
  DWORD mode, wr;
  char u8[4096];
  int n;
  if (h == NULL || h == INVALID_HANDLE_VALUE) return;
  if (GetConsoleMode(h, &mode)) {
    WriteConsoleW(h, s, (DWORD)lstrlenW(s), &wr, NULL);
    return;
  }
  n = WideCharToMultiByte(CP_UTF8, 0, s, -1, u8, sizeof(u8), NULL, NULL);
  if (n > 1) WriteFile(h, u8, (DWORD)(n - 1), &wr, NULL);
}

static void vsay(DWORD which, const WCHAR* fmt, va_list ap)
{
  WCHAR buf[1024];
  _vsnwprintf(buf, 1023, fmt, ap);
  buf[1023] = 0;
  emit(which, buf);
}

static void info(const WCHAR* fmt, ...)
{
  va_list ap;
  if (g_quiet) return;
  va_start(ap, fmt);
  vsay(STD_OUTPUT_HANDLE, fmt, ap);
  va_end(ap);
}

static void fail(const WCHAR* fmt, ...)
{
  va_list ap;
  emit(STD_ERROR_HANDLE, L"error: ");
  va_start(ap, fmt);
  vsay(STD_ERROR_HANDLE, fmt, ap);
  va_end(ap);
}

static int opt_value(int argc, WCHAR** argv, int* i, const WCHAR* flag, const WCHAR** out)
{
  size_t n = wcslen(flag);
  const WCHAR* a = argv[*i];
  if (!wcscmp(a, flag)) {
    if (*i + 1 >= argc) { fail(L"%s needs a value.\n", flag); return -1; }
    *out = argv[++*i];
    return 1;
  }
  if (!wcsncmp(a, flag, n) && a[n] == L'=') {
    *out = a + n + 1;
    return 1;
  }
  return 0;
}

static int parse(int argc, WCHAR** argv, Opts* o)
{
  int i;
  for (i = 1; i < argc; ++i) {
    int hit = 0;
    size_t j;
    for (j = 0; j < ARRAYSIZE(k_flags) && !hit; ++j) {
      if (!wcscmp(argv[i], k_flags[j].flag)) {
        *(int*)((char*)o + k_flags[j].off) = 1;
        hit = 1;
      }
    }
    for (j = 0; j < ARRAYSIZE(k_values) && !hit; ++j) {
      int r = opt_value(argc, argv, &i, k_values[j].flag, (const WCHAR**)((char*)o + k_values[j].off));
      if (r < 0) return 0;
      hit = r;
    }
    if (!hit) { fail(L"Unknown option: %s\n", argv[i]); return 0; }
  }
  return 1;
}

static int is_dir(const WCHAR* p)
{
  DWORD a = GetFileAttributesW(p);
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static int is_file(const WCHAR* p)
{
  DWORD a = GetFileAttributesW(p);
  return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static int put_field(WCHAR* dst, size_t cap, const WCHAR* v, const WCHAR* flag)
{
  if ((size_t)lstrlenW(v) >= cap) {
    fail(L"%s is too long (max %u characters).\n", flag, (unsigned)(cap - 1));
    return 0;
  }
  lstrcpyW(dst, v);
  return 1;
}

static int normalize_exe(const WCHAR* in, WCHAR* out, size_t cap)
{
  WCHAR tmp[260];
  char u8[600];
  WCHAR* p;
  if ((size_t)lstrlenW(in) >= cap || (size_t)lstrlenW(in) >= ARRAYSIZE(tmp)) {
    fail(L"--exe is too long (max %u characters).\n", (unsigned)(cap - 1));
    return 0;
  }
  lstrcpyW(tmp, in);
  for (p = tmp; *p; ++p) if (*p == L'\\') *p = L'/';
  if (!WideCharToMultiByte(CP_UTF8, 0, tmp, -1, u8, sizeof(u8), NULL, NULL) || !rel_path_is_safe(u8)) {
    fail(L"--exe must be a relative path inside the app, such as MyApp.exe or bin\\MyApp.exe.\n");
    return 0;
  }
  for (p = tmp; *p; ++p) if (*p == L'/') *p = L'\\';
  lstrcpyW(out, tmp);
  return 1;
}

static int make_cfg(const Opts* o, AppConfig* c)
{
  WCHAR label[160];
  cfg_defaults(c);

  if (!o->name || !o->exe) { fail(L"--name and --exe are required.\n"); return 0; }
  if (!o->out) { fail(L"--out is required.\n"); return 0; }
  if (!!o->source == !!o->url) { fail(L"Use exactly one of --source or --url.\n"); return 0; }
  if (o->sha256 && !o->url) { fail(L"--sha256 only applies with --url.\n"); return 0; }

  if (!put_field(c->name, ARRAYSIZE(c->name), o->name, L"--name")) return 0;
  if (!cfg_name_is_valid(c->name)) {
    fail(L"--name can't be empty, start or end with a space, end with a dot, or contain \\ / : * ? \" < > |\n");
    return 0;
  }
  if (!normalize_exe(o->exe, c->exe, ARRAYSIZE(c->exe))) return 0;
  if (o->version && !put_field(c->version, ARRAYSIZE(c->version), o->version, L"--version")) return 0;
  if (o->publisher && !put_field(c->publisher, ARRAYSIZE(c->publisher), o->publisher, L"--publisher")) return 0;
  if (o->description && !put_field(c->description, ARRAYSIZE(c->description), o->description, L"--description")) return 0;
  if (o->url) {
    if (!put_field(c->url, ARRAYSIZE(c->url), o->url, L"--url")) return 0;
    c->source_link = 1;
  }
  if (o->sha256 && !put_field(c->sha256, ARRAYSIZE(c->sha256), o->sha256, L"--sha256")) return 0;

  c->allusers = o->all_users;
  c->launch = o->launch;
  if (o->no_desktop) c->desktop = 0;
  if (o->context_menu || o->context_label) {
    c->ctx_offer = 1;
    if (o->context_label) {
      if (!put_field(c->ctxlabel, ARRAYSIZE(c->ctxlabel), o->context_label, L"--context-label")) return 0;
    }
    else {
      wsprintfW(label, L"Open with %s", c->name);
      lstrcpynW(c->ctxlabel, label, ARRAYSIZE(c->ctxlabel));
    }
  }
  cfg_finish(c);
  return 1;
}

static int full_path(const WCHAR* in, WCHAR* out, const WCHAR* flag)
{
  DWORD n = GetFullPathNameW(in, MAX_PATH, out, NULL);
  if (!n || n >= MAX_PATH) { fail(L"%s is not a usable path.\n", flag); return 0; }
  return 1;
}

static int resolve_source(const Opts* o, WCHAR* src)
{
  int n;
  src[0] = 0;
  if (!o->source) return 1;
  if (!full_path(o->source, src, L"--source")) return 0;
  n = lstrlenW(src);
  while (n > 3 && src[n - 1] == L'\\') src[--n] = 0;
  if (!is_dir(src)) { fail(L"The app folder does not exist: %s\n", src); return 0; }
  return 1;
}

static int resolve_out(const Opts* o, WCHAR* out)
{
  WCHAR par[MAX_PATH];
  WCHAR* s;
  int n;
  if (!full_path(o->out, out, L"--out")) return 0;
  n = lstrlenW(out);
  if (n < 5 || lstrcmpiW(out + n - 4, L".exe") != 0) {
    if (n + 4 >= MAX_PATH) { fail(L"--out is too long.\n"); return 0; }
    lstrcatW(out, L".exe");
  }
  lstrcpyW(par, out);
  s = wcsrchr(par, L'\\');
  if (s) { if (s - par <= 2) s[1] = 0; else *s = 0; }
  if (!is_dir(par)) { fail(L"The output folder does not exist: %s\n", par); return 0; }
  if (is_dir(out)) { fail(L"--out names a folder: %s\n", out); return 0; }
  if (is_file(out) && !o->force) {
    fail(L"%s already exists. Use --force to replace it.\n", out);
    return 0;
  }
  return 1;
}

static int check_asset(const WCHAR* path, const WCHAR* flag)
{
  if (path && !is_file(path)) { fail(L"%s file not found: %s\n", flag, path); return 0; }
  return 1;
}

#define CFG_MAX (1024 * 1024)

static int is_path_opt(size_t off)
{
  size_t i;
  for (i = 0; i < ARRAYSIZE(k_paths); ++i)
    if (k_paths[i] == off) return 1;
  return 0;
}

static WCHAR* trim_ws(WCHAR* s)
{
  WCHAR* e;
  while (*s == L' ' || *s == L'\t') ++s;
  e = s + wcslen(s);
  while (e > s && (e[-1] == L' ' || e[-1] == L'\t' || e[-1] == L'\r')) --e;
  *e = 0;
  return s;
}

static int rebase(const WCHAR* base, const WCHAR* v, WCHAR* dst)
{
  int rooted = v[0] == L'\\' || v[0] == L'/' || (v[0] && v[1] == L':');
  size_t n = wcslen(v) + (rooted ? 0 : wcslen(base));
  if (n >= MAX_PATH) return 0;
  dst[0] = 0;
  if (!rooted) lstrcatW(dst, base);
  lstrcatW(dst, v);
  return 1;
}

static int parse_bool(const WCHAR* v, int* out)
{
  if (!v || !lstrcmpiW(v, L"1") || !lstrcmpiW(v, L"true") || !lstrcmpiW(v, L"yes") || !lstrcmpiW(v, L"on")) {
    *out = 1;
    return 1;
  }
  if (!lstrcmpiW(v, L"0") || !lstrcmpiW(v, L"false") || !lstrcmpiW(v, L"no") || !lstrcmpiW(v, L"off")) {
    *out = 0;
    return 1;
  }
  return 0;
}

static WCHAR* read_text(const WCHAR* path)
{
  HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  LARGE_INTEGER sz;
  DWORD len, rd = 0;
  unsigned char* raw;
  WCHAR* text;
  int off = 0, n = 0;

  if (h == INVALID_HANDLE_VALUE) { fail(L"Could not open the config file: %s\n", path); return NULL; }
  if (!GetFileSizeEx(h, &sz) || sz.QuadPart > CFG_MAX) {
    CloseHandle(h);
    fail(L"The config file is too large: %s\n", path);
    return NULL;
  }
  len = (DWORD)sz.QuadPart;
  raw = (unsigned char*)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)len + 2);
  if (!raw) { CloseHandle(h); fail(L"Out of memory.\n"); return NULL; }
  if (!ReadFile(h, raw, len, &rd, NULL) || rd != len) {
    CloseHandle(h);
    HeapFree(GetProcessHeap(), 0, raw);
    fail(L"Could not read the config file: %s\n", path);
    return NULL;
  }
  CloseHandle(h);
  raw[len] = 0;
  raw[len + 1] = 0;

  if (len >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
    len &= ~1u;
    raw[len] = 0;
    raw[len + 1] = 0;
    return (WCHAR*)(raw + 2);
  }

  if (len >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) off = 3;
  if (len > (DWORD)off) {
    n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char*)raw + off, (int)(len - off), NULL, 0);
    if (n <= 0) {
      HeapFree(GetProcessHeap(), 0, raw);
      fail(L"The config file must be saved as UTF-8 or UTF-16: %s\n", path);
      return NULL;
    }
  }
  text = (WCHAR*)HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)n + 1) * sizeof(WCHAR));
  if (!text) {
    HeapFree(GetProcessHeap(), 0, raw);
    fail(L"Out of memory.\n");
    return NULL;
  }
  if (n) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char*)raw + off, (int)(len - off), text, n);
  text[n] = 0;
  HeapFree(GetProcessHeap(), 0, raw);
  return text;
}

static int parse_config(WCHAR* text, const WCHAR* base, Opts* c)
{
  WCHAR* line = text;
  int ln = 0;

  while (*line) {
    WCHAR* cur = line;
    WCHAR* nl = wcschr(line, L'\n');
    WCHAR* eq;
    WCHAR* key;
    WCHAR* val = NULL;
    WCHAR flag[64];
    size_t j, n;
    int hit = 0;

    ++ln;
    if (nl) { *nl = 0; line = nl + 1; }
    else line += wcslen(line);

    cur = trim_ws(cur);
    if (!*cur || *cur == L';' || *cur == L'#' || *cur == L'[') continue;

    eq = wcschr(cur, L'=');
    if (eq) { *eq = 0; val = trim_ws(eq + 1); }
    key = trim_ws(cur);

    if (val) {
      n = wcslen(val);
      if (n >= 2 && val[0] == L'"' && val[n - 1] == L'"') { val[n - 1] = 0; ++val; }
    }

    if (!*key || wcslen(key) > 32) { fail(L"Config line %d: invalid key.\n", ln); return 0; }
    if (!lstrcmpiW(key, L"help") || !lstrcmpiW(key, L"config")) {
      fail(L"Config line %d: %s can't be set in a config file.\n", ln, key);
      return 0;
    }
    wsprintfW(flag, L"--%s", key);

    for (j = 0; j < ARRAYSIZE(k_values) && !hit; ++j) {
      if (lstrcmpiW(flag, k_values[j].flag)) continue;
      hit = 1;
      if (!val || !*val) { fail(L"Config line %d: %s needs a value.\n", ln, key); return 0; }
      if (is_path_opt(k_values[j].off)) {
        if (!rebase(base, val, g_paths[j])) { fail(L"Config line %d: %s is too long.\n", ln, key); return 0; }
        val = g_paths[j];
      }
      *(const WCHAR**)((char*)c + k_values[j].off) = val;
    }

    for (j = 0; j < ARRAYSIZE(k_flags) && !hit; ++j) {
      int b;
      if (lstrcmpiW(flag, k_flags[j].flag)) continue;
      hit = 1;
      if (!parse_bool(val, &b)) { fail(L"Config line %d: %s must be 1, 0, true, false, yes, no, on or off.\n", ln, key); return 0; }
      *(int*)((char*)c + k_flags[j].off) = b;
    }

    if (!hit) { fail(L"Config line %d: unknown option: %s\n", ln, key); return 0; }
  }
  return 1;
}

static int apply_config(Opts* o)
{
  Opts c;
  WCHAR path[MAX_PATH];
  WCHAR* text;
  WCHAR* s;
  size_t j;

  if (!o->config) return 1;
  if (!full_path(o->config, path, L"--config")) return 0;
  if (!is_file(path)) { fail(L"--config file not found: %s\n", path); return 0; }

  text = read_text(path);
  if (!text) return 0;

  s = wcsrchr(path, L'\\');
  if (s) s[1] = 0;

  memset(&c, 0, sizeof(c));
  if (!parse_config(text, path, &c)) return 0;

  for (j = 0; j < ARRAYSIZE(k_values); ++j) {
    const WCHAR** dst = (const WCHAR**)((char*)o + k_values[j].off);
    const WCHAR* src = *(const WCHAR**)((char*)&c + k_values[j].off);
    if (!*dst && src) *dst = src;
  }
  for (j = 0; j < ARRAYSIZE(k_flags); ++j) {
    int* dst = (int*)((char*)o + k_flags[j].off);
    int src = *(int*)((char*)&c + k_flags[j].off);
    if (src) *dst = 1;
  }
  return 1;
}

static const unsigned char* load_stub(size_t* len)
{
  HRSRC r = FindResourceW(NULL, MAKEINTRESOURCEW(IDR_STUB), RT_RCDATA);
  HGLOBAL g = r ? LoadResource(NULL, r) : NULL;
  if (!g) return NULL;
  *len = (size_t)SizeofResource(NULL, r);
  return (const unsigned char*)LockResource(g);
}

static void on_progress(void* ud, int pct, const WCHAR* text, int step)
{
  (void)ud;
  if (step && text) info(L"[%3d%%] %s\n", pct, text);
}

int wmain(int argc, WCHAR** argv)
{
  Opts o;
  AppConfig cfg;
  PackAssets pa;
  WCHAR src[MAX_PATH], out[MAX_PATH], err[300];
  WIN32_FILE_ATTRIBUTE_DATA fa;
  const unsigned char* stub;
  size_t stub_len = 0;
  unsigned long long size = 0;

  memset(&o, 0, sizeof(o));
  memset(&pa, 0, sizeof(pa));
  err[0] = 0;

  if (argc < 2) { emit(STD_ERROR_HANDLE, k_usage); return RC_USAGE; }
  if (!parse(argc, argv, &o)) {
    emit(STD_ERROR_HANDLE, L"Run installer-maker-cli --help for usage.\n");
    return RC_USAGE;
  }
  if (o.help) { emit(STD_OUTPUT_HANDLE, k_usage); return RC_OK; }
  if (!apply_config(&o)) {
    emit(STD_ERROR_HANDLE, L"Run installer-maker-cli --help for usage.\n");
    return RC_USAGE;
  }
  g_quiet = o.quiet;

  if (!make_cfg(&o, &cfg) || !resolve_source(&o, src) || !resolve_out(&o, out) ||
    !check_asset(o.icon, L"--icon") || !check_asset(o.logo, L"--logo") || !check_asset(o.banner, L"--banner")) {
    emit(STD_ERROR_HANDLE, L"Run installer-maker-cli --help for usage.\n");
    return RC_USAGE;
  }
  pa.icon = o.icon;
  pa.logo = o.logo;
  pa.banner = o.banner;

  stub = load_stub(&stub_len);
  if (!stub) {
    fail(L"The setup template is missing from this program. Rebuild the solution.\n");
    return RC_BUILD;
  }

  info(L"Building %s %s\n", cfg.name, cfg.version);
  if (!pack_installer(&cfg, src, out, stub, stub_len, &pa, on_progress, NULL, err, ARRAYSIZE(err))) {
    fail(L"%s\n", err[0] ? err : L"Could not build the installer.");
    return RC_BUILD;
  }

  if (GetFileAttributesExW(out, GetFileExInfoStandard, &fa))
    size = ((unsigned long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
  info(L"Created %s (%u KB)\n", out, (unsigned)(size / 1024));
  return RC_OK;
}