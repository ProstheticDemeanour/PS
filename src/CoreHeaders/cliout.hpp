// cliout.hpp : single-header C++17 CLI output library modelled on the Heroku CLI style guide
// https://devcenter.heroku.com/articles/cli-style-guide
//
// Rules from the guide that are baked in:
//   * stdout carries data; stderr carries warnings, errors and out-of-band task progress
//   * colour is semantic and sparse (magenta/cyan/blue/green/gray); red and yellow are
//     reserved for errors and warnings; colour is off for --no-color, COLOR=false,
//     NO_COLOR, TERM=dumb and non-TTY streams (decided per stream at write time)
//   * tables are grep-parseable: one complete record per line, header row + rule row,
//     no truncation unless stdout is a TTY
//   * --json and --terse (TSV) machine formats sit beside the human format
//   * actions print "Doing something for <thing>... done" on stderr, with a spinner on a
//     TTY and plain output otherwise
//
// Everything visual lives in Config::theme and Config::sym, so restyling is a matter of
// assigning to config().theme.* / config().sym.* once at startup.
//
// Build: C++17. On Linux with older glibc add -pthread (or #define CLIOUT_NO_THREADS to
// drop the animated spinner and the thread dependency).
//
// Quick tour:
//
//   #include "cliout.hpp"
//   namespace co = cliout;
//
//   int main(int argc, char** argv) {
//       co::consume_global_flags(argc, argv);          // strips --no-color --color --json --terse --ascii --unicode
//
//       co::header("myapp Releases");                  // "=== myapp Releases"   (human mode only)
//
//       co::Table t;
//       t.col("Version").col("Description", co::Align::Left, 40).col("User");
//       t.row({"v122", "Attach HEROKU_POSTGRESQL", "jeff@heroku.com"});
//       t.print();                                     // human, JSON or TSV depending on flags
//
//       co::Kv info;                                   // aligned "Key:   value" block
//       info.title("myapp").add("Region", "us").add("Stack", "heroku-24");
//       info.print();
//
//       {
//           co::Action a("Enabling maintenance mode for " + co::entity("myapp"));
//           // ... work ...
//           a.done();                                  // "...done" (green); dtor without done() prints "failed"
//       }
//
//       co::warn("config var FOO is deprecated");      //  ▸    Warning: ...   (stderr, yellow)
//       co::die("no such app", "run 'tool apps' to list apps");   // Error + hint, exit(1)
//   }

#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef CLIOUT_NO_THREADS
#include <chrono>
#include <condition_variable>
#include <thread>
#endif

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace cliout {

// ---------------------------------------------------------------------------------------
// Styles, symbols, theme
// ---------------------------------------------------------------------------------------

enum class Color { None, Black, Red, Green, Yellow, Blue, Magenta, Cyan, White, Gray };

struct Style {
    Color fg = Color::None;
    Color bg = Color::None;
    bool bold = false;
    bool dim = false;
    bool underline = false;
};

namespace detail {
inline int fg_code(Color c) {
    switch (c) {
        case Color::Black: return 30;
        case Color::Red: return 31;
        case Color::Green: return 32;
        case Color::Yellow: return 33;
        case Color::Blue: return 34;
        case Color::Magenta: return 35;
        case Color::Cyan: return 36;
        case Color::White: return 37;
        case Color::Gray: return 90;
        default: return -1;
    }
}
inline std::string sgr_open(const Style& s) {
    std::string codes;
    auto add = [&](int v) {
        if (!codes.empty()) codes += ';';
        codes += std::to_string(v);
    };
    if (s.bold) add(1);
    if (s.dim) add(2);
    if (s.underline) add(4);
    if (int f = fg_code(s.fg); f >= 0) add(f);
    if (int b = fg_code(s.bg); b >= 0) add(b + 10);
    return codes.empty() ? std::string() : "\033[" + codes + "m";
}
}  // namespace detail

struct Symbols {
    std::string rule;      // table rule row
    std::string ellipsis;  // truncation marker
    std::string arrow;     // error/warning gutter
    std::string entity;    // glyph prefixed to entity names (Heroku uses a hexagon for apps)
    std::string bullet;
    std::vector<std::string> spinner;

    static Symbols unicode() {
        return {"─", "…", "▸", "⬢ ", "•", {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"}};
    }
    static Symbols ascii() { return {"-", "...", ">", "* ", "*", {"|", "/", "-", "\\"}}; }
};

// Semantic roles. Defaults follow the guide: a couple of colours plus dim/bold.
struct Theme {
    Style entity{Color::Magenta};                              // primary nouns (apps, assets, projects)
    Style variable{Color::Green};                              // config vars, settings, values
    Style command{Color::Cyan};                                // commands, flags
    Style path{Color::None, Color::None, false, false, true};  // file paths
    Style header{Color::None, Color::None, true};              // "=== title"
    Style key{Color::None, Color::None, true};                 // key in key/value blocks
    Style table_header{Color::None, Color::None, true};
    Style table_rule{Color::Gray};
    Style muted{Color::Gray};                                  // hints, secondary text
    Style success{Color::Green};
    Style warning{Color::Yellow};
    Style error{Color::Red};
};

enum class ColorMode { Auto, Always, Never };
enum class Format { Human, Json, Terse };

struct Config {
    std::ostream* out = &std::cout;
    std::ostream* err = &std::cerr;
    std::istream* in = &std::cin;
    bool out_tty = false;  // set automatically for the std streams; set by hand for custom ones
    bool err_tty = false;
    bool in_tty = false;
    ColorMode color = ColorMode::Auto;
    Format format = Format::Human;
    bool unicode = true;
    bool spinner = true;  // animated spinner for Action on a TTY
    int width = 0;        // 0 = detect from terminal / COLUMNS / 80
    Theme theme;
    Symbols sym = Symbols::unicode();
};

namespace detail {
inline bool is_tty(FILE* f) {
#if defined(_WIN32)
    return _isatty(_fileno(f)) != 0;
#else
    return ::isatty(fileno(f)) != 0;
#endif
}
inline std::string env_lower(const char* name) {
    const char* v = std::getenv(name);
    std::string s = v ? v : "";
    for (auto& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}
inline bool detect_unicode() {
#if defined(_WIN32)
    // Legacy conhost often lacks the glyphs (braille spinner, hexagon, box rule), so only
    // assume Unicode under hosts known to render it: Windows Terminal, VS Code / other
    // TERM_PROGRAM terminals, and MSYS2/Git Bash. Override with --unicode / --ascii.
    return std::getenv("WT_SESSION") != nullptr || std::getenv("TERM_PROGRAM") != nullptr ||
           std::getenv("MSYSTEM") != nullptr;
#else
    for (const char* n : {"LC_ALL", "LC_CTYPE", "LANG"}) {
        std::string v = env_lower(n);
        if (v.empty()) continue;
        return v.find("utf-8") != std::string::npos || v.find("utf8") != std::string::npos;
    }
    return true;
#endif
}
inline Config make_config() {
    Config c;
    c.out_tty = is_tty(stdout);
    c.err_tty = is_tty(stderr);
    c.in_tty = is_tty(stdin);
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
    for (DWORD h : {STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) {
        HANDLE hd = GetStdHandle(h);
        DWORD mode = 0;
        if (hd != INVALID_HANDLE_VALUE && GetConsoleMode(hd, &mode))
            SetConsoleMode(hd, mode | 0x0004 /*ENABLE_VIRTUAL_TERMINAL_PROCESSING*/);
    }
#endif
    c.unicode = detect_unicode();
    {
        // CLIOUT_ASCII=1 forces ASCII, CLIOUT_ASCII=0 forces Unicode.
        std::string a = env_lower("CLIOUT_ASCII");
        if (a == "1" || a == "true" || a == "yes" || a == "on") c.unicode = false;
        else if (a == "0" || a == "false" || a == "no" || a == "off") c.unicode = true;
    }
    c.sym = c.unicode ? Symbols::unicode() : Symbols::ascii();

    std::string col = env_lower("COLOR");
    if (col == "false" || col == "0" || col == "no" || col == "off") c.color = ColorMode::Never;
    else if (col == "true" || col == "1" || col == "yes" || col == "always") c.color = ColorMode::Always;
    if (env_lower("TERM") == "dumb" && c.color == ColorMode::Auto) c.color = ColorMode::Never;
    if (const char* nc = std::getenv("NO_COLOR"); nc && *nc) c.color = ColorMode::Never;
    return c;
}
}  // namespace detail

inline Config& config() {
    static Config c = detail::make_config();
    return c;
}

inline void set_unicode(bool on) {
    Config& c = config();
    c.unicode = on;
    c.sym = on ? Symbols::unicode() : Symbols::ascii();
}

// Colour is applied to a stream only when it is a TTY (Auto), always, or never.
inline bool color_enabled(bool stream_is_tty) {
    switch (config().color) {
        case ColorMode::Always: return true;
        case ColorMode::Never: return false;
        default: return stream_is_tty;
    }
}

// ---------------------------------------------------------------------------------------
// Text utilities (ANSI aware, UTF-8 aware)
// ---------------------------------------------------------------------------------------

namespace detail {
// Length of an ANSI CSI sequence starting at s[i], or 0.
inline std::size_t ansi_len(std::string_view s, std::size_t i) {
    if (s[i] != 0x1B || i + 1 >= s.size() || s[i + 1] != '[') return 0;
    std::size_t j = i + 2;
    while (j < s.size() && !(s[j] >= 0x40 && s[j] <= 0x7E)) ++j;
    return j < s.size() ? j - i + 1 : s.size() - i;
}
inline std::pair<char32_t, std::size_t> decode_utf8(std::string_view s, std::size_t i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) return {c, 1};
    std::size_t n = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
    if (n == 1 || i + n > s.size()) return {0xFFFD, 1};
    char32_t cp = c & (0xFF >> (n + 1));
    for (std::size_t k = 1; k < n; ++k) {
        unsigned char cc = static_cast<unsigned char>(s[i + k]);
        if ((cc & 0xC0) != 0x80) return {0xFFFD, 1};
        cp = (cp << 6) | (cc & 0x3F);
    }
    return {cp, n};
}
inline std::size_t cp_width(char32_t c) {
    if (c < 0x20 || c == 0x7F) return 0;
    if ((c >= 0x300 && c <= 0x36F) || c == 0x200B || c == 0x200D || (c >= 0xFE00 && c <= 0xFE0F)) return 0;
    if ((c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF && c != 0x303F) ||
        (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE6F) ||
        (c >= 0xFF00 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F300 && c <= 0x1F64F) ||
        (c >= 0x1F900 && c <= 0x1F9FF) || (c >= 0x20000 && c <= 0x3FFFD))
        return 2;
    return 1;
}
inline std::string lower(std::string_view s) {
    std::string o(s);
    for (auto& ch : o) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return o;
}
}  // namespace detail

inline std::string strip_ansi(std::string_view s) {
    std::string o;
    o.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        if (std::size_t n = detail::ansi_len(s, i)) {
            i += n;
            continue;
        }
        o += s[i++];
    }
    return o;
}

// Visible column width (ANSI stripped, UTF-8 decoded, wide CJK counted as 2).
inline std::size_t display_width(std::string_view s) {
    std::size_t w = 0;
    for (std::size_t i = 0; i < s.size();) {
        if (std::size_t n = detail::ansi_len(s, i)) {
            i += n;
            continue;
        }
        auto [cp, len] = detail::decode_utf8(s, i);
        w += detail::cp_width(cp);
        i += len;
    }
    return w;
}

// Truncate to at most w visible columns, appending `ell`. ANSI sequences survive.
inline std::string truncate_visible(std::string_view s, std::size_t w, std::string_view ell) {
    if (display_width(s) <= w) return std::string(s);
    std::size_t ew = display_width(ell);
    std::size_t target = w > ew ? w - ew : 0;
    std::string o;
    std::size_t cur = 0;
    bool saw_ansi = false;
    for (std::size_t i = 0; i < s.size();) {
        if (std::size_t n = detail::ansi_len(s, i)) {
            o.append(s.substr(i, n));
            saw_ansi = true;
            i += n;
            continue;
        }
        auto [cp, len] = detail::decode_utf8(s, i);
        std::size_t cw = detail::cp_width(cp);
        if (cur + cw > target) break;
        o.append(s.substr(i, len));
        cur += cw;
        i += len;
    }
    if (w >= ew) o.append(ell);
    if (saw_ansi) o += "\033[0m";
    return o;
}

inline std::vector<std::string> split_lines(std::string_view s) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (true) {
        std::size_t nl = s.find('\n', start);
        if (nl == std::string_view::npos) {
            out.emplace_back(s.substr(start));
            break;
        }
        out.emplace_back(s.substr(start, nl - start));
        start = nl + 1;
    }
    return out;
}

inline int terminal_width() {
    Config& c = config();
    if (c.width > 0) return c.width;
#if defined(_WIN32)
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info))
        return info.srWindow.Right - info.srWindow.Left + 1;
#else
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) return ws.ws_col;
#endif
    if (const char* e = std::getenv("COLUMNS")) {
        int v = std::atoi(e);
        if (v > 0) return v;
    }
    return 80;
}

inline std::string json_quote(std::string_view s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    o += b;
                } else {
                    o += static_cast<char>(c);
                }
        }
    }
    return o + "\"";
}

// ---------------------------------------------------------------------------------------
// Painting. paint() always embeds SGR codes unless ColorMode::Never; the per-stream
// decision (TTY or not) is made when text is written, so one string works for both
// stdout and stderr.
// ---------------------------------------------------------------------------------------

inline std::string paint(const Style& s, std::string_view text) {
    if (config().color == ColorMode::Never || text.empty()) return std::string(text);
    std::string open = detail::sgr_open(s);
    if (open.empty()) return std::string(text);
    return open + std::string(text) + "\033[0m";
}

inline std::string entity(std::string_view name) { return paint(config().theme.entity, config().sym.entity + std::string(name)); }
inline std::string variable(std::string_view name) { return paint(config().theme.variable, name); }
inline std::string command(std::string_view name) { return paint(config().theme.command, name); }
inline std::string path(std::string_view name) { return paint(config().theme.path, name); }
inline std::string bold(std::string_view t) { return paint(Style{Color::None, Color::None, true}, t); }
inline std::string dim(std::string_view t) { return paint(Style{Color::None, Color::None, false, true}, t); }
inline std::string muted(std::string_view t) { return paint(config().theme.muted, t); }

// ---------------------------------------------------------------------------------------
// Low-level emit: serialised, strips ANSI per stream, keeps the spinner line intact
// ---------------------------------------------------------------------------------------

namespace detail {
struct Shared {
    std::recursive_mutex mu;
    bool spin_visible = false;  // spinner currently drawn on stderr
    std::string spin_text;
    std::size_t frame = 0;
};
inline Shared& shared() {
    static Shared s;
    return s;
}
inline void write_stream(bool to_err, std::string_view text) {
    Config& c = config();
    std::ostream& os = to_err ? *c.err : *c.out;
    bool tty = to_err ? c.err_tty : c.out_tty;
    if (color_enabled(tty)) os << text;
    else os << strip_ansi(text);
}
inline void draw_spinner_locked() {
    Shared& s = shared();
    Config& c = config();
    const auto& fr = c.sym.spinner;
    write_stream(true, s.spin_text + fr[s.frame % fr.size()]);
    c.err->flush();
}
inline void redraw_spinner_locked() {
    *config().err << "\r\033[K";
    draw_spinner_locked();
}
inline void emit(bool to_err, std::string_view text) {
    Shared& s = shared();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    Config& c = config();
    bool redraw = s.spin_visible;
    if (redraw) *c.err << "\r\033[K";
    write_stream(to_err, text);
    if (to_err || c.out_tty) (to_err ? *c.err : *c.out).flush();
    if (redraw) draw_spinner_locked();
}
}  // namespace detail

// ---------------------------------------------------------------------------------------
// Basic output
// ---------------------------------------------------------------------------------------

inline void print(std::string_view s) { detail::emit(false, s); }
inline void println(std::string_view s = {}) { detail::emit(false, std::string(s) + "\n"); }
inline void eprint(std::string_view s) { detail::emit(true, s); }
inline void eprintln(std::string_view s = {}) { detail::emit(true, std::string(s) + "\n"); }

// Raw, already-serialised JSON to stdout.
inline void print_json(std::string_view raw) { println(raw); }

inline std::string header_line(std::string_view title) { return paint(config().theme.header, "=== " + std::string(title)); }

// "=== title" section header. Decoration only: suppressed for --json / --terse.
inline void header(std::string_view title) {
    if (config().format == Format::Human) println(header_line(title));
}

namespace detail {
inline std::string gutter(const Style& st) { return paint(st, " " + config().sym.arrow) + "    "; }
inline std::string boxed(const Style& st, std::string_view label, std::string_view msg) {
    std::string o;
    bool first = true;
    for (const auto& line : split_lines(msg)) {
        o += gutter(st);
        if (first && !label.empty()) o += paint(st, std::string(label) + ": ");
        o += line + "\n";
        first = false;
    }
    return o;
}
}  // namespace detail

inline void warn(std::string_view msg) { detail::emit(true, detail::boxed(config().theme.warning, "Warning", msg)); }

inline void error(std::string_view msg, std::string_view hint = {}) {
    const Theme& t = config().theme;
    std::string o = detail::boxed(t.error, "Error", msg);
    if (!hint.empty())
        for (const auto& line : split_lines(hint)) o += detail::gutter(t.error) + paint(t.muted, line) + "\n";
    detail::emit(true, o);
}

[[noreturn]] inline void die(std::string_view msg, std::string_view hint = {}, int code = 1) {
    error(msg, hint);
    std::exit(code);
}

// ---------------------------------------------------------------------------------------
// Action: "Doing something... done" on stderr, with spinner on a TTY
// ---------------------------------------------------------------------------------------

class Action {
public:
    explicit Action(std::string title) : title_(std::move(title)) {
        Config& c = config();
        auto& sh = detail::shared();
        {
            std::lock_guard<std::recursive_mutex> lk(sh.mu);
            animate_ = c.spinner && c.err_tty && !sh.spin_visible;
            if (animate_) {
                sh.spin_visible = true;
                sh.frame = 0;
                sh.spin_text = prefix();
                detail::draw_spinner_locked();
            } else {
                detail::emit(true, prefix());
            }
        }
#ifndef CLIOUT_NO_THREADS
        if (animate_) thread_ = std::thread([this] { run(); });
#endif
    }
    Action(const Action&) = delete;
    Action& operator=(const Action&) = delete;
    ~Action() {
        if (!finished_) fail();
    }

    // Change the interim status shown after the title while the action runs.
    void update(std::string status) {
        auto& sh = detail::shared();
        std::lock_guard<std::recursive_mutex> lk(sh.mu);
        status_ = std::move(status);
        if (animate_ && !finished_) {
            sh.spin_text = prefix();
            detail::redraw_spinner_locked();
        }
    }
    void done(std::string_view status = "done") { finish(status, config().theme.success); }
    void fail(std::string_view status = "failed") { finish(status, config().theme.error); }

private:
    std::string prefix() const { return title_ + "... " + (status_.empty() ? std::string() : status_ + " "); }

    void run() {
#ifndef CLIOUT_NO_THREADS
        std::unique_lock<std::mutex> lk(cv_mu_);
        while (!cv_.wait_for(lk, std::chrono::milliseconds(80), [this] { return stop_; })) {
            lk.unlock();
            {
                auto& sh = detail::shared();
                std::lock_guard<std::recursive_mutex> g(sh.mu);
                if (sh.spin_visible) {
                    ++sh.frame;
                    detail::redraw_spinner_locked();
                }
            }
            lk.lock();
        }
#endif
    }

    void finish(std::string_view status, const Style& st) {
        if (finished_) return;
        finished_ = true;
#ifndef CLIOUT_NO_THREADS
        {
            std::lock_guard<std::mutex> lk(cv_mu_);
            stop_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
#endif
        auto& sh = detail::shared();
        std::lock_guard<std::recursive_mutex> lk(sh.mu);
        std::string tail = paint(st, status) + "\n";
        if (animate_) {
            sh.spin_visible = false;
            *config().err << "\r\033[K";
            detail::emit(true, title_ + "... " + tail);
        } else {
            detail::emit(true, tail);
        }
    }

    std::string title_;
    std::string status_;
    bool animate_ = false;
    bool finished_ = false;
#ifndef CLIOUT_NO_THREADS
    std::thread thread_;
    std::mutex cv_mu_;
    std::condition_variable cv_;
    bool stop_ = false;
#endif
};

// ---------------------------------------------------------------------------------------
// Table: grep-parseable human output, TSV (--terse) and JSON (--json)
// ---------------------------------------------------------------------------------------

enum class Align { Left, Right };

namespace detail {
inline std::string snake_key(std::string_view h) {
    std::string k;
    bool pending = false;
    for (unsigned char c : h) {
        if (std::isalnum(c)) {
            if (pending && !k.empty()) k += '_';
            pending = false;
            k += static_cast<char>(std::tolower(c));
        } else {
            pending = true;
        }
    }
    return k;
}
inline bool parse_num(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end == s.c_str() + s.size() && std::isfinite(out);
}
// Strict JSON number grammar.
inline bool valid_json_number(const std::string& s) {
    std::size_t i = 0, n = s.size();
    if (i < n && s[i] == '-') ++i;
    if (i >= n) return false;
    if (s[i] == '0') ++i;
    else if (s[i] >= '1' && s[i] <= '9') while (i < n && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
    else return false;
    if (i < n && s[i] == '.') {
        ++i;
        std::size_t d = i;
        while (i < n && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
        if (i == d) return false;
    }
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        if (i < n && (s[i] == '+' || s[i] == '-')) ++i;
        std::size_t d = i;
        while (i < n && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
        if (i == d) return false;
    }
    return i == n;
}
inline std::string tsv_cell(std::string_view s) {
    std::string o = strip_ansi(s);
    for (auto& ch : o)
        if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';
    return o;
}
}  // namespace detail

class Table {
public:
    struct Column {
        std::string header;
        std::string key;  // JSON key; defaults to snake_case of header
        Align align = Align::Left;
        std::size_t max_width = 0;  // 0 = unlimited; longer cells are truncated with an ellipsis
        bool numeric = false;       // emit as a JSON number when the cell is one
    };

    // Define all columns before adding rows.
    Table& col(std::string header, Align align = Align::Left, std::size_t max_width = 0, bool numeric = false) {
        Column c;
        c.key = detail::snake_key(header);
        c.header = std::move(header);
        c.align = align;
        c.max_width = max_width;
        c.numeric = numeric;
        cols_.push_back(std::move(c));
        return *this;
    }
    Table& row(std::vector<std::string> cells) {
        cells.resize(cols_.size());
        rows_.push_back(std::move(cells));
        return *this;
    }
    std::vector<Column>& columns() { return cols_; }
    std::size_t size() const { return rows_.size(); }

    Table& show_header(bool on) { header_ = on; return *this; }  // --no-header
    Table& truncate(bool on) { truncate_ = on; return *this; }   // --no-truncate
    Table& indent(std::size_t n) { indent_ = n; return *this; }

    // --columns a,b,c : keep and reorder. Throws std::invalid_argument on an unknown name.
    Table& select(const std::vector<std::string>& names) {
        std::vector<std::size_t> idx;
        for (const auto& n : names) idx.push_back(find(n));
        std::vector<Column> nc;
        for (auto i : idx) nc.push_back(cols_[i]);
        for (auto& r : rows_) {
            std::vector<std::string> nr;
            for (auto i : idx) nr.push_back(r[i]);
            r = std::move(nr);
        }
        cols_ = std::move(nc);
        return *this;
    }

    // --sort name : numeric when both cells parse as numbers, otherwise lexical.
    Table& sort(const std::string& name, bool descending = false) {
        std::size_t i = find(name);
        std::stable_sort(rows_.begin(), rows_.end(), [&](const auto& a, const auto& b) {
            std::string x = strip_ansi(a[i]), y = strip_ansi(b[i]);
            double dx, dy;
            int cmp;
            if (detail::parse_num(x, dx) && detail::parse_num(y, dy)) cmp = (dx < dy) ? -1 : (dx > dy) ? 1 : 0;
            else cmp = x.compare(y);
            return descending ? cmp > 0 : cmp < 0;
        });
        return *this;
    }

    // Human format. Returns "" for an empty table.
    std::string render_human() const {
        const Config& c = config();
        std::size_t n = cols_.size();
        if (n == 0 || rows_.empty()) return {};

        std::vector<std::size_t> w(n, 0), minw(n, 0);
        for (std::size_t i = 0; i < n; ++i) {
            if (header_) w[i] = display_width(cols_[i].header);
            for (const auto& r : rows_) w[i] = std::max(w[i], display_width(r[i]));
            if (cols_[i].max_width && w[i] > cols_[i].max_width) w[i] = cols_[i].max_width;
            minw[i] = std::min(w[i], std::max<std::size_t>(header_ ? display_width(cols_[i].header) : 0, 6));
        }

        // Only squeeze to the terminal when it is one; piped output keeps every character.
        std::size_t fit = (truncate_ && (c.out_tty || c.width > 0)) ? static_cast<std::size_t>(terminal_width()) : 0;
        std::size_t total = indent_ + 2 * (n - 1);
        for (auto x : w) total += x;
        while (fit && total > fit) {
            std::size_t best = n;
            for (std::size_t i = 0; i < n; ++i)
                if (w[i] > minw[i] && (best == n || w[i] > w[best])) best = i;
            if (best == n) break;
            std::size_t cut = std::min(total - fit, w[best] - minw[best]);
            w[best] -= cut;
            total -= cut;
        }

        auto cell = [&](std::string_view text, std::size_t i) {
            std::string t = truncate_visible(text, w[i], c.sym.ellipsis);
            std::size_t vw = display_width(t);
            std::size_t pad = w[i] > vw ? w[i] - vw : 0;
            if (cols_[i].align == Align::Right) return std::string(pad, ' ') + t;
            return i + 1 == n ? t : t + std::string(pad, ' ');  // no trailing blanks on the last column
        };

        std::string out;
        std::string ind(indent_, ' ');
        if (header_) {
            out += ind;
            for (std::size_t i = 0; i < n; ++i) {
                if (i) out += "  ";
                out += cell(paint(c.theme.table_header, cols_[i].header), i);
            }
            out += "\n" + ind;
            for (std::size_t i = 0; i < n; ++i) {
                if (i) out += "  ";
                std::string r;
                for (std::size_t k = 0; k < w[i]; ++k) r += c.sym.rule;
                out += paint(c.theme.table_rule, r);
            }
            out += "\n";
        }
        for (const auto& r : rows_) {
            out += ind;
            for (std::size_t i = 0; i < n; ++i) {
                if (i) out += "  ";
                out += cell(r[i], i);
            }
            out += "\n";
        }
        return out;
    }

    // --terse : tab separated, no header, no decoration.
    std::string render_terse() const {
        std::string out;
        for (const auto& r : rows_) {
            for (std::size_t i = 0; i < r.size(); ++i) {
                if (i) out += '\t';
                out += detail::tsv_cell(r[i]);
            }
            out += '\n';
        }
        return out;
    }

    // --json : array of objects, two-space indent, keys from Column::key.
    std::string render_json() const {
        if (rows_.empty()) return "[]\n";
        std::string out = "[\n";
        for (std::size_t r = 0; r < rows_.size(); ++r) {
            out += "  {\n";
            for (std::size_t i = 0; i < cols_.size(); ++i) {
                std::string v = strip_ansi(rows_[r][i]);
                std::string val;
                if (cols_[i].numeric && v.empty()) val = "null";
                else if (cols_[i].numeric && detail::valid_json_number(v)) val = v;
                else val = json_quote(v);
                out += "    " + json_quote(cols_[i].key) + ": " + val + (i + 1 < cols_.size() ? ",\n" : "\n");
            }
            out += r + 1 < rows_.size() ? "  },\n" : "  }\n";
        }
        return out + "]\n";
    }

    // Writes to stdout in whichever format is active.
    void print() const {
        switch (config().format) {
            case Format::Json: detail::emit(false, render_json()); break;
            case Format::Terse: detail::emit(false, render_terse()); break;
            default: detail::emit(false, render_human()); break;
        }
    }

private:
    std::size_t find(const std::string& name) const {
        std::string want = detail::lower(name);
        for (std::size_t i = 0; i < cols_.size(); ++i)
            if (detail::lower(cols_[i].header) == want || cols_[i].key == want) return i;
        std::string avail;
        for (const auto& c : cols_) avail += (avail.empty() ? "" : ", ") + c.key;
        throw std::invalid_argument("unknown column '" + name + "' (available: " + avail + ")");
    }

    std::vector<Column> cols_;
    std::vector<std::vector<std::string>> rows_;
    bool header_ = true;
    bool truncate_ = true;
    std::size_t indent_ = 0;
};

// ---------------------------------------------------------------------------------------
// Kv: aligned "Key:   value" block (heroku apps:info style)
// ---------------------------------------------------------------------------------------

class Kv {
public:
    Kv& title(std::string t) { title_ = std::move(t); return *this; }
    Kv& add(std::string key, std::string value) {
        items_.emplace_back(std::move(key), std::move(value));
        return *this;
    }

    std::string render_human() const {
        const Config& c = config();
        std::size_t kw = 0;
        for (const auto& [k, v] : items_) kw = std::max(kw, display_width(k) + 1);
        std::string out;
        if (!title_.empty()) out += header_line(title_) + "\n";
        for (const auto& [k, v] : items_) {
            std::string label = k + ":";
            out += paint(c.theme.key, label) + std::string(kw - display_width(label), ' ') + " ";
            bool first = true;
            for (const auto& line : split_lines(v)) {
                if (!first) out += std::string(kw + 1, ' ');
                out += line + "\n";
                first = false;
            }
        }
        return out;
    }
    std::string render_terse() const {
        std::string out;
        for (const auto& [k, v] : items_) out += detail::tsv_cell(k) + "\t" + detail::tsv_cell(v) + "\n";
        return out;
    }
    std::string render_json() const {
        if (items_.empty()) return "{}\n";
        std::string out = "{\n";
        for (std::size_t i = 0; i < items_.size(); ++i)
            out += "  " + json_quote(detail::snake_key(items_[i].first)) + ": " + json_quote(strip_ansi(items_[i].second)) +
                   (i + 1 < items_.size() ? ",\n" : "\n");
        return out + "}\n";
    }
    void print() const {
        switch (config().format) {
            case Format::Json: detail::emit(false, render_json()); break;
            case Format::Terse: detail::emit(false, render_terse()); break;
            default: detail::emit(false, render_human()); break;
        }
    }

private:
    std::string title_;
    std::vector<std::pair<std::string, std::string>> items_;
};

// ---------------------------------------------------------------------------------------
// Command listing for help output: "  topic:command   description"
// Descriptions per the guide: lowercase first letter, no trailing period, <= 80 columns.
// ---------------------------------------------------------------------------------------

inline void commands(const std::vector<std::pair<std::string, std::string>>& items, std::size_t indent = 2) {
    std::size_t w = 0;
    for (const auto& [name, desc] : items) w = std::max(w, display_width(name));
    std::string out;
    for (const auto& [name, desc] : items)
        out += std::string(indent, ' ') + command(name) + std::string(w - display_width(name), ' ') + "  " + desc + "\n";
    detail::emit(false, out);
}

// ---------------------------------------------------------------------------------------
// Prompts (stderr for the question, stdin for the answer). Both return nullopt when stdin
// is not a TTY or hits EOF, so scripts never hang: callers should then require a flag.
// ---------------------------------------------------------------------------------------

inline std::optional<bool> confirm(std::string_view question, bool default_yes = false) {
    Config& c = config();
    if (!c.in_tty) return std::nullopt;
    while (true) {
        eprint(paint(c.theme.command, "?") + " " + std::string(question) + (default_yes ? " (Y/n) " : " (y/N) "));
        std::string line;
        if (!std::getline(*c.in, line)) return std::nullopt;
        line = detail::lower(line);
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
        if (line.empty()) return default_yes;
        if (line == "y" || line == "yes") return true;
        if (line == "n" || line == "no") return false;
    }
}

inline std::optional<std::size_t> choose(std::string_view question, const std::vector<std::string>& options) {
    Config& c = config();
    if (!c.in_tty || options.empty()) return std::nullopt;
    std::string menu = paint(c.theme.command, "?") + " " + std::string(question) + "\n";
    for (std::size_t i = 0; i < options.size(); ++i) menu += "  " + std::to_string(i + 1) + ") " + options[i] + "\n";
    eprint(menu);
    while (true) {
        eprint("  choice [1-" + std::to_string(options.size()) + "]: ");
        std::string line;
        if (!std::getline(*c.in, line)) return std::nullopt;
        char* end = nullptr;
        long v = std::strtol(line.c_str(), &end, 10);
        if (end != line.c_str() && v >= 1 && static_cast<std::size_t>(v) <= options.size()) return static_cast<std::size_t>(v - 1);
    }
}

// ---------------------------------------------------------------------------------------
// Global flags: removes --no-color, --color, --json, --terse, --ascii, --unicode from argv
// (stops at "--").
// ---------------------------------------------------------------------------------------

inline void consume_global_flags(int& argc, char** argv) {
    Config& c = config();
    int w = 1;
    bool literal = false;
    for (int r = 1; r < argc; ++r) {
        std::string_view a = argv[r];
        if (!literal) {
            if (a == "--") literal = true;
            else if (a == "--no-color") { c.color = ColorMode::Never; continue; }
            else if (a == "--color") { c.color = ColorMode::Always; continue; }
            else if (a == "--json") { c.format = Format::Json; continue; }
            else if (a == "--terse") { c.format = Format::Terse; continue; }
            else if (a == "--ascii") { set_unicode(false); continue; }
            else if (a == "--unicode") { set_unicode(true); continue; }
        }
        argv[w++] = argv[r];
    }
    argc = w;
    argv[argc] = nullptr;
}

}  // namespace cliout
