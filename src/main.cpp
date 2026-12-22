// Visual Timer - a tiny native Win32/GDI+ visual countdown timer designed to
// make elapsed and remaining time *visible* (helpful for ADHD "time blindness").
// Single static executable, no installer, no external runtime dependencies.

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using std::max;
using std::min;
#include <gdiplus.h>
using namespace Gdiplus;

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

// ---------------------------------------------------------------- constants
static const wchar_t* kClass = L"VisualTimerWnd";
static const wchar_t* kTitle = L"Visual Timer";
static const UINT_PTR kTimerId = 1;   // 10 Hz UI/clock tick
static const UINT_PTR kRepeatId = 2;  // auto-repeat for the custom -/+ buttons
static const UINT WM_TRAY = WM_APP + 1;
// Normal window: caption + close + resizable border, no minimize/maximize buttons.
static const DWORD kNormalStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;
static const int kFocusMin = 140;
static const int kFocusMax = 420;
static const int kFocusDefault = 240;  // round clock diameter at 96 DPI
static const int kFocusPad = 12;       // transparent drop-shadow margin at 96 DPI
static const double kPi = 3.14159265358979323846;

enum Id {
    ID_START = 1, ID_RESET, ID_TOP, ID_THEME, ID_SOUND, ID_NOTIFY, ID_NUDGE, ID_SCALE, ID_COLOR,
    ID_CUST_DEC, ID_CUST, ID_CUST_INC,
    ID_PRESET0 = 100,
    // tray / focus context menu commands
    CMD_SHOW = 200, CMD_QUIT,
    CMD_SIZE_S, CMD_SIZE_M, CMD_SIZE_L,
    CMD_ALPHA_100, CMD_ALPHA_85, CMD_ALPHA_70
};

static const int kPresets[] = {5, 10, 15, 25, 30, 45, 60};
static const int kPresetCount = 7;
static const int kNudges[] = {0, 5, 10, 15, 30};
static const int kNudgeCount = 5;
static const Color kAccents[] = {Color(255, 239, 68, 68),  Color(255, 249, 115, 22),
                                 Color(255, 59, 130, 246), Color(255, 34, 197, 94),
                                 Color(255, 168, 85, 247), Color(255, 236, 72, 153)};
static const int kAccentCount = 6;

// -------------------------------------------------------------------- state
struct State {
    // timer
    int totalSec = 25 * 60;
    bool running = false, started = false;
    ULONGLONG startTick = 0;
    double accumMs = 0;
    bool w5 = false, w1 = false, done = false;
    double nextOver = 0;
    long nudgeCount = 0;
    // settings
    bool topmost = true, dark = true, sound = true, notify = true, prop = false;
    int nudgeIdx = 0, colorIdx = 0;
    int custom = 50;             // custom preset, 1..60 minutes
    bool useCustom = false;      // distinguishes custom highlight when custom == a preset
    int focusSize = kFocusDefault;
    int focusAlpha = 255;        // 140..255 opacity in focus mode
    bool hasFocusPos = false;
    int focusX = 0, focusY = 0;  // remembered screen position of the floating clock
    // ui
    bool dragging = false;       // dragging the dial to set the time
    bool focus = false;          // borderless "clock only" mode while the timer runs
    bool mouseIn = false;        // cursor currently over the visible clock/window
    int hover = 0;               // id of hovered button
    int repeatId = 0;            // custom -/+ button being held
    long lastShownSec = -999999;
    int lastTrayKey = -999999;   // quantized state for dynamic tray icon updates
} S;

static HWND g_hwnd;
static HICON g_icon, g_iconSmall;
static HICON g_trayIcon;          // dynamically rendered tray icon (owned & freed)
static NOTIFYICONDATAW g_nid;
static ULONG_PTR g_gdipToken;
static std::wstring g_ini;
static RECT g_savedRect;          // normal window rect saved while in focus mode
static double g_dpi = 1.0;        // current monitor DPI scale (1.0 = 96 DPI)
static UINT g_msgTaskbarCreated;
static ULONGLONG g_lastDeactivate = 0;  // detects if window was foreground before tray click
static std::vector<uint8_t> g_snd[4];   // in-memory PCM chimes (no audio files on disk)

// ------------------------------------------------------------------ helpers
static int dpx(int v) { return max(1, (int)std::lround(v * g_dpi)); }

static double elapsedSec() {
    double ms = S.accumMs + (S.running ? (double)(GetTickCount64() - S.startTick) : 0.0);
    return ms / 1000.0;
}
static double remainingSec() { return S.totalSec - elapsedSec(); }

static std::wstring fmt(long sec, bool plus = false) {
    if (sec < 0) sec = 0;
    wchar_t b[32];
    long h = sec / 3600, m = (sec / 60) % 60, s = sec % 60;
    if (h > 0)
        swprintf(b, 32, L"%s%ld:%02ld:%02ld", plus ? L"+" : L"", h, m, s);
    else
        swprintf(b, 32, L"%s%02ld:%02ld", plus ? L"+" : L"", m, s);
    return b;
}
static std::wstring minutesText(long sec) {
    wchar_t b[32];
    swprintf(b, 32, L"%ld min", sec / 60);
    return b;
}

// ------------------------------------------------------------------- sounds
// Synthesizes gentle sine+harmonic chimes into in-memory WAV buffers at startup.
// Using PlaySoundW(SND_MEMORY | SND_ASYNC) avoids harsh BIOS-style square waves,
// lets higher-priority alarms preempt lower ones, and stops immediately on pause/mute.
struct Tone {
    double freq;   // Hz (0 = silence)
    int ms;        // duration in ms
    double amp;    // 0..1 peak amplitude
};

static std::vector<uint8_t> buildWav(const std::vector<Tone>& tones) {
    const uint32_t rate = 22050;
    size_t totalSamples = 0;
    for (auto& t : tones) totalSamples += (size_t)(rate * t.ms / 1000);
    uint32_t dataBytes = (uint32_t)(totalSamples * sizeof(int16_t));
    std::vector<uint8_t> wav(44 + dataBytes, 0);

    auto w32 = [&](size_t off, uint32_t v) { std::memcpy(&wav[off], &v, 4); };
    auto w16 = [&](size_t off, uint16_t v) { std::memcpy(&wav[off], &v, 2); };
    std::memcpy(&wav[0], "RIFF", 4);
    w32(4, 36 + dataBytes);
    std::memcpy(&wav[8], "WAVEfmt ", 8);
    w32(16, 16);        // PCM chunk size
    w16(20, 1);         // PCM format
    w16(22, 1);         // mono
    w32(24, rate);
    w32(28, rate * 2);  // byte rate
    w16(32, 2);         // block align
    w16(34, 16);        // bits per sample
    std::memcpy(&wav[36], "data", 4);
    w32(40, dataBytes);

    int16_t* out = reinterpret_cast<int16_t*>(&wav[44]);
    size_t idx = 0;
    for (auto& t : tones) {
        size_t n = (size_t)(rate * t.ms / 1000);
        double dur = n / (double)rate;
        double attack = min(0.010, dur * 0.15);
        double decayTau = max(0.08, dur * 0.45);
        for (size_t i = 0; i < n; i++) {
            double s = 0.0;
            if (t.freq > 0.0) {
                double sec = i / (double)rate;
                double env = (sec < attack ? (sec / attack) : std::exp(-(sec - attack) / decayTau));
                // gentle tail fade to avoid clicks
                double left = dur - sec;
                if (left < 0.012) env *= max(0.0, left / 0.012);
                double w = 2.0 * kPi * t.freq * sec;
                s = (0.78 * std::sin(w) + 0.22 * std::sin(2.0 * w)) * env * t.amp;
            }
            out[idx++] = (int16_t)std::clamp(std::lround(s * 30000.0), -32767L, 32767L);
        }
    }
    return wav;
}

static void initSounds() {
    // 0: gentle check-in / sound test (G5 -> B5)
    g_snd[0] = buildWav({{784.0, 140, 0.35}, {987.77, 240, 0.38}});
    // 1: heads-up warning at 5m / 1m left (warm double A5)
    g_snd[1] = buildWav({{880.0, 170, 0.42}, {0.0, 70, 0.0}, {880.0, 240, 0.42}});
    // 2: time's up! (clear, pleasant 3-repeat triad chime)
    std::vector<Tone> alarm;
    for (int i = 0; i < 3; i++) {
        alarm.push_back({587.33, 140, 0.48});   // D5
        alarm.push_back({880.00, 140, 0.52});   // A5
        alarm.push_back({1174.66, 360, 0.55});  // D6
        if (i < 2) alarm.push_back({0.0, 260, 0.0});
    }
    g_snd[2] = buildWav(alarm);
    // 3: overtime nudge (soft descending E5 -> C5)
    g_snd[3] = buildWav({{659.25, 190, 0.38}, {523.25, 320, 0.38}});
}

static void stopSound() { PlaySoundW(nullptr, nullptr, 0); }
static void playSound(int kind) {
    if (!S.sound || kind < 0 || kind > 3 || g_snd[kind].empty()) return;
    PlaySoundW(reinterpret_cast<LPCWSTR>(g_snd[kind].data()), nullptr,
               SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

// ------------------------------------------------------------ notifications
static void addTrayIcon() { Shell_NotifyIconW(NIM_ADD, &g_nid); }
static void balloon(const std::wstring& title, const std::wstring& text) {
    if (!S.notify) return;
    NOTIFYICONDATAW n = g_nid;
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON | NIIF_NOSOUND;
    n.hBalloonIcon = g_icon;
    wcsncpy(n.szInfoTitle, title.c_str(), 63);
    n.szInfoTitle[63] = 0;
    wcsncpy(n.szInfo, text.c_str(), 255);
    n.szInfo[255] = 0;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

// Forward declarations for UI/rendering helpers needed by timer/window actions
static void redraw();
static void renderFocus(const POINT* movePos = nullptr);
static void saveSettings();

// Make the window visible again (without stealing keyboard focus) and flash it.
static void bringToFrontNoFocus() {
    if (!IsWindowVisible(g_hwnd) || IsIconic(g_hwnd)) ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    if (S.focus) renderFocus();
    SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (!S.topmost)
        SetWindowPos(g_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    FLASHWINFO f = {sizeof(f), g_hwnd, FLASHW_ALL | FLASHW_TIMERNOFG, 6, 0};
    FlashWindowEx(&f);
}

// ------------------------------------------------------------- timer logic
// Re-derive which alerts have already fired (after start/adjust) so changing
// the time never triggers a burst of stale notifications.
static void resync() {
    double el = elapsedSec(), rem = S.totalSec - el;
    S.w5 = rem <= 300;
    S.w1 = rem <= 60;
    S.done = rem <= 0;
    S.nextOver = S.done ? el + 120.0 : 0.0;
    int n = kNudges[S.nudgeIdx];
    S.nudgeCount = n ? (long)(el / (n * 60.0)) : 0;
}
static void startPause() {
    if (S.running) {
        S.accumMs += (double)(GetTickCount64() - S.startTick);
        S.running = false;
        stopSound();
    } else {
        S.startTick = GetTickCount64();
        S.running = true;
        S.started = true;
        resync();
    }
}
static void resetTimer() {
    S.running = false;
    S.started = false;
    S.accumMs = 0;
    stopSound();
    resync();
}
static void adjust(int deltaSec) {
    // While an active timer hasn't reached overtime yet, don't shorten it below
    // elapsed time so scrolling down doesn't unexpectedly flip into overtime.
    int minSec = 60;
    if (S.started && !S.done) {
        int minMin = max(1, (int)std::floor(elapsedSec() / 60.0) + 1);
        minSec = minMin * 60;
    }
    S.totalSec = std::clamp(S.totalSec + deltaSec, minSec, 180 * 60);
    S.useCustom = false;
    resync();
}
static void setTotalAndStart(int minutes, bool fromCustom = false) {
    resetTimer();
    S.totalSec = minutes * 60;
    S.useCustom = fromCustom;
    startPause();
}
static void adjustCustom(int delta) {
    S.custom = std::clamp(S.custom + delta, 1, 60);
    if (!S.started) {  // preview the custom value on the dial while idle
        S.totalSec = S.custom * 60;
        S.useCustom = true;
        resync();
    }
}

static void tick() {
    if (!S.running) return;
    double el = elapsedSec(), rem = S.totalSec - el;

    if (!S.done) {
        bool warned = false;
        if (rem <= 0) {
            S.done = true;
            S.w1 = S.w5 = true;
            S.nextOver = el + 120.0;
            playSound(2);
            bringToFrontNoFocus();
            balloon(L"Time's up!", L"You planned " + minutesText(S.totalSec) +
                                       L". Wrap up, or choose to keep going on purpose.");
        } else if (!S.w5 && rem <= 300 && S.totalSec > 300) {
            S.w5 = true;
            warned = true;
            playSound(1);
            balloon(L"5 minutes left", L"Start winding down - finish the current step.");
        } else if (!S.w1 && rem <= 60 && S.totalSec > 120) {
            S.w1 = true;
            warned = true;
            playSound(1);
            balloon(L"1 minute left", L"Save your work and prepare to switch.");
        }
        int n = kNudges[S.nudgeIdx];
        if (!S.done && n) {
            long c = (long)(el / (n * 60.0));
            if (c > S.nudgeCount) {
                S.nudgeCount = c;
                // Avoid clobbering a 5m/1m heads-up or firing right before zero
                if (!warned && rem > 30.0) {
                    playSound(0);
                    balloon(L"Time check-in",
                            minutesText((long)(c * n * 60)) + L" elapsed, " +
                                minutesText((long)std::ceil(rem / 60.0) * 60) + L" left.");
                }
            }
        }
    } else if (el >= S.nextOver) {
        S.nextOver = el + 120.0;  // jump past elapsed so wake-from-sleep never spams toasts
        playSound(3);
        balloon(L"Overtime", L"You're " + fmt((long)(-rem)) + L" past your planned time.");
    }
}

// ----------------------------------------------------------------- UI model
struct Btn {
    RectF r;
    int id;
    std::wstring label;
    bool on;      // highlighted (toggle on / selected preset)
    bool swatch;  // draws the accent colour dot next to the label
};
struct Ui {
    float u;  // layout scale factor
    RectF digits, status, hint;
    float cx, cy, R;  // dial centre + radius
    std::vector<Btn> b;
} U;

static void buildUi(int W, int H) {
    U.b.clear();
    if (S.focus) {
        float pad = (float)dpx(kFocusPad);
        float side = max(60.f, min((float)W, (float)H) - 2.f * pad);
        float fu = side / 300.f;
        U.u = fu;
        U.cx = W / 2.f;
        U.cy = H / 2.f;
        U.R = side / 2.f - 2.f * fu;
        U.digits = RectF(U.cx - U.R, U.cy - 54 * fu, 2 * U.R, 62 * fu);
        U.status = RectF(U.cx - U.R, U.cy + 6 * fu, 2 * U.R, 20 * fu);
        U.hint = RectF(0, 0, 0, 0);
        if (S.mouseIn)
            U.b.push_back({RectF(U.cx - 60 * fu, U.cy + 34 * fu, 120 * fu, 38 * fu), ID_START, L"PAUSE", false, false});
        return;
    }
    float u = min(W / 400.f, H / 660.f);
    U.u = u;

    // presets + custom (custom block = 2 preset widths)
    float m = 16 * u, gap = 6 * u, rowY = 12 * u, rowH = 30 * u;
    float bw = (W - 2 * m - 8 * gap) / 9.f;
    bool presetMatched = false;
    for (int i = 0; i < kPresetCount; i++) {
        bool on = !S.useCustom && (S.totalSec == kPresets[i] * 60);
        if (on) presetMatched = true;
        wchar_t t[8];
        swprintf(t, 8, L"%d", kPresets[i]);
        U.b.push_back({RectF(m + i * (bw + gap), rowY, bw, rowH), ID_PRESET0 + i, t, on, false});
    }
    float c0 = m + kPresetCount * (bw + gap), cw = W - m - c0, sb = cw * 0.27f, ig = 2 * u;
    wchar_t ct[8];
    swprintf(ct, 8, L"%d", S.custom);
    bool customOn = (S.totalSec == S.custom * 60) && (S.useCustom || !presetMatched);
    U.b.push_back({RectF(c0, rowY, sb, rowH), ID_CUST_DEC, L"\u2212", false, false});
    U.b.push_back({RectF(c0 + sb + ig, rowY, cw - 2 * (sb + ig), rowH), ID_CUST, ct, customOn, false});
    U.b.push_back({RectF(c0 + cw - sb, rowY, sb, rowH), ID_CUST_INC, L"+", false, false});

    U.digits = RectF(0, 46 * u, (float)W, 84 * u);
    U.status = RectF(0, 130 * u, (float)W, 22 * u);

    // bottom block
    float hintY = H - 22 * u;
    U.hint = RectF(0, hintY, (float)W, 18 * u);
    float row2 = hintY - 6 * u - 28 * u;
    float row1 = row2 - 6 * u - 28 * u;
    float ctl = row1 - 12 * u - 48 * u;
    float bwc = 140 * u, cg = 12 * u;
    float x0 = (W - (2 * bwc + cg)) / 2;
    U.b.push_back({RectF(x0, ctl, bwc, 48 * u), ID_START,
                   S.running ? L"PAUSE" : (S.started ? L"RESUME" : L"START"), false, false});
    U.b.push_back({RectF(x0 + bwc + cg, ctl, bwc, 48 * u), ID_RESET, L"RESET", false, false});

    float tw = (W - 2 * m - 3 * gap) / 4.f;
    U.b.push_back({RectF(m, row1, tw, 28 * u), ID_TOP, L"On top", S.topmost, false});
    U.b.push_back({RectF(m + (tw + gap), row1, tw, 28 * u), ID_THEME,
                   S.dark ? L"Theme: Dark" : L"Theme: Light", false, false});
    U.b.push_back({RectF(m + 2 * (tw + gap), row1, tw, 28 * u), ID_SOUND, L"Sound", S.sound, false});
    U.b.push_back({RectF(m + 3 * (tw + gap), row1, tw, 28 * u), ID_NOTIFY, L"Notify", S.notify, false});
    float t3 = (W - 2 * m - 2 * gap) / 3.f;
    wchar_t nl[32];
    if (kNudges[S.nudgeIdx]) swprintf(nl, 32, L"Check-in: %dm", kNudges[S.nudgeIdx]);
    else swprintf(nl, 32, L"Check-in: off");
    U.b.push_back({RectF(m, row2, t3, 28 * u), ID_NUDGE, nl, kNudges[S.nudgeIdx] != 0, false});
    U.b.push_back({RectF(m + (t3 + gap), row2, t3, 28 * u), ID_SCALE,
                   S.prop ? L"Dial: fit" : L"Dial: 60 min", S.prop, false});
    U.b.push_back({RectF(m + 2 * (t3 + gap), row2, t3, 28 * u), ID_COLOR, L"Color", false, true});

    // dial fills the space between the status line and the controls
    float top = 156 * u, bottom = ctl - 8 * u;
    float D = min(W - 40 * u, bottom - top);
    U.cx = W / 2.f;
    U.cy = top + (bottom - top) / 2;
    U.R = max(10.f, D / 2 - 22 * u);
}

static void syncUi(HWND h) {
    RECT rc;
    GetClientRect(h, &rc);
    if (rc.right > 0 && rc.bottom > 0) buildUi(rc.right, rc.bottom);
}

static int hitTest(float x, float y) {
    for (auto& b : U.b)
        if (b.r.Contains(x, y)) return b.id;
    return 0;
}

// ------------------------------------------------------------------ palette
struct Pal {
    Color bg, panel, hover, text, sub, face, tick, major;
};
static Pal palette() {
    if (S.dark)
        return {Color(255, 24, 24, 27),    Color(255, 42, 42, 48),    Color(255, 60, 60, 68),
                Color(255, 245, 245, 247), Color(255, 150, 150, 160), Color(255, 38, 38, 43),
                Color(255, 85, 85, 92),    Color(255, 150, 150, 158)};
    return {Color(255, 244, 244, 246), Color(255, 226, 226, 232), Color(255, 210, 210, 220),
            Color(255, 28, 28, 32),    Color(255, 105, 105, 115), Color(255, 255, 255, 255),
            Color(255, 170, 170, 178), Color(255, 80, 80, 88)};
}
static Color darker(Color c, int d) {
    return Color(255, max(0, c.GetR() - d), max(0, c.GetG() - d), max(0, c.GetB() - d));
}

static void roundRect(GraphicsPath& p, RectF r, float rad) {
    rad = min(rad, min(r.Width, r.Height) * 0.5f);
    if (rad <= 0.5f) {
        p.AddRectangle(r);
        return;
    }
    float d = rad * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}

static void text(Graphics& g, const std::wstring& s, const wchar_t* fam, float px, bool bold,
                 Color c, RectF r) {
    FontFamily ff(fam);
    Font f(&ff, max(6.f, px), bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    SolidBrush br(c);
    g.DrawString(s.c_str(), -1, &f, r, &sf, &br);
}

static void drawButton(Graphics& g, const Btn& b, const Pal& p, Color accent) {
    float u = U.u;
    GraphicsPath path;
    roundRect(path, b.r, 8 * u);
    bool big = b.id == ID_START;
    bool toggle = b.id >= ID_TOP && b.id <= ID_COLOR && b.id != ID_THEME;
    Color fill = p.panel, fg = p.text;
    if (b.id == ID_START) {
        fill = S.running ? Color(255, 245, 158, 11) : Color(255, 34, 197, 94);
        fg = Color(255, 255, 255, 255);
        if (S.hover == b.id) fill = darker(fill, 18);
    } else if (b.on) {
        fill = accent;
        fg = Color(255, 255, 255, 255);
        if (S.hover == b.id) fill = darker(accent, 20);
    } else {
        fg = toggle ? p.sub : p.text;
        if (S.hover == b.id) fill = p.hover;
    }
    SolidBrush fb(fill);
    g.FillPath(&fb, &path);
    if (b.id == ID_CUST && !b.on) {  // outline marks the editable custom value
        Pen op(accent, max(1.f, 1.5f * u));
        g.DrawPath(&op, &path);
    }
    float px = big ? 17.f : (b.id == ID_CUST_DEC || b.id == ID_CUST_INC) ? 16.f :
               (b.id >= ID_TOP && b.id <= ID_COLOR) ? 11.8f : 12.5f;
    bool bold = big || b.id == ID_RESET || b.id == ID_CUST;
    RectF tr = b.r;
    if (b.swatch) {
        // Keep the accent dot anchored cleanly beside the centered label at any width
        FontFamily ff(L"Segoe UI");
        Font f(&ff, max(6.f, px * u), FontStyleRegular, UnitPixel);
        RectF meas;
        g.MeasureString(b.label.c_str(), -1, &f, PointF(0, 0), &meas);
        float d = 12 * u, gap = 6 * u;
        float totalW = d + gap + meas.Width;
        float startX = b.r.X + (b.r.Width - totalW) * 0.5f;
        SolidBrush sw(accent);
        g.FillEllipse(&sw, startX, b.r.Y + (b.r.Height - d) * 0.5f, d, d);
        tr = RectF(startX + d + gap, b.r.Y, meas.Width + 4 * u, b.r.Height);
    }
    text(g, b.label, L"Segoe UI", px * u, bold, fg, tr);
}

static void drawScene(Graphics& g, int W, int H) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    Pal p = palette();
    Color accent = kAccents[S.colorIdx];
    Color amber(255, 245, 158, 11);

    if (S.focus) {
        g.Clear(Color(0, 0, 0, 0));  // transparent outside the circle
    } else {
        g.Clear(p.bg);
        Pen borderPen(p.panel, 1.f);
        g.DrawLine(&borderPen, 0, 0, W, 0);
    }
    buildUi(W, H);
    float u = U.u;

    double el = elapsedSec(), rem = S.totalSec - el;
    bool over = S.started && rem <= 0;
    bool autoFit = S.prop || (S.totalSec > 3600);  // auto-scale >60m so dial always moves

    float cx = U.cx, cy = U.cy, R = U.R;

    // Soft layered drop shadow behind the floating round clock
    if (S.focus) {
        float shOff = 2.5f * u;
        for (int i = 4; i >= 1; i--) {
            float ex = i * 2.2f * u;
            BYTE a = (BYTE)(S.dark ? (22 - i * 4) : (26 - i * 5));
            SolidBrush sh(Color(a, 0, 0, 0));
            g.FillEllipse(&sh, cx - R - ex, cy - R - ex + shOff, 2 * (R + ex), 2 * (R + ex));
        }
    }

    // --- dial: remaining time is a coloured wedge from 0 clockwise to N (shrinks back to 0)
    SolidBrush face(p.face);
    g.FillEllipse(&face, cx - R, cy - R, 2 * R, 2 * R);
    float scale = autoFit ? (float)S.totalSec : 3600.f;
    float wr = R - 16 * u;
    if (!over) {
        double frac = std::clamp(rem / scale, 0.0, 1.0);
        if (frac > 0) {
            SolidBrush wb(accent);
            if (frac >= 0.9999) g.FillEllipse(&wb, cx - wr, cy - wr, 2 * wr, 2 * wr);
            else g.FillPie(&wb, cx - wr, cy - wr, 2 * wr, 2 * wr, -90.f, (REAL)(360.0 * frac));
        }
    } else {  // overtime: amber wedge grows clockwise
        double ot = -rem;
        double frac = std::fmod(ot, (double)scale) / scale;
        SolidBrush wb(amber);
        if (ot > 0.5) g.FillPie(&wb, cx - wr, cy - wr, 2 * wr, 2 * wr, -90.f, (REAL)max(2.0, 360.0 * frac));
    }

    // ticks + minute labels
    Pen minor(p.tick, max(1.f, 1.2f * u)), major(p.major, max(2.f, 2.4f * u));
    for (int i = 0; i < 60; i++) {
        bool mj = i % 5 == 0;
        double a = (i * 6 - 90) * kPi / 180.0;
        float r1 = R - 2 * u, r2 = R - (mj ? 14 : 8) * u;
        g.DrawLine(mj ? &major : &minor, cx + (float)cos(a) * r1, cy + (float)sin(a) * r1,
                   cx + (float)cos(a) * r2, cy + (float)sin(a) * r2);
        if (mj && !autoFit && !S.focus) {
            float lr = R + 13 * u;
            wchar_t t[8];
            swprintf(t, 8, L"%d", i);
            text(g, t, L"Segoe UI", 13 * u, true, p.sub,
                 RectF(cx + (float)cos(a) * lr - 16 * u, cy + (float)sin(a) * lr - 10 * u, 32 * u, 20 * u));
        }
    }
    SolidBrush knob(p.bg);
    g.FillEllipse(&knob, cx - 7 * u, cy - 7 * u, 14 * u, 14 * u);

    if (S.focus) {
        Color rimC = over ? amber : (S.dark ? Color(255, 68, 68, 78) : Color(255, 198, 198, 208));
        Pen rim(rimC, max(1.5f, (over ? 3.f : 2.f) * u));
        g.DrawEllipse(&rim, cx - R, cy - R, 2 * R, 2 * R);
    }

    // --- digits + status
    if (!S.focus || S.mouseIn) {
        if (S.focus) {
            SolidBrush veil(Color(205, p.bg.GetR(), p.bg.GetG(), p.bg.GetB()));
            g.FillEllipse(&veil, cx - R, cy - R, 2 * R, 2 * R);
        }
        std::wstring big = over ? fmt((long)(-rem), true) : fmt((long)std::ceil(rem));
        text(g, big, L"Consolas", (S.focus ? 48 : 76) * u, true, over ? amber : p.text, U.digits);
        std::wstring st;
        Color stc = p.sub;
        if (!S.started) st = L"Ready: pick a time or drag the dial";
        else if (over) { st = L"OVERTIME \u00B7 planned " + fmt(S.totalSec); stc = amber; }
        else st = std::wstring(S.running ? L"Elapsed " : L"Paused \u00B7 elapsed ") + fmt((long)el) + L" of " + fmt(S.totalSec);
        text(g, st, L"Segoe UI", (S.focus ? 11.5f : 13.5f) * u, false, stc, U.status);
    } else if (over) {
        // Overtime in Focus Mode (not hovering): show a compact badge so the growing
        // amber wedge remains clearly visible around it.
        float pw = 128 * u, ph = 42 * u;
        RectF pr(cx - pw / 2, cy - ph / 2, pw, ph);
        GraphicsPath pill;
        roundRect(pill, pr, ph / 2);
        SolidBrush pb(Color(228, p.bg.GetR(), p.bg.GetG(), p.bg.GetB()));
        Pen pp(amber, max(1.5f, 2.f * u));
        g.FillPath(&pb, &pill);
        g.DrawPath(&pp, &pill);
        text(g, fmt((long)(-rem), true), L"Consolas", 26 * u, true, amber, pr);
    }

    // --- buttons
    for (auto& b : U.b) drawButton(g, b, p, accent);
    if (!S.focus)
        text(g, L"Space start/pause \u00B7 R reset \u00B7 \u2191\u2193 \u00B11 min \u00B7 wheel/drag dial",
             L"Segoe UI", 11 * u, false, p.tick, U.hint);
}

// Renders the Focus Mode per-pixel alpha layered window via UpdateLayeredWindow.
static void renderFocus(const POINT* movePos) {
    if (!S.focus || !g_hwnd) return;
    int W = dpx(S.focusSize) + 2 * dpx(kFocusPad);
    int H = W;

    HDC sdc = GetDC(nullptr);
    HDC mdc = CreateCompatibleDC(sdc);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = W;
    bmi.bmiHeader.biHeight = -H;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(sdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp && bits) {
        std::memset(bits, 0, (size_t)W * H * 4);
        HGDIOBJ old = SelectObject(mdc, bmp);
        {
            // PixelFormat32bppPARGB writes premultiplied BGRA directly into `bits`
            Bitmap gbmp(W, H, W * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(bits));
            Graphics g(&gbmp);
            drawScene(g, W, H);
            g.Flush();
        }
        BLENDFUNCTION bf = {AC_SRC_OVER, 0, (BYTE)std::clamp(S.focusAlpha, 100, 255), AC_SRC_ALPHA};
        POINT src = {0, 0};
        SIZE sz = {W, H};
        POINT dst;
        if (movePos) {
            dst = *movePos;
            UpdateLayeredWindow(g_hwnd, sdc, &dst, &sz, mdc, &src, 0, &bf, ULW_ALPHA);
        } else {
            UpdateLayeredWindow(g_hwnd, sdc, nullptr, &sz, mdc, &src, 0, &bf, ULW_ALPHA);
        }
        SelectObject(mdc, old);
        DeleteObject(bmp);
    }
    DeleteDC(mdc);
    ReleaseDC(nullptr, sdc);
}

static void redraw() {
    if (!g_hwnd) return;
    if (S.focus) renderFocus();
    else InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ------------------------------------------------------------ window state
static COLORREF toRef(Color c) { return RGB(c.GetR(), c.GetG(), c.GetB()); }

// Dark title bar + caption/border colours that match the app theme (instead of
// the system accent colour). Attributes unsupported on older builds are ignored.
static void applyTheme() {
    Pal p = palette();
    BOOL dark = S.dark;
    DwmSetWindowAttribute(g_hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    COLORREF cap = toRef(p.bg), txt = toRef(p.text), brd = toRef(p.panel);
    DwmSetWindowAttribute(g_hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &cap, sizeof(cap));
    DwmSetWindowAttribute(g_hwnd, 36 /*DWMWA_TEXT_COLOR*/, &txt, sizeof(txt));
    DwmSetWindowAttribute(g_hwnd, 34 /*DWMWA_BORDER_COLOR*/, &brd, sizeof(brd));
    int corner = S.focus ? 1 /*DWMWCP_DONOTROUND*/ : 2 /*DWMWCP_ROUND*/;
    DwmSetWindowAttribute(g_hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
    redraw();
}
static void applyTopmost() {
    SetWindowPos(g_hwnd, S.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// --------------------------------------------------------------- icon + tray
// Renders a mini live clock icon for the system tray showing remaining/overtime wedge.
static HICON makeClockIcon(int sz, bool over, double frac, Color accent) {
    Bitmap bmp(sz, sz, PixelFormat32bppARGB);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.Clear(Color(0, 0, 0, 0));
    SolidBrush rim(Color(255, 52, 52, 62)), face(Color(255, 246, 246, 248));
    g.FillEllipse(&rim, 0.f, 0.f, (REAL)(sz - 1), (REAL)(sz - 1));
    float m = max(1.f, sz * 0.08f);
    g.FillEllipse(&face, m, m, (REAL)(sz - 1) - 2 * m, (REAL)(sz - 1) - 2 * m);
    float w = (sz - 1) * 0.72f, o = ((sz - 1) - w) * 0.5f;
    Color wc = over ? Color(255, 245, 158, 11) : accent;
    SolidBrush wb(wc);
    if (frac >= 0.999) g.FillEllipse(&wb, o, o, w, w);
    else if (frac > 0.01) g.FillPie(&wb, o, o, w, w, -90.f, (REAL)(360.0 * frac));
    HICON h = nullptr;
    bmp.GetHICON(&h);
    return h;
}
static HICON loadAppIcon(HINSTANCE hi, int sz) {
    HICON h = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, sz, sz, LR_DEFAULTCOLOR);
    return h ? h : makeClockIcon(sz, false, 0.68, kAccents[0]);
}

static void updateTrayIcon() {
    if (!g_hwnd) return;
    double el = elapsedSec(), rem = S.totalSec - el;
    bool over = S.started && rem <= 0;
    double scale = (S.prop || S.totalSec > 3600) ? (double)S.totalSec : 3600.0;
    double frac = !over ? std::clamp(rem / scale, 0.0, 1.0)
                        : std::fmod(-rem, scale) / scale;
    if (over && -rem > 0.5 && frac < 0.05) frac = 0.05;
    int bucket = (int)std::lround(frac * 36.0);  // 10-degree resolution
    int key = (S.colorIdx << 10) | (over ? 512 : 0) | (S.started ? 256 : 0) | bucket;
    if (key == S.lastTrayKey) return;
    S.lastTrayKey = key;

    HICON next = S.started
                     ? makeClockIcon(GetSystemMetrics(SM_CXSMICON), over, frac, kAccents[S.colorIdx])
                     : nullptr;
    NOTIFYICONDATAW n = g_nid;
    n.uFlags = NIF_ICON;
    n.hIcon = next ? next : g_iconSmall;
    g_nid.hIcon = n.hIcon;
    Shell_NotifyIconW(NIM_MODIFY, &n);
    if (g_trayIcon) DestroyIcon(g_trayIcon);
    g_trayIcon = next;
}

static void updateTitle() {
    updateTrayIcon();
    double rem = remainingSec();
    long sec = S.started ? (rem > 0 ? (long)std::ceil(rem) : -(long)(-rem)) : S.totalSec;
    if (sec == S.lastShownSec) return;
    S.lastShownSec = sec;
    std::wstring t = (S.started && rem <= 0) ? fmt(-sec, true) : fmt(sec);
    t += L" - ";
    t += kTitle;
    SetWindowTextW(g_hwnd, t.c_str());
    wcsncpy(g_nid.szTip, t.c_str(), 127);
    g_nid.szTip[127] = 0;
    NOTIFYICONDATAW n = g_nid;
    n.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

static void showWindowNormal() {
    if (IsIconic(g_hwnd)) ShowWindow(g_hwnd, SW_RESTORE);
    else ShowWindow(g_hwnd, SW_SHOW);
    if (S.focus) renderFocus();
    SetForegroundWindow(g_hwnd);
}

// Clamps a square window of size `winSide` inside the monitor work area containing `ref`.
static POINT clampFocusPos(int x, int y, int winSide, POINT ref) {
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(ref, MONITOR_DEFAULTTONEAREST), &mi);
    RECT wa = mi.rcWork;
    return {std::clamp(x, (int)wa.left, max((int)wa.left, (int)wa.right - winSide)),
            std::clamp(y, (int)wa.top, max((int)wa.top, (int)wa.bottom - winSide))};
}

static void resizeFocus(int newSize) {
    S.focusSize = std::clamp(newSize, kFocusMin, kFocusMax);
    if (!S.focus || !g_hwnd) return;
    RECT wr;
    GetWindowRect(g_hwnd, &wr);
    POINT center = {(wr.left + wr.right) / 2, (wr.top + wr.bottom) / 2};
    int winSide = dpx(S.focusSize) + 2 * dpx(kFocusPad);
    POINT pos = clampFocusPos(center.x - winSide / 2, center.y - winSide / 2, winSide, center);
    S.focusX = pos.x;
    S.focusY = pos.y;
    S.hasFocusPos = true;
    renderFocus(&pos);
}

// Running => borderless round clock-only window (per-pixel alpha). Paused/idle => normal app window.
static void setFocus(bool on) {
    if (on == S.focus) return;
    DWORD vis = (DWORD)GetWindowLongPtrW(g_hwnd, GWL_STYLE) & WS_VISIBLE;  // preserve hidden-to-tray state
    LONG_PTR ex = GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE);
    if (on) {
        if (IsIconic(g_hwnd)) {
            WINDOWPLACEMENT wp = {sizeof(wp)};
            if (GetWindowPlacement(g_hwnd, &wp)) g_savedRect = wp.rcNormalPosition;
            ShowWindow(g_hwnd, SW_RESTORE);
        } else {
            GetWindowRect(g_hwnd, &g_savedRect);
        }
        int winSide = dpx(S.focusSize) + 2 * dpx(kFocusPad);
        POINT pos;
        if (S.hasFocusPos) {
            POINT ref = {S.focusX + winSide / 2, S.focusY + winSide / 2};
            pos = clampFocusPos(S.focusX, S.focusY, winSide, ref);
        } else {
            POINT c = {(LONG)U.cx, (LONG)U.cy};
            ClientToScreen(g_hwnd, &c);
            pos = clampFocusPos(c.x - winSide / 2, c.y - winSide / 2, winSide, c);
        }
        S.focus = true;
        S.mouseIn = false;
        S.hover = 0;
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, WS_POPUP | vis);
        SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        SetWindowPos(g_hwnd, S.topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                     pos.x, pos.y, winSide, winSide, SWP_FRAMECHANGED | SWP_NOACTIVATE);
        renderFocus(&pos);
    } else {
        RECT fr;
        if (GetWindowRect(g_hwnd, &fr)) {
            S.focusX = fr.left;
            S.focusY = fr.top;
            S.hasFocusPos = true;
        }
        S.focus = false;
        S.mouseIn = false;
        S.hover = 0;
        SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, kNormalStyle | vis);
        RECT r = g_savedRect;
        SetWindowPos(g_hwnd, S.topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                     r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_FRAMECHANGED | SWP_NOACTIVATE);
        applyTheme();
        RedrawWindow(g_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
    }
}

static void refresh() {
    updateTitle();
    redraw();
}

static void doAction(int id) {
    if (id >= ID_PRESET0 && id < ID_PRESET0 + kPresetCount) {
        setTotalAndStart(kPresets[id - ID_PRESET0], false);
    } else switch (id) {
        case ID_START: startPause(); break;
        case ID_RESET: resetTimer(); break;
        case ID_TOP: S.topmost = !S.topmost; applyTopmost(); break;
        case ID_THEME: S.dark = !S.dark; applyTheme(); break;
        case ID_SOUND: S.sound = !S.sound; if (S.sound) playSound(0); else stopSound(); break;
        case ID_NOTIFY: S.notify = !S.notify; break;
        case ID_NUDGE: S.nudgeIdx = (S.nudgeIdx + 1) % kNudgeCount; resync(); break;
        case ID_SCALE: S.prop = !S.prop; break;
        case ID_COLOR: S.colorIdx = (S.colorIdx + 1) % kAccentCount; break;
        case ID_CUST: setTotalAndStart(S.custom, true); break;
        case ID_CUST_DEC: adjustCustom(GetKeyState(VK_SHIFT) < 0 ? -5 : -1); break;
        case ID_CUST_INC: adjustCustom(GetKeyState(VK_SHIFT) < 0 ? 5 : 1); break;
        case CMD_SIZE_S: resizeFocus(160); break;
        case CMD_SIZE_M: resizeFocus(240); break;
        case CMD_SIZE_L: resizeFocus(320); break;
        case CMD_ALPHA_100: S.focusAlpha = 255; break;
        case CMD_ALPHA_85: S.focusAlpha = 217; break;
        case CMD_ALPHA_70: S.focusAlpha = 178; break;
    }
    setFocus(S.running);
    refresh();
}

static void dragDial(int mx, int my) {
    double ang = std::atan2((double)my - U.cy, (double)mx - U.cx) * 180.0 / kPi + 90.0;
    if (ang < 0) ang += 360.0;
    int m = std::clamp((int)std::lround(ang / 6.0), 1, 60);
    S.totalSec = m * 60;
    S.useCustom = false;
    resync();
    refresh();
}
static bool inDial(int x, int y) {
    float dx = x - U.cx, dy = y - U.cy, r = U.R + 28 * U.u;
    return dx * dx + dy * dy <= r * r;
}
static bool inFocusCircle(int x, int y) {
    float dx = x - U.cx, dy = y - U.cy;
    return dx * dx + dy * dy <= U.R * U.R;
}

// ------------------------------------------------------------- persistence
// Portable-first: stores VisualTimer.ini next to the exe, falling back to
// %APPDATA%\VisualTimer\VisualTimer.ini if the exe directory is read-only.
static void iniPath() {
    std::wstring buf(4096, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, &buf[0], (DWORD)buf.size());
    buf.resize(n);
    size_t k = buf.find_last_of(L"\\/");
    std::wstring dir = (k == std::wstring::npos) ? L"" : buf.substr(0, k + 1);
    std::wstring candidate = dir + L"VisualTimer.ini";

    // Probe writability without creating clutter if already existing
    HANDLE f = CreateFileW(candidate.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        bool wasNew = (GetLastError() != ERROR_ALREADY_EXISTS);
        CloseHandle(f);
        if (wasNew) DeleteFileW(candidate.c_str());
        g_ini = candidate;
        return;
    }
    wchar_t app[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"APPDATA", app, MAX_PATH) > 0) {
        std::wstring adir = std::wstring(app) + L"\\VisualTimer";
        CreateDirectoryW(adir.c_str(), nullptr);
        g_ini = adir + L"\\VisualTimer.ini";
    } else {
        g_ini = candidate;
    }
}
static int geti(const wchar_t* k, int d) { return (int)GetPrivateProfileIntW(L"VisualTimer", k, d, g_ini.c_str()); }
static void puti(const wchar_t* k, int v) {
    wchar_t b[16];
    swprintf(b, 16, L"%d", v);
    WritePrivateProfileStringW(L"VisualTimer", k, b, g_ini.c_str());
}
static void loadSettings() {
    S.totalSec = std::clamp(geti(L"Minutes", 25), 1, 180) * 60;
    S.custom = std::clamp(geti(L"Custom", 50), 1, 60);
    S.topmost = geti(L"OnTop", 1) != 0;
    S.dark = geti(L"Dark", 1) != 0;
    S.sound = geti(L"Sound", 1) != 0;
    S.notify = geti(L"Notify", 1) != 0;
    S.prop = geti(L"Fit", 0) != 0;
    S.nudgeIdx = std::clamp(geti(L"CheckIn", 0), 0, kNudgeCount - 1);
    S.colorIdx = std::clamp(geti(L"Color", 0), 0, kAccentCount - 1);
    S.focusSize = std::clamp(geti(L"FocusSize", kFocusDefault), kFocusMin, kFocusMax);
    S.focusAlpha = std::clamp(geti(L"FocusAlpha", 255), 140, 255);
    S.hasFocusPos = geti(L"HasFocusPos", 0) != 0;
    if (S.hasFocusPos) {
        S.focusX = geti(L"FocusX", 0);
        S.focusY = geti(L"FocusY", 0);
    }
}
static void saveSettings() {
    puti(L"Minutes", S.totalSec / 60);
    puti(L"Custom", S.custom);
    puti(L"OnTop", S.topmost);
    puti(L"Dark", S.dark);
    puti(L"Sound", S.sound);
    puti(L"Notify", S.notify);
    puti(L"Fit", S.prop);
    puti(L"CheckIn", S.nudgeIdx);
    puti(L"Color", S.colorIdx);
    puti(L"FocusSize", S.focusSize);
    puti(L"FocusAlpha", S.focusAlpha);
    if (S.focus) {
        RECT fr;
        if (GetWindowRect(g_hwnd, &fr)) {
            S.focusX = fr.left;
            S.focusY = fr.top;
            S.hasFocusPos = true;
        }
    }
    puti(L"HasFocusPos", S.hasFocusPos ? 1 : 0);
    if (S.hasFocusPos) {
        puti(L"FocusX", S.focusX);
        puti(L"FocusY", S.focusY);
    }
    WINDOWPLACEMENT wp = {sizeof(wp)};
    if (GetWindowPlacement(g_hwnd, &wp)) {
        RECT r = S.focus ? g_savedRect : wp.rcNormalPosition;
        if (r.right - r.left > 200 && r.bottom - r.top > 300) {
            puti(L"X", r.left);
            puti(L"Y", r.top);
            puti(L"W", r.right - r.left);
            puti(L"H", r.bottom - r.top);
        }
    }
}

// --------------------------------------------------------------- context menu
static void showMenu(bool fromClock = false) {
    bool shown = IsWindowVisible(g_hwnd) && !IsIconic(g_hwnd);
    HMENU m = CreatePopupMenu();
    if (!fromClock)
        AppendMenuW(m, MF_STRING, CMD_SHOW, shown ? L"Hide" : L"Show");
    AppendMenuW(m, MF_STRING, ID_START, S.running ? L"Pause" : (S.started ? L"Resume" : L"Start"));
    AppendMenuW(m, MF_STRING | (S.started ? 0 : MF_GRAYED), ID_RESET, L"Reset");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (S.topmost ? MF_CHECKED : 0), ID_TOP, L"Always on top");
    AppendMenuW(m, MF_STRING | (S.sound ? MF_CHECKED : 0), ID_SOUND, L"Sound");
    AppendMenuW(m, MF_STRING | (S.notify ? MF_CHECKED : 0), ID_NOTIFY, L"Notifications");

    HMENU szMenu = CreatePopupMenu();
    AppendMenuW(szMenu, MF_STRING | (S.focusSize <= 190 ? MF_CHECKED : 0), CMD_SIZE_S, L"Small (160 px)");
    AppendMenuW(szMenu, MF_STRING | (S.focusSize > 190 && S.focusSize <= 280 ? MF_CHECKED : 0), CMD_SIZE_M, L"Medium (240 px)");
    AppendMenuW(szMenu, MF_STRING | (S.focusSize > 280 ? MF_CHECKED : 0), CMD_SIZE_L, L"Large (320 px)");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)szMenu, L"Focus clock size");

    HMENU opMenu = CreatePopupMenu();
    AppendMenuW(opMenu, MF_STRING | (S.focusAlpha >= 240 ? MF_CHECKED : 0), CMD_ALPHA_100, L"100% (Solid)");
    AppendMenuW(opMenu, MF_STRING | (S.focusAlpha >= 195 && S.focusAlpha < 240 ? MF_CHECKED : 0), CMD_ALPHA_85, L"85%");
    AppendMenuW(opMenu, MF_STRING | (S.focusAlpha < 195 ? MF_CHECKED : 0), CMD_ALPHA_70, L"70% (Subtle)");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)opMenu, L"Focus opacity");

    if (fromClock) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, CMD_SHOW, L"Hide to tray");
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, CMD_QUIT, L"Quit");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwnd, nullptr);
    PostMessageW(g_hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);  // also destroys submenus
    if (c == CMD_SHOW) {
        if (shown) ShowWindow(g_hwnd, SW_HIDE);
        else showWindowNormal();
    } else if (c == CMD_QUIT) DestroyWindow(g_hwnd);
    else if (c) doAction(c);
}

// ---------------------------------------------------------------- wndproc
static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g_hwnd = h;
            memset(&g_nid, 0, sizeof(g_nid));
            g_nid.cbSize = sizeof(g_nid);
            g_nid.hWnd = h;
            g_nid.uID = 1;
            g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
            g_nid.uCallbackMessage = WM_TRAY;
            g_nid.hIcon = g_iconSmall;
            wcscpy(g_nid.szTip, kTitle);
            addTrayIcon();
            applyTheme();
            applyTopmost();
            SetTimer(h, kTimerId, 100, nullptr);
            resync();
            updateTitle();
            return 0;
        }
        case WM_TIMER:
            if (wp == kRepeatId) {  // auto-repeat while holding custom -/+
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(h, &pt);
                if (S.repeatId && hitTest((float)pt.x, (float)pt.y) == S.repeatId) doAction(S.repeatId);
                SetTimer(h, kRepeatId, 70, nullptr);
                return 0;
            }
            tick();
            updateTitle();
            if (S.focus && IsWindowVisible(h) && !IsIconic(h)) {
                // Verify cursor is over the visible clock disc AND not occluded by another window
                POINT pt;
                GetCursorPos(&pt);
                POINT cl = pt;
                ScreenToClient(h, &cl);
                bool in = (WindowFromPoint(pt) == h) && inFocusCircle(cl.x, cl.y);
                if (in != S.mouseIn) {
                    S.mouseIn = in;
                    if (!in) S.hover = 0;
                    syncUi(h);
                    renderFocus();
                    return 0;
                }
            }
            if (S.running && IsWindowVisible(h) && !IsIconic(h)) redraw();
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {  // double-buffered GDI+ painting for normal window mode
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(h, &ps);
            if (!S.focus) {
                RECT rc;
                GetClientRect(h, &rc);
                int W = rc.right, H = rc.bottom;
                if (W > 0 && H > 0) {
                    HDC m = CreateCompatibleDC(hdc);
                    HBITMAP bm = CreateCompatibleBitmap(hdc, W, H);
                    HGDIOBJ old = SelectObject(m, bm);
                    {
                        Graphics g(m);
                        drawScene(g, W, H);
                    }
                    BitBlt(hdc, 0, 0, W, H, m, 0, 0, SRCCOPY);
                    SelectObject(m, old);
                    DeleteObject(bm);
                    DeleteDC(m);
                }
            }
            EndPaint(h, &ps);
            return 0;
        }
        case WM_SIZE:
            if (!S.focus) InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_DPICHANGED: {
            g_dpi = HIWORD(wp) / 96.0;
            if (S.focus) {
                resizeFocus(S.focusSize);
            } else {
                const RECT* nr = reinterpret_cast<const RECT*>(lp);
                SetWindowPos(h, nullptr, nr->left, nr->top, nr->right - nr->left, nr->bottom - nr->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        case WM_GETMINMAXINFO: {
            if (S.focus) break;
            RECT r = {0, 0, dpx(340), dpx(560)};
            AdjustWindowRect(&r, kNormalStyle, FALSE);
            ((MINMAXINFO*)lp)->ptMinTrackSize = {r.right - r.left, r.bottom - r.top};
            return 0;
        }
        case WM_NCHITTEST: {
            if (S.focus) {
                POINT pt = {(short)LOWORD(lp), (short)HIWORD(lp)};
                ScreenToClient(h, &pt);
                // Shadow ring outside the dial is click-through to underlying apps
                if (!inFocusCircle(pt.x, pt.y)) return HTTRANSPARENT;
                return HTCLIENT;
            }
            break;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(h, &pt);
                bool hand = hitTest((float)pt.x, (float)pt.y) || (!S.started && !S.focus && inDial(pt.x, pt.y));
                SetCursor(LoadCursor(nullptr, hand ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_MOUSEMOVE: {
            int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
            if (S.dragging) { dragDial(x, y); return 0; }
            bool inside = !S.focus || inFocusCircle(x, y);
            bool wasIn = S.mouseIn;
            S.mouseIn = inside;
            if (S.focus && inside != wasIn) syncUi(h);  // ensure PAUSE hit-box exists immediately
            int hv = inside ? hitTest((float)x, (float)y) : 0;
            if (hv != S.hover || inside != wasIn) {
                S.hover = hv;
                redraw();
            }
            TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, h, 0};
            TrackMouseEvent(&t);
            return 0;
        }
        case WM_MOUSELEAVE:
            S.hover = 0;
            S.mouseIn = false;
            if (S.focus) syncUi(h);
            redraw();
            return 0;
        case WM_LBUTTONDOWN: {
            int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
            if (S.focus && !S.mouseIn && inFocusCircle(x, y)) {
                S.mouseIn = true;
                syncUi(h);
            }
            int id = hitTest((float)x, (float)y);
            if (id == ID_CUST_DEC || id == ID_CUST_INC) {
                doAction(id);
                S.repeatId = id;
                SetCapture(h);
                SetTimer(h, kRepeatId, 400, nullptr);
            } else if (id) {
                doAction(id);
            } else if (S.focus) {  // borderless: drag the clock anywhere
                ReleaseCapture();
                SendMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            } else if (!S.started && inDial(x, y)) {
                S.dragging = true;
                SetCapture(h);
                dragDial(x, y);
            }
            return 0;
        }
        case WM_RBUTTONUP:
            if (S.focus) {
                showMenu(true);
                return 0;
            }
            break;
        case WM_LBUTTONUP:
            if (S.repeatId) {
                S.repeatId = 0;
                KillTimer(h, kRepeatId);
                ReleaseCapture();
            }
            if (S.dragging) { S.dragging = false; ReleaseCapture(); }
            return 0;
        case WM_CAPTURECHANGED:
            if (S.repeatId) { S.repeatId = 0; KillTimer(h, kRepeatId); }
            S.dragging = false;
            return 0;
        case WM_EXITSIZEMOVE:
            if (S.focus) {
                RECT fr;
                if (GetWindowRect(h, &fr)) {
                    S.focusX = fr.left;
                    S.focusY = fr.top;
                    S.hasFocusPos = true;
                }
            }
            saveSettings();
            return 0;
        case WM_MOUSEWHEEL: {
            int d = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1;
            if (S.focus) {
                // Wheel on the floating clock resizes it; Ctrl+wheel adjusts opacity
                if (GetKeyState(VK_CONTROL) < 0) {
                    S.focusAlpha = std::clamp(S.focusAlpha + d * 18, 140, 255);
                    renderFocus();
                } else {
                    resizeFocus(S.focusSize + d * 20);
                }
                return 0;
            }
            POINT pt = {(short)LOWORD(lp), (short)HIWORD(lp)};
            ScreenToClient(h, &pt);
            int id = hitTest((float)pt.x, (float)pt.y);
            bool big = GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_SHIFT) < 0;
            if (id == ID_CUST || id == ID_CUST_DEC || id == ID_CUST_INC) adjustCustom(d * (big ? 5 : 1));
            else adjust(d * (big ? 300 : 60));
            refresh();
            return 0;
        }
        case WM_KEYDOWN: {
            bool repeat = (lp & (1 << 30)) != 0;
            bool ctrl = GetKeyState(VK_CONTROL) < 0;
            switch (wp) {
                case VK_SPACE: if (!repeat) doAction(ID_START); break;
                case 'R': if (!repeat) doAction(ID_RESET); break;
                case 'D': if (!repeat) doAction(ID_THEME); break;
                case 'P': if (!repeat) doAction(ID_TOP); break;
                case 'M': if (!repeat) doAction(ID_SOUND); break;
                case 'C': if (!repeat) doAction(ID_CUST); break;
                case VK_UP: if (!S.focus) { adjust(ctrl ? 300 : 60); refresh(); } break;
                case VK_DOWN: if (!S.focus) { adjust(ctrl ? -300 : -60); refresh(); } break;
            }
            return 0;
        }
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) g_lastDeactivate = GetTickCount64();
            return 0;
        case WM_TRAY:
            if (lp == WM_LBUTTONUP) {
                bool visible = IsWindowVisible(h) && !IsIconic(h);
                bool wasActive = (GetTickCount64() - g_lastDeactivate) < 350;
                if (!visible) showWindowNormal();
                else if (S.topmost || wasActive) ShowWindow(h, SW_HIDE);
                else showWindowNormal();  // buried behind other apps -> bring to front
            } else if (lp == WM_RBUTTONUP) {
                showMenu(false);
            }
            return 0;
        case WM_QUERYENDSESSION:
            return TRUE;
        case WM_ENDSESSION:
            if (wp) {
                saveSettings();
                Shell_NotifyIconW(NIM_DELETE, &g_nid);
            }
            return 0;
        case WM_DESTROY:
            stopSound();
            saveSettings();
            KillTimer(h, kTimerId);
            KillTimer(h, kRepeatId);
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            PostQuitMessage(0);
            return 0;
        default:
            if (msg == g_msgTaskbarCreated && g_msgTaskbarCreated) {  // Explorer restarted
                addTrayIcon();
                return 0;
            }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void enablePerMonitorDpi() {
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    using Fn = BOOL(WINAPI*)(HANDLE);
    void* raw = u32 ? reinterpret_cast<void*>(GetProcAddress(u32, "SetProcessDpiAwarenessContext")) : nullptr;
    auto fn = reinterpret_cast<Fn>(raw);
    if (!fn || !fn(reinterpret_cast<HANDLE>(-4) /*DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2*/))
        SetProcessDPIAware();
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int show) {
    // single instance: focus the running one
    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"VisualTimer.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND w = FindWindowW(kClass, nullptr);
        if (w) {
            if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
            else ShowWindow(w, SW_SHOW);
            SetForegroundWindow(w);
        }
        if (mtx) CloseHandle(mtx);
        return 0;
    }
    enablePerMonitorDpi();
    {
        HDC sdc = GetDC(nullptr);
        g_dpi = GetDeviceCaps(sdc, LOGPIXELSX) / 96.0;
        ReleaseDC(nullptr, sdc);
    }
    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    GdiplusStartupInput gi;
    GdiplusStartup(&g_gdipToken, &gi, nullptr);
    iniPath();
    loadSettings();
    initSounds();
    g_icon = loadAppIcon(hi, GetSystemMetrics(SM_CXICON));
    g_iconSmall = loadAppIcon(hi, GetSystemMetrics(SM_CXSMICON));

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = g_icon;
    wc.hIconSm = g_iconSmall;
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);

    RECT r = {0, 0, dpx(420), dpx(700)};
    AdjustWindowRect(&r, kNormalStyle, FALSE);
    int w = r.right - r.left, hgt = r.bottom - r.top, x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    int sw = geti(L"W", 0), sh = geti(L"H", 0);
    if (sw > 200 && sh > 300) {  // restore last position only if title bar is on a live monitor
        int sx = geti(L"X", 0), sy = geti(L"Y", 0);
        RECT saved = {sx, sy, sx + sw, sy + sh};
        HMONITOR mon = MonitorFromRect(&saved, MONITOR_DEFAULTTONULL);
        if (mon) {
            MONITORINFO mi = {sizeof(mi)};
            GetMonitorInfoW(mon, &mi);
            RECT cap = {sx, sy, sx + sw, sy + dpx(40)}, inter;
            if (IntersectRect(&inter, &cap, &mi.rcWork)) {
                x = sx; y = sy; w = sw; hgt = sh;
            }
        }
    }
    HWND hw = CreateWindowExW(0, kClass, kTitle, kNormalStyle, x, y, w, hgt, nullptr, nullptr, hi, nullptr);
    if (show == SW_MAXIMIZE || show == SW_SHOWMAXIMIZED) show = SW_SHOWNORMAL;
    ShowWindow(hw, show);
    UpdateWindow(hw);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (g_trayIcon) DestroyIcon(g_trayIcon);
    if (g_icon) DestroyIcon(g_icon);
    if (g_iconSmall) DestroyIcon(g_iconSmall);
    GdiplusShutdown(g_gdipToken);
    if (mtx) CloseHandle(mtx);
    return (int)m.wParam;
}
