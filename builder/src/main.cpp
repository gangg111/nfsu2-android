// NFSU2 Android Builder: the window. Drawn with Direct2D on a fixed 2000x1800 canvas laid out
// after the game's own option screens (panel, rows, buttons and dialogs), in the game's colours,
// with an embedded OFL font (Barlow Condensed). No game artwork is used or shipped.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwrite_3.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <xinput.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "engine.h"
#include "text.h"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "xinput.lib")

#ifndef BUILDER_SOURCE_REPO
#define BUILDER_SOURCE_REPO L"https://github.com/gangg111/nfsu2-android.git"
#endif
#ifndef BUILDER_SOURCE_REF
#define BUILDER_SOURCE_REF L"main"
#endif

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

namespace {

// ---- Game palette (sampled from the game's option screens) ----------------------------------
D2D1_COLOR_F rgb(int r, int g, int b, float a = 1) { return D2D1::ColorF(r / 255.f, g / 255.f, b / 255.f, a); }
const D2D1_COLOR_F kBackground = rgb(16, 16, 12), kFrame = rgb(4, 4, 4), kPanel = rgb(124, 120, 120),
                   kRowSelected = rgb(64, 64, 64), kRowText = rgb(48, 48, 48), kLime = rgb(204, 240, 140),
                   kWhite = rgb(252, 252, 252), kCircle = rgb(168, 168, 168), kButtonBorder = rgb(136, 136, 136),
                   kButtonFill = rgb(6, 6, 4), kDialogBorder = rgb(192, 212, 164), kDialogInner = rgb(104, 104, 104),
                   kDialogButton = rgb(88, 88, 88), kDialogButtonText = rgb(148, 148, 148);
const D2D1_COLOR_F kWarning = rgb(232, 72, 56);  // a check that blocks the build
const float kW = 2000, kH = 1800;

struct Rect { float l, t, r, b; bool hit(float x, float y) const { return x >= l && x < r && y >= t && y < b; } };

// ---- Settings: remembered folders (per-user convenience) ------------------------------------
std::wstring settingsPath() {
    PWSTR base = nullptr; std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, nullptr, &base))) path = std::wstring(base) + L"\\NFSU2 Android Builder";
    CoTaskMemFree(base);
    CreateDirectoryW(path.c_str(), nullptr);
    return path + L"\\settings.ini";
}
std::wstring readSetting(const wchar_t* key) {
    wchar_t value[1024] = L""; GetPrivateProfileStringW(L"builder", key, L"", value, 1024, settingsPath().c_str()); return value;
}
void writeSetting(const wchar_t* key, const std::wstring& value) { WritePrivateProfileStringW(L"builder", key, value.c_str(), settingsPath().c_str()); }

std::wstring defaultWorkDir() {
    // The fixed drive with the most free space, so C: (often full) is not the default by habit.
    wchar_t best = L'C'; ULONGLONG most = 0; DWORD drives = GetLogicalDrives();
    for (int i = 2; i < 26; ++i) {
        if (!(drives & (1u << i))) continue;
        wchar_t root[] = {wchar_t(L'A' + i), L':', L'\\', 0};
        if (GetDriveTypeW(root) != DRIVE_FIXED) continue;
        ULARGE_INTEGER free{}; if (GetDiskFreeSpaceExW(root, &free, nullptr, nullptr) && free.QuadPart > most) { most = free.QuadPart; best = root[0]; }
    }
    return std::wstring(1, best) + L":\\NFSU2Build";
}

std::wstring keyFolder() {
    PWSTR docs = nullptr; std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) path = keyFolderIn(docs);
    CoTaskMemFree(docs); return path;
}
bool keySaved() { std::error_code e; return fs::exists(keyFolder() + L"\\nfsu2-release.jks", e); }

std::wstring pickPng(HWND owner) {
    ComPtr<IFileOpenDialog> dialog; std::wstring result;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return result;
    COMDLG_FILTERSPEC filter{L"PNG", L"*.png"};
    dialog->SetFileTypes(1, &filter);
    if (SUCCEEDED(dialog->Show(owner))) {
        ComPtr<IShellItem> item; PWSTR path = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) { result = path; CoTaskMemFree(path); }
    }
    return result;
}

// Lossless.dll from the player's Lossless Scaling, starting in Steam's usual folder for it when present.
std::wstring pickLosslessDll(HWND owner, const std::wstring& current) {
    ComPtr<IFileOpenDialog> dialog; std::wstring result;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return result;
    COMDLG_FILTERSPEC filter{L"Lossless.dll", L"Lossless.dll"};
    dialog->SetFileTypes(1, &filter);
    std::wstring start = current.empty() ? L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Lossless Scaling" : fs::path(current).parent_path().wstring();
    ComPtr<IShellItem> folder;
    if (SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&folder)))) dialog->SetFolder(folder.Get());
    if (SUCCEEDED(dialog->Show(owner))) {
        ComPtr<IShellItem> item; PWSTR path = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) { result = path; CoTaskMemFree(path); }
    }
    return result;
}

std::wstring pickFolder(HWND owner, const std::wstring& start) {
    ComPtr<IFileOpenDialog> dialog; std::wstring result;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return result;
    DWORD options = 0; dialog->GetOptions(&options); dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    ComPtr<IShellItem> folder;
    if (!start.empty() && SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&folder)))) dialog->SetFolder(folder.Get());
    if (SUCCEEDED(dialog->Show(owner))) {
        ComPtr<IShellItem> item; PWSTR path = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) { result = path; CoTaskMemFree(path); }
    }
    return result;
}

void showInExplorer(const std::wstring& path) {
    std::wstring arguments = L"/select,\"" + path + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
}

// ---- The app ----------------------------------------------------------------------------------
struct Dialog {
    bool open = false;
    std::wstring text;
    std::vector<std::wstring> buttons;
    int selected = 0;
    std::function<void(int)> chosen;
    std::wstring notes;      // a release's change list: a taller dialog with a scrolling text box
    float scroll = 0, scrollMax = 0;
};

// Release notes are Markdown; shown as plain lines: headings without # (marked with a leading \x01
// for the dialog to set in bold), list items with a bullet, no bold or code marks, and one empty
// line where the notes have one or more.
std::wstring tidyNotes(const std::wstring& markdown) {
    std::wstring out, line; bool lastBlank = false;
    auto flush = [&] {
        size_t start = line.find_first_not_of(L" \t");
        std::wstring l = start == std::wstring::npos ? std::wstring() : line.substr(start);
        bool heading = !l.empty() && l[0] == L'#';
        while (!l.empty() && l[0] == L'#') l.erase(0, 1);
        if (l.size() > 1 && (l[0] == L'-' || l[0] == L'*' || l[0] == L'+') && l[1] == L' ') l = L"\x2022 " + l.substr(2);
        for (const wchar_t* mark : {L"**", L"__", L"`"})
            for (size_t at; (at = l.find(mark)) != std::wstring::npos;) l.erase(at, wcslen(mark));
        start = l.find_first_not_of(L" ");
        l = start == std::wstring::npos ? std::wstring() : l.substr(start);
        if (heading && !l.empty()) l = L"\x01" + l;
        bool blank = l.empty();
        if (!(blank && (out.empty() || lastBlank))) out += l + L"\n";  // one empty line at most, none at the top
        lastBlank = blank;
        line.clear();
    };
    for (wchar_t c : markdown) { if (c == L'\n') flush(); else if (c != L'\r') line += c; }
    flush();
    while (!out.empty() && out.back() == L'\n') out.pop_back();
    return out;
}

class App {
public:
    HWND hwnd = nullptr;
    Engine engine;
    std::wstring sourceRepo = BUILDER_SOURCE_REPO, sourceRef = BUILDER_SOURCE_REF;
    bool cleanPicture = false;  // --render readme: the main screen without this computer's folders and key

    void init() {
        gameDir = readSetting(L"game"); workDir = readSetting(L"work"); bundle = readSetting(L"bundle") == L"1"; icon = readSetting(L"icon"); diagnostics = readSetting(L"diagnostics") == L"1";
        losslessDll = readSetting(L"lossless"); gameLanguage = readSetting(L"language");
        if (workDir.empty()) workDir = defaultWorkDir();
        recheck();
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf());
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5), (IUnknown**)write.GetAddressOf());
        loadFonts();
    }
    void checkForUpdate() {
        updateCheck = std::thread([this] {
            ReleaseAsset latest = Engine::latestBuilderRelease(sourceRepo);
            if (latest.version.empty() || !newer(latest.version, BUILDER_VERSION)) return;
            { std::lock_guard<std::mutex> lock(updateMutex); newerRelease = latest; }
            if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
        });
    }
    ~App() {
        if (updateCheck.joinable()) updateCheck.join();
        if (updater.joinable()) updater.join();
        if (cleaner.joinable()) cleaner.join();
    }

    void tick() {
        if (screen == Progress) {
            auto snapshot = engine.snapshot();
            if (snapshot.current != lastStep) { lastStep = snapshot.current; stepStart = GetTickCount64(); }
            updateTaskbar(snapshot);
            if (snapshot.finished && !reported) {
                reported = true; buildEnd = GetTickCount64();
                FLASHWINFO flash{sizeof flash, hwnd, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 0};
                FlashWindowEx(&flash);
                report(snapshot);
            }
        }
        if (!cleaning && cleaner.joinable()) {
            cleaner.join();
            wchar_t gb[32]; swprintf_s(gb, L"%.1f", freed / double(1ull << 30));
            recheck();
            openDialog(withValue(T(S::CleanupDone), gb), {T(S::ButtonOk)}, 0, nullptr);
        }
        if (updater.joinable()) {
            if (updating) { dialog.text = withValue(T(S::Updating), std::to_wstring(int(updateProgress * 100))); InvalidateRect(hwnd, nullptr, FALSE); }
            else { updater.join(); finishUpdate(); }
        }
        pollGamepad();
        if (screen == Progress || (screen == Main && floating)) InvalidateRect(hwnd, nullptr, FALSE);
    }

    // An Xbox-style pad works the menus like the keyboard: d-pad or left stick moves, A confirms,
    // B goes back, Start builds. Only presses count (edges), so a held button does not repeat.
    WORD padHeld = 0;
    void pollGamepad() {
        XINPUT_STATE state{};
        WORD now = 0;
        for (DWORD pad = 0; pad < XUSER_MAX_COUNT; ++pad) {
            if (XInputGetState(pad, &state) != ERROR_SUCCESS) continue;
            now = state.Gamepad.wButtons;
            const SHORT dead = 16000;  // the stick counts as the d-pad past about half way
            if (state.Gamepad.sThumbLY > dead) now |= XINPUT_GAMEPAD_DPAD_UP;
            if (state.Gamepad.sThumbLY < -dead) now |= XINPUT_GAMEPAD_DPAD_DOWN;
            if (state.Gamepad.sThumbLX < -dead) now |= XINPUT_GAMEPAD_DPAD_LEFT;
            if (state.Gamepad.sThumbLX > dead) now |= XINPUT_GAMEPAD_DPAD_RIGHT;
            break;
        }
        WORD pressed = WORD(now & ~padHeld);
        padHeld = now;
        if (!pressed || GetForegroundWindow() != hwnd) return;
        static const struct { WORD button; WPARAM key; } map[] = {
            {XINPUT_GAMEPAD_DPAD_UP, VK_UP}, {XINPUT_GAMEPAD_DPAD_DOWN, VK_DOWN}, {XINPUT_GAMEPAD_DPAD_LEFT, VK_LEFT},
            {XINPUT_GAMEPAD_DPAD_RIGHT, VK_RIGHT}, {XINPUT_GAMEPAD_A, VK_RETURN}, {XINPUT_GAMEPAD_B, VK_ESCAPE}};
        for (const auto& m : map) if (pressed & m.button) doKey(m.key);
        if ((pressed & XINPUT_GAMEPAD_START) && screen == Main && !dialog.open) startBuild();
    }
    void askExit() {
        if (dialog.open) return;
        bool running = screen == Progress && engine.snapshot().running;
        openDialog(T(running ? S::AskStop : S::AskExit), {T(running ? S::ButtonStop : S::ButtonExit), T(S::ButtonCancel)}, 1, [this, running](int b) {
            if (b != 0) return;
            if (running) engine.cancel(); else DestroyWindow(hwnd);
        });
    }

private:
    enum Screen { Main, Progress } screen = Main;
    enum GameCheck { GameOk, GameNoExe, GameWrong } gameCheck = GameNoExe;
    double diskFree = 0, diskNeeded = 0;  // GB on the work folder's drive; needed -1: game data too large
    // The checks the build's first step makes, shown on the main screen as soon as a folder changes.
    void recheck() {
        std::error_code e;
        gameCheck = gameDir.empty() || !fs::exists(gameDir + L"\\SPEED2.EXE", e) ? GameNoExe
                  : Engine::gameExeSupported(gameDir) ? GameOk : GameWrong;
        diskFree = Engine::diskFreeGb(workDir);
        diskNeeded = Engine::diskNeededGb(workDir, gameDir, bundle);
        languages = gameLanguages(gameDir);
    }

    // Time on the progress screen: elapsed, and what is left from each step's measured length
    // (seconds on a full first build; a step that ends early pulls the estimate down by itself).
    ULONGLONG buildStart = 0, buildEnd = 0, stepStart = 0; int lastStep = -1;
    static constexpr double kStepSeconds[] = {2, 90, 30, 240, 60, 280, 3, 540, 10};
    double expected(size_t i) const { return i < std::size(kStepSeconds) ? kStepSeconds[i] : 30; }
    double remainingSeconds(const EngineSnapshot& s) const {
        double left = 0;
        for (size_t i = 0; i < s.steps.size(); ++i) {
            const auto& step = s.steps[i];
            if (step.state == StepState::Waiting) left += expected(i);
            else if (step.state == StepState::Running) {
                double inStep = double(GetTickCount64() - stepStart) / 1000;
                left += step.progress > 0 ? expected(i) * (1 - step.progress) : std::max(0.0, expected(i) - inStep);
            }
        }
        return left;
    }
    // Share of the whole build done, weighted the same way (for the taskbar).
    double overallFraction(const EngineSnapshot& s) const {
        double total = 0, done = 0;
        for (size_t i = 0; i < s.steps.size(); ++i) {
            total += expected(i);
            const auto& step = s.steps[i];
            if (step.state == StepState::Done || step.state == StepState::Skipped) done += expected(i);
            else if (step.state == StepState::Running && step.progress > 0) done += expected(i) * step.progress;
        }
        return total > 0 ? done / total : 0;
    }
    std::wstring timeText(const EngineSnapshot& s) const {
        if (!buildStart) return {};
        ULONGLONG seconds = ((s.finished && buildEnd ? buildEnd : GetTickCount64()) - buildStart) / 1000;
        wchar_t clock[32]; swprintf_s(clock, L"%llu:%02llu", seconds / 60, seconds % 60);
        std::wstring result = clock;
        if (s.running) {
            int minutes = std::max(1, int((remainingSeconds(s) + 59) / 60));
            std::wstring left = T(S::TimeLeft); size_t at = left.find(L"{}");
            if (at != std::wstring::npos) left.replace(at, 2, std::to_wstring(minutes));
            result += L"   " + left;
        }
        return result;
    }

    // The Windows taskbar button: the build's progress, red on failure, and a flash when it ends
    // while the builder is in the background.
    ComPtr<ITaskbarList3> taskbar;
    void updateTaskbar(const EngineSnapshot& s) {
        if (!taskbar && FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&taskbar)))) return;
        if (s.running) {
            taskbar->SetProgressState(hwnd, TBPF_NORMAL);
            taskbar->SetProgressValue(hwnd, ULONGLONG(overallFraction(s) * 1000), 1000);
        } else if (s.failed) {
            taskbar->SetProgressState(hwnd, TBPF_ERROR);
            taskbar->SetProgressValue(hwnd, 1000, 1000);
        } else taskbar->SetProgressState(hwnd, TBPF_NOPROGRESS);
    }
    std::wstring gameDir, workDir, icon;  // icon: the player's PNG, empty for the port's own
    std::wstring losslessDll;             // the player's Lossless.dll for the frame generator, empty for none
    std::wstring gameLanguage;            // the game's language name baked into the APK, empty: the phone's
    std::vector<GameLanguage> languages;  // the game folder's languages (read in recheck)
    bool bundle = false, diagnostics = false, reported = false;
    int row = 0;     // selected row (main screen)
    int button = -1; // hovered bottom button (0 top, 1 bottom), 2 the Steam logo
    Dialog dialog;

    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1DCRenderTarget> dcTarget;
    ComPtr<ID2D1RenderTarget> target;  // the window, or a bitmap for --render
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IDWriteFactory5> write;
    ComPtr<IDWriteFontCollection1> fonts;
    float scale = 1, offsetX = 0, offsetY = 0;

    // Layout
    static Rect rowRect(int i, float top) { return {105, top + i * 112.f, 1817, top + i * 112.f + 112}; }
    static Rect leftArrow(const Rect& r) { return {984, r.t + 22, 1052, r.b - 22}; }
    static Rect rightArrow(const Rect& r) { return {1734, r.t + 22, 1802, r.b - 22}; }
    static constexpr Rect kButtons[2] = {{1474, 1508, 1920, 1562}, {1474, 1580, 1920, 1634}};
    static constexpr float kMainTop = 450, kProgressTop = 398;

    void loadFonts() {
        ComPtr<IDWriteInMemoryFontFileLoader> loader;
        write->CreateInMemoryFontFileLoader(&loader);
        write->RegisterFontFileLoader(loader.Get());
        ComPtr<IDWriteFontSetBuilder1> builder;
        write->CreateFontSetBuilder(&builder);
        for (int id : {101, 102}) {
            HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
            if (!resource) continue;
            HGLOBAL data = LoadResource(nullptr, resource);
            ComPtr<IDWriteFontFile> file;
            if (SUCCEEDED(loader->CreateInMemoryFontFileReference(write.Get(), LockResource(data), SizeofResource(nullptr, resource), nullptr, &file)))
                builder->AddFontFile(file.Get());
        }
        ComPtr<IDWriteFontSet> set;
        builder->CreateFontSet(&set);
        write->CreateFontCollectionFromFontSet(set.Get(), &fonts);
    }

    ComPtr<IDWriteTextFormat> format(float size, bool bold, DWRITE_TEXT_ALIGNMENT align, bool wrap = false) {
        ComPtr<IDWriteTextFormat> f;
        // In DirectWrite's weight/width/slope model the family is "Barlow" and "Condensed" is its width.
        write->CreateTextFormat(L"Barlow", fonts.Get(), bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                DWRITE_FONT_STYLE_ITALIC, DWRITE_FONT_STRETCH_CONDENSED, size, uiLocale(), &f);
        f->SetTextAlignment(align);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!wrap) {
            DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ellipsis; write->CreateEllipsisTrimmingSign(f.Get(), &ellipsis);
            f->SetTrimming(&trimming, ellipsis.Get());
        }
        return f;
    }

    void fill(const Rect& r, float radius, D2D1_COLOR_F c) {
        brush->SetColor(c);
        target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.l, r.t, r.r, r.b), radius, radius), brush.Get());
    }
    void stroke(const Rect& r, float radius, D2D1_COLOR_F c, float width) {
        brush->SetColor(c);
        target->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.l + width / 2, r.t + width / 2, r.r - width / 2, r.b - width / 2), radius, radius), brush.Get(), width);
    }
    void text(const std::wstring& s, const Rect& r, float size, D2D1_COLOR_F c, DWRITE_TEXT_ALIGNMENT align, bool bold = false, bool wrap = false) {
        auto f = format(size, bold, align, wrap);
        brush->SetColor(c);
        target->DrawTextW(s.c_str(), (UINT32)s.size(), f.Get(), D2D1::RectF(r.l, r.t, r.r, r.b), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    // The game's round arrow button: a thin circle with an arrow inside.
    void arrowButton(const Rect& r, int direction) {
        float cx = (r.l + r.r) / 2, cy = (r.t + r.b) / 2, radius = std::min(r.r - r.l, r.b - r.t) / 2 - 2;
        brush->SetColor(kCircle);
        target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush.Get(), 4);
        // Shaft across the circle, head at the end it points to (direction -1 left, +1 right).
        float s = radius * 0.5f, d = float(direction);
        D2D1_POINT_2F tip = D2D1::Point2F(cx + s * d, cy);
        target->DrawLine(D2D1::Point2F(cx - s * d, cy), tip, brush.Get(), 4);
        target->DrawLine(tip, D2D1::Point2F(tip.x - s * 0.7f * d, cy - s * 0.7f), brush.Get(), 4);
        target->DrawLine(tip, D2D1::Point2F(tip.x - s * 0.7f * d, cy + s * 0.7f), brush.Get(), 4);
    }
    // The game's volume slider: dark track, green fill, white knob with a dark dot at its end.
    // A negative fraction (step running, length unknown) slides a short green piece along the track.
    void volumeBar(const Rect& area, double fraction) {
        float cy = (area.t + area.b) / 2, h = 26;
        Rect track{area.l, cy - h / 2, area.r, cy + h / 2};
        fill(track, h / 2, rgb(96, 96, 94));
        const auto green = rgb(104, 186, 40);
        float inner = track.r - track.l - 2 * 12;
        if (fraction < 0) {
            float piece = inner * 0.25f, phase = float(GetTickCount64() % 1600) / 1600.f;
            float a = track.l + 12 + (inner - piece) * (phase < 0.5f ? phase * 2 : 2 - phase * 2);
            fill({a, track.t + 4, a + piece, track.b - 4}, (h - 8) / 2, green);
            return;
        }
        float x = track.l + 12 + inner * float(std::clamp(fraction, 0.0, 1.0));
        if (x > track.l + 14) fill({track.l + 6, track.t + 4, x, track.b - 4}, (h - 8) / 2, green);
        brush->SetColor(kWhite);
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, cy), 15, 15), brush.Get());
        brush->SetColor(rgb(70, 70, 70));
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, cy), 6, 6), brush.Get());
    }
    void bottomButton(int i, const std::wstring& label) {
        fill(kButtons[i], 14, kButtonFill);
        stroke(kButtons[i], 14, kButtonBorder, 4);
        text(label, kButtons[i], 46, button == i && !dialog.open ? kLime : kWhite, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // "Builder" with its version beside it, smaller, on the same baseline area.
    // The rim (resource 103, the program's icon) as a bitmap of the current target: a target recreated
    // after a lost device or the --render bitmap gets its own copy.
    ComPtr<ID2D1Bitmap> rim; ID2D1RenderTarget* rimOwner = nullptr;
    ID2D1Bitmap* rimBitmap() {
        if (rim && rimOwner == target.Get()) return rim.Get();
        rim.Reset(); rimOwner = target.Get();
        HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(103), RT_RCDATA);
        if (!resource) return nullptr;
        auto* bytes = static_cast<BYTE*>(LockResource(LoadResource(nullptr, resource)));
        ComPtr<IWICImagingFactory> wic; ComPtr<IWICStream> stream; ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame; ComPtr<IWICFormatConverter> converter;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
            FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(bytes, SizeofResource(nullptr, resource))) ||
            FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
            FAILED(decoder->GetFrame(0, &frame)) || FAILED(wic->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeMedianCut)))
            return nullptr;
        target->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &rim);
        return rim.Get();
    }

    void frame() {
        fill({70, 205, 1925, 1490}, 18, kFrame);
        // The rim before the title, as tall as the title bar's text.
        float left = 100;
        if (auto* bitmap = rimBitmap()) {
            target->DrawBitmap(bitmap, D2D1::RectF(96, 214, 196, 314), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            left = 218;
        }
        const std::wstring title = L"Builder";
        text(title, {left, 205, 1500, 320}, 78, kLime, DWRITE_TEXT_ALIGNMENT_LEADING);
        ComPtr<IDWriteTextLayout> layout; DWRITE_TEXT_METRICS metrics{};
        auto f = format(78, false, DWRITE_TEXT_ALIGNMENT_LEADING);
        if (SUCCEEDED(write->CreateTextLayout(title.c_str(), (UINT32)title.size(), f.Get(), 1400, 115, &layout))) layout->GetMetrics(&metrics);
        float x = left + metrics.widthIncludingTrailingWhitespace + 28;
        text(L"v" BUILDER_VERSION, {x, 222, x + 400, 320}, 50, kWhite, DWRITE_TEXT_ALIGNMENT_LEADING);
        std::wstring newer = newerVersion();
        if (!newer.empty()) text(withValue(T(S::NewVersion), newer), {x + 230, 222, kSteam.l - 24, 320}, 50, kLime, DWRITE_TEXT_ALIGNMENT_LEADING);
        if (screen == Main) {
            bool hot = button == 2 && !dialog.open;
            steamLogo(kSteam, hot);
            // What the logo is for, beside it; left out while the newer-version notice needs the room.
            if (!hasUpdate()) text(T(S::SteamLink), steamLabel(), 50, hot ? kLime : kWhite, DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        fill({92, 336, 1902, 1472}, 24, kPanel);
    }
    // Steam's logo drawn as vectors: a round badge with the piston arm, a large bearing up right and
    // a small one down left. Lime when hovered, like the other controls.
    void steamLogo(const Rect& r, bool hot) {
        float cx = (r.l + r.r) / 2, cy = (r.t + r.b) / 2, R = std::min(r.r - r.l, r.b - r.t) / 2;
        const auto badge = hot ? kLime : kWhite, ink = rgb(23, 26, 33);
        brush->SetColor(badge);
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), R, R), brush.Get());
        D2D1_POINT_2F big = D2D1::Point2F(cx + 0.27f * R, cy - 0.2f * R), bearing = D2D1::Point2F(cx - 0.33f * R, cy + 0.3f * R);
        brush->SetColor(ink);
        // The arm from the small bearing to the big one, then off the badge's lower left edge.
        target->DrawLine(D2D1::Point2F(cx - 0.95f * R, cy + 0.1f * R), bearing, brush.Get(), 0.16f * R);
        target->DrawLine(bearing, big, brush.Get(), 0.2f * R);
        target->FillEllipse(D2D1::Ellipse(big, 0.4f * R, 0.4f * R), brush.Get());
        target->FillEllipse(D2D1::Ellipse(bearing, 0.2f * R, 0.2f * R), brush.Get());
        brush->SetColor(badge);
        target->FillEllipse(D2D1::Ellipse(big, 0.27f * R, 0.27f * R), brush.Get());
        target->FillEllipse(D2D1::Ellipse(bearing, 0.1f * R, 0.1f * R), brush.Get());
        brush->SetColor(ink);
        target->FillEllipse(D2D1::Ellipse(big, 0.17f * R, 0.17f * R), brush.Get());
    }

    void profileBox(const std::wstring& label, float size, const std::wstring& right = std::wstring()) {
        Rect box{62, 1495, 527 + (screen == Progress ? 880.f : 0.f), 1650};
        fill(box, 6, kFrame);
        float split = right.empty() ? box.r - 30 : box.r - 470;
        text(label, {box.l + 30, box.t, split, box.b}, size, kWhite, screen == Progress ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_CENTER);
        if (!right.empty()) text(right, {split + 20, box.t, box.r - 30, box.b}, size, kLime, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    // A value wider than its column floats: it rests at its start, slides to show its end, rests,
    // and slides back. One that fits is centred and still.
    bool floating = false;  // a floating value is on screen: the timer keeps repainting
    void floatingText(const std::wstring& s, const Rect& r, float size, D2D1_COLOR_F c) {
        auto f = format(size, false, DWRITE_TEXT_ALIGNMENT_LEADING);
        DWRITE_TRIMMING none{DWRITE_TRIMMING_GRANULARITY_NONE, 0, 0}; f->SetTrimming(&none, nullptr);
        ComPtr<IDWriteTextLayout> layout; DWRITE_TEXT_METRICS metrics{};
        if (FAILED(write->CreateTextLayout(s.c_str(), (UINT32)s.size(), f.Get(), 20000, r.b - r.t, &layout))) return;
        layout->GetMetrics(&metrics);
        float width = r.r - r.l, overflow = metrics.widthIncludingTrailingWhitespace - width;
        if (overflow <= 0) { text(s, r, size, c, DWRITE_TEXT_ALIGNMENT_CENTER); return; }
        floating = true;
        const double rest = 1.5, speed = 90;  // seconds at each end, canvas pixels per second
        double slide = overflow / speed, cycle = 2 * (rest + slide), t = fmod(GetTickCount64() / 1000.0, cycle);
        double offset = t < rest ? 0 : t < rest + slide ? (t - rest) * speed
                      : t < 2 * rest + slide ? overflow : overflow - (t - 2 * rest - slide) * speed;
        brush->SetColor(c);
        target->PushAxisAlignedClip(D2D1::RectF(r.l, r.t, r.r, r.b), D2D1_ANTIALIAS_MODE_ALIASED);
        target->DrawTextLayout(D2D1::Point2F(r.l - float(offset), r.t), layout.Get(), brush.Get());
        target->PopAxisAlignedClip();
    }

    struct MainRow { std::wstring label, value; bool choice; bool warn = false; };
    std::vector<MainRow> mainRows() {
        std::wstring game = gameDir.empty() ? T(S::Choose) : gameCheck == GameNoExe ? T(S::GameNoExe)
                          : gameCheck == GameWrong ? T(S::GameWrongVersion) : gameDir;
        // Free space on the work folder's drive, in red when the build would not fit.
        std::wstring work = workDir + L"  (" + std::to_wstring((long long)diskFree) + L" GB)";
        // The README picture (--render <png> readme): nothing of this computer, a first start's state.
        if (cleanPicture) return {{T(S::RowGame), T(S::Choose), false}, {T(S::RowWork), T(S::Choose), false},
                {T(S::RowData), T(S::No), true}, {T(S::RowKey), T(S::KeyNew), false},
                {T(S::RowIcon), T(S::IconDefault), false}, {T(S::RowDiagnostics), T(S::No), true},
                {T(S::RowLossless), T(S::Choose), false}, {T(S::RowLanguage), T(S::LanguagePhone), true}};
        return {{T(S::RowGame), game, false, !gameDir.empty() && gameCheck != GameOk},
                {T(S::RowWork), work, false, diskNeeded < 0 || diskFree < diskNeeded},
                {T(S::RowData), T(bundle ? S::Yes : S::No), true},
                {T(S::RowKey), T(keySaved() ? S::KeySaved : S::KeyNew), false},
                {T(S::RowIcon), icon.empty() ? T(S::IconDefault) : fs::path(icon).filename().wstring(), false},
                {T(S::RowDiagnostics), T(diagnostics ? S::Yes : S::No), true},
                {T(S::RowLossless), losslessDll.empty() ? T(S::Choose) : losslessDll, false, !losslessDll.empty() && !fs::exists(losslessDll)},
                {T(S::RowLanguage), languageLabel(), true, !gameLanguage.empty() && languageIndex() < 0}};
    }
    // The game folder's languages; the chosen one shown by its own name, in red when that folder lacks it.
    int languageIndex() const {
        for (int i = 0; i < (int)languages.size(); ++i) if (languages[i].name == gameLanguage) return i;
        return -1;
    }
    std::wstring languageLabel() const {
        if (gameLanguage.empty()) return T(S::LanguagePhone);
        int i = languageIndex();
        return i >= 0 ? languages[i].label : gameLanguage;
    }

    void drawMain() {
        floating = false;
        frame();
        auto rows = mainRows();
        for (int i = 0; i < (int)rows.size(); ++i) {
            Rect r = rowRect(i, kMainTop);
            if (i == row) fill(r, 22, kRowSelected);
            text(rows[i].label, {158, r.t, 1000, r.b}, 62, i == row ? kLime : kRowText, DWRITE_TEXT_ALIGNMENT_LEADING);
            floatingText(rows[i].value, {1060, r.t, 1722, r.b}, 62, rows[i].warn ? kWarning : i == row ? kLime : kRowText);
            if (i == row && rows[i].choice) { arrowButton(leftArrow(r), -1); arrowButton(rightArrow(r), 1); }
        }
        profileBox(T(S::ProfileName), 44);
        bottomButton(0, T(S::ButtonBuild));
        bottomButton(1, T(S::ButtonExit));
    }

    std::optional<EngineSnapshot> demo;  // --render progress-demo
    void drawProgress() {
        auto snapshot = demo ? *demo : engine.snapshot();
        frame();
        for (int i = 0; i < (int)snapshot.steps.size(); ++i) {
            const auto& s = snapshot.steps[i];
            Rect r = rowRect(i, kProgressTop);
            bool current = i == snapshot.current;
            if (current) fill(r, 22, kRowSelected);
            text(s.title, {158, r.t, 1100, r.b}, 58, current ? kLime : kRowText, DWRITE_TEXT_ALIGNMENT_LEADING);
            // Only the running step shows the game's green volume bar; the others say their state in words.
            if (s.state == StepState::Running)
                volumeBar({1160, r.t, 1630, r.b}, s.progress);
            else
                text(T(s.state == StepState::Done ? S::StateDone : s.state == StepState::Failed ? S::StateFailed
                       : s.state == StepState::Skipped ? S::StateSkipped : S::StateWaiting),
                     {1160, r.t, 1630, r.b}, 58, current ? kLime : kRowText, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        profileBox(snapshot.status, 34, timeText(snapshot));
        if (snapshot.running) { bottomButton(0, T(S::ButtonStop)); bottomButton(1, T(S::ButtonShowLog)); }
        else if (!snapshot.failed && !snapshot.cancelled) { bottomButton(0, T(S::ButtonShowApk)); bottomButton(1, T(S::ButtonExit)); }
        else { bottomButton(0, T(S::ButtonShowLog)); bottomButton(1, T(S::ButtonBack)); }
    }

    // The usual dialog in the middle of the screen; with release notes, a taller one.
    Rect dialogFrame() const { return dialog.notes.empty() ? Rect{70, 612, 1932, 1243} : Rect{70, 230, 1932, 1640}; }
    Rect dialogButton(int i) const {
        float t = dialogFrame().b - 175, b = t + 129;
        if (dialog.buttons.size() == 1) return {580, t, 1420, b};
        if (dialog.buttons.size() == 3) { float l = 112 + i * 600.f; return {l, t, l + 576, b}; }
        return i == 0 ? Rect{112, t, 950, b} : Rect{1048, t, 1888, b};
    }
    void scrollNotes(float by) {
        if (dialog.notes.empty()) return;
        dialog.scroll = std::clamp(dialog.scroll + by, 0.f, dialog.scrollMax);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void drawDialog() {
        brush->SetColor(D2D1::ColorF(0, 0, 0, 0.62f));
        target->FillRectangle(D2D1::RectF(0, 0, kW, kH), brush.Get());
        Rect frame = dialogFrame();
        fill(frame, 20, rgb(2, 2, 2));
        stroke(frame, 20, kDialogBorder, 5);
        fill({95, frame.t + 136, 1905, frame.b - 33}, 16, kDialogInner);
        std::wstring message = dialog.text; std::replace(message.begin(), message.end(), L'^', L'\n');
        float size = message.find(L'\n') == std::wstring::npos && message.size() < 60 ? 62.f : 48.f;
        if (dialog.notes.empty()) text(message, {130, 760, 1870, 1060}, size, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER, true, true);
        else {
            text(message, {130, frame.t + 150, 1870, frame.t + 250}, size, kWhite, DWRITE_TEXT_ALIGNMENT_CENTER, true, true);
            Rect box{130, frame.t + 265, 1870, frame.b - 200};
            fill(box, 12, kDialogButton);
            Rect inner{box.l + 40, box.t + 24, box.r - 40, box.b - 24};
            auto f = format(42, false, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            ComPtr<IDWriteTextLayout> layout; DWRITE_TEXT_METRICS metrics{};
            std::wstring notes; std::vector<DWRITE_TEXT_RANGE> headings;
            for (size_t i = 0; i < dialog.notes.size(); ++i) {
                if (dialog.notes[i] != L'\x01') { notes += dialog.notes[i]; continue; }
                size_t end = dialog.notes.find(L'\n', i);
                headings.push_back({UINT32(notes.size()), UINT32((end == std::wstring::npos ? dialog.notes.size() : end) - i - 1)});
            }
            if (SUCCEEDED(write->CreateTextLayout(notes.c_str(), (UINT32)notes.size(), f.Get(), inner.r - inner.l, 100000, &layout))) {
                for (const auto& range : headings) layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
                layout->GetMetrics(&metrics);
                dialog.scrollMax = std::max(0.f, metrics.height - (inner.b - inner.t));
                dialog.scroll = std::min(dialog.scroll, dialog.scrollMax);
                brush->SetColor(kWhite);
                target->PushAxisAlignedClip(D2D1::RectF(inner.l, inner.t, inner.r, inner.b), D2D1_ANTIALIAS_MODE_ALIASED);
                target->DrawTextLayout(D2D1::Point2F(inner.l, inner.t - dialog.scroll), layout.Get(), brush.Get());
                target->PopAxisAlignedClip();
                if (dialog.scrollMax > 0) {  // where the visible part sits in the whole list
                    float track = inner.b - inner.t, thumb = std::max(60.f, track * track / metrics.height);
                    float y = inner.t + (track - thumb) * (dialog.scroll / dialog.scrollMax);
                    fill({box.r - 22, y, box.r - 10, y + thumb}, 6, kCircle);
                }
            }
        }
        for (int i = 0; i < (int)dialog.buttons.size(); ++i) {
            Rect b = dialogButton(i);
            fill(b, 18, i == dialog.selected ? kRowSelected : kDialogButton);
            text(dialog.buttons[i], b, 64, i == dialog.selected ? kLime : kDialogButtonText, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        // The update download shows the same green bar as the build steps.
        if (dialog.buttons.empty() && (updater.joinable() || demoUpdateBar)) volumeBar({400, 1080, 1600, 1180}, updateProgress);
    }
    bool demoUpdateBar = false;  // --render dialog-updating

    std::wstring nextNotes;  // set just before openDialog: the next dialog shows this change list
    void openDialog(const std::wstring& message, std::vector<std::wstring> buttons, int selected, std::function<void(int)> chosen) {
        dialog = {true, message, std::move(buttons), selected, std::move(chosen)};
        dialog.notes = std::move(nextNotes); nextNotes.clear();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void choose(int index) {
        auto chosen = dialog.chosen; dialog.open = false;
        if (chosen) chosen(index);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void activateRow(int i) {
        if (i == 0) { auto path = pickFolder(hwnd, gameDir); if (!path.empty()) { gameDir = path; writeSetting(L"game", gameDir); recheck(); } }
        else if (i == 1) { auto path = pickFolder(hwnd, workDir); if (!path.empty()) { workDir = path; writeSetting(L"work", workDir); recheck(); } }
        else if (i == 2 || i == 5 || i == 7) toggle(i);
        else if (i == 3) {
            auto open = [] { std::error_code e; fs::create_directories(keyFolder(), e);
                             ShellExecuteW(nullptr, L"open", keyFolder().c_str(), nullptr, nullptr, SW_SHOWNORMAL); };
            if (!keySaved()) open();  // nothing to back up before the first build
            else openDialog(T(S::AskKey), {T(S::ButtonBackup), T(S::ButtonOpenFolder)}, 0, [this, open](int b) {
                if (b == 0) backupKey(); else open();
            });
        }
        else if (i == 4) {
            openDialog(T(S::AskIcon), {T(S::ButtonFromFile), T(S::ButtonDefaultIcon)}, icon.empty() ? 0 : 1, [this](int b) {
                if (b == 0) { auto path = pickPng(hwnd); if (!path.empty()) icon = path; }
                else icon.clear();
                writeSetting(L"icon", icon);
            });
        }
        else if (i == 6) {
            // Like the folder rows: straight to the file picker; once chosen, change it or remove it.
            auto pick = [this] { auto path = pickLosslessDll(hwnd, losslessDll); if (!path.empty()) { losslessDll = path; writeSetting(L"lossless", losslessDll); } };
            if (losslessDll.empty()) pick();
            else openDialog(T(S::AskLossless), {T(S::ButtonFromFile), T(S::ButtonDelete)}, 0, [this, pick](int b) {
                if (b == 0) pick(); else { losslessDll.clear(); writeSetting(L"lossless", losslessDll); }
            });
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    // A copy of the key folder's files into "NFSU2 Android signing key" in a folder the player picks.
    void backupKey() {
        auto chosen = pickFolder(hwnd, std::wstring());
        if (chosen.empty()) return;
        fs::path to = fs::path(chosen) / L"NFSU2 Android signing key";
        std::error_code e; fs::create_directories(to, e);
        bool ok = !e;
        for (auto& entry : fs::directory_iterator(keyFolder(), e))
            if (entry.is_regular_file(e)) ok = fs::copy_file(entry.path(), to / entry.path().filename(), fs::copy_options::overwrite_existing, e) && ok;
        ok = ok && fs::exists(to / L"nfsu2-release.jks", e) && fs::exists(to / L"nfsu2-release.password", e);
        openDialog(ok ? T(S::BackupDone) + to.wstring() : T(S::ErrorBackup), {T(S::ButtonOk)}, 0, nullptr);
    }

    // The two Yes/No rows: game data in the APK (2) and the diagnostic build (5); the game's language (7)
    // steps through the phone's language and the game folder's languages.
    void toggle(int i, int direction = 1) {
        if (i == 7) {
            int n = (int)languages.size() + 1, at = languageIndex() + 1;  // 0: the phone's language
            at = (at + n + direction) % n;
            gameLanguage = at == 0 ? std::wstring() : languages[at - 1].name;
            writeSetting(L"language", gameLanguage);
        }
        else if (i == 2) { bundle = !bundle; writeSetting(L"bundle", bundle ? L"1" : L"0"); recheck(); }
        else { diagnostics = !diagnostics; writeSetting(L"diagnostics", diagnostics ? L"1" : L"0"); }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    bool sdkReady() const {
        std::error_code e; return fs::exists(workDir + L"\\tools\\android-sdk\\.builder-packages", e);
    }

    void startBuild() {
        std::error_code e;
        if (gameDir.empty() || !fs::exists(gameDir + L"\\SPEED2.EXE", e)) { openDialog(T(S::NeedGame), {T(S::ButtonOk)}, 0, nullptr); return; }
        auto go = [this](bool accepted) {
            // A language the game folder lacks is not baked in: the APK then follows the phone.
            BuildOptions options{gameDir, workDir, bundle, accepted, sourceRepo, sourceRef, icon, diagnostics, losslessDll,
                                 languageIndex() >= 0 ? gameLanguage : std::wstring()};
            screen = Progress; reported = false; button = -1;
            buildStart = stepStart = GetTickCount64(); buildEnd = 0; lastStep = -1;
            engine.start(options);
        };
        auto license = [this, go] {
            if (sdkReady()) { go(true); return; }
            openDialog(T(S::AskLicense), {T(S::ButtonAccept), T(S::ButtonCancel)}, 0, [go](int b) { if (b == 0) go(true); });
        };
        // An APK with the player's game data or Lossless.dll is theirs alone: each one says so before the build.
        auto lossless = [this, license] {
            if (losslessDll.empty()) { license(); return; }
            openDialog(T(S::AskLosslessWarning), {T(S::ButtonOk), T(S::ButtonCancel)}, 0, [license](int b) { if (b == 0) license(); });
        };
        if (bundle) openDialog(T(S::AskDataWarning), {T(S::ButtonOk), T(S::ButtonCancel)}, 0, [lossless](int b) { if (b == 0) lossless(); });
        else lossless();
    }

    void report(const EngineSnapshot& s) {
        if (s.cancelled) openDialog(T(S::Stopped), {T(S::ButtonOk)}, 0, nullptr);
        // Retry starts the same build again: the steps already done are skipped.
        else if (s.failed) openDialog(T(S::Failed) + L"^" + s.error, {T(S::ButtonRetry), T(S::ButtonShowLog), T(S::ButtonOk)}, 0,
                                      [this, s](int b) {
                                          if (b == 0) startBuild();
                                          else if (b == 1) ShellExecuteW(nullptr, L"open", s.logPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                                      });
        else openDialog(T(S::Done) + (s.diagnostics ? L"^" + T(S::DoneLog) : std::wstring()),
                        {T(S::ButtonShowApk), T(S::ButtonCleanup), T(S::ButtonOk)}, 0, [this, s](int b) {
                            if (b == 0) showInExplorer(s.apkPath);
                            else if (b == 1) askCleanup();
                        });
    }

    // Deleting the work files (gigabytes of small files) runs on its own thread; tick() shows the result.
    std::thread cleaner; std::atomic<bool> cleaning{false}; std::atomic<uint64_t> freed{0};
    void askCleanup() {
        openDialog(withValue(T(S::AskCleanup), workDir), {T(S::ButtonDelete), T(S::ButtonCancel)}, 1, [this](int b) {
            if (b != 0 || cleaning) return;
            if (cleaner.joinable()) cleaner.join();
            cleaning = true;
            openDialog(T(S::Cleaning), {}, 0, nullptr);
            cleaner = std::thread([this, dir = workDir] { freed = Engine::removeWorkFiles(dir); cleaning = false; });
        });
    }
    static std::wstring withValue(std::wstring text, const std::wstring& value) {
        size_t at = text.find(L"{}"); if (at != std::wstring::npos) text.replace(at, 2, value); return text;
    }

    // A newer builder (a builder-vX.Y.Z release), looked up once at start on its own thread.
    std::thread updateCheck; std::mutex updateMutex; ReleaseAsset newerRelease;
    std::wstring newerVersion() { std::lock_guard<std::mutex> lock(updateMutex); return newerRelease.version; }

    // Installing it: the verified download goes next to this exe as .new, the running exe is renamed
    // to .old (Windows allows that, not overwriting it), .new takes its name, and the new builder starts.
    // The next start removes the .old.
    std::thread updater; std::atomic<bool> updating{false}, updateOk{false}; std::atomic<double> updateProgress{0};
    void askUpdate() {
        if (updating || (screen == Progress && engine.snapshot().running)) return;
        ReleaseAsset release; { std::lock_guard<std::mutex> lock(updateMutex); release = newerRelease; }
        if (release.url.empty() || release.sha256.size() != 64) {  // nothing to verify it with: the page instead
            ShellExecuteW(nullptr, L"open", releasesPage().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return;
        }
        nextNotes = tidyNotes(release.notes);
        openDialog(withValue(T(S::AskUpdate), release.version), {T(S::ButtonUpdate), T(S::ButtonCancel)}, 0, [this, release](int b) {
            if (b != 0 || updating) return;
            if (updater.joinable()) updater.join();
            updating = true; updateOk = false; updateProgress = 0;
            openDialog(withValue(T(S::Updating), L"0"), {}, 0, nullptr);
            updater = std::thread([this, release] {
                updateOk = Engine::downloadVerified(release.url, selfPath() + L".new", release.sha256, release.size,
                                                    [this](double p) { updateProgress = p; });
                updating = false;
            });
        });
    }
    static std::wstring selfPath() {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size()));
        return path;
    }
    void finishUpdate() {
        std::wstring self = selfPath(), fresh = self + L".new", old = self + L".old";
        DeleteFileW(old.c_str());
        bool ok = updateOk && MoveFileExW(self.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
        if (ok && !MoveFileExW(fresh.c_str(), self.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            MoveFileExW(old.c_str(), self.c_str(), MOVEFILE_REPLACE_EXISTING);  // put the running one back
            ok = false;
        }
        if (ok && (INT_PTR)ShellExecuteW(nullptr, L"open", self.c_str(), nullptr, nullptr, SW_SHOWNORMAL) > 32) {
            DestroyWindow(hwnd);
            return;
        }
        DeleteFileW(fresh.c_str());
        openDialog(T(S::ErrorUpdate), {T(S::ButtonOpenPage), T(S::ButtonOk)}, 1, [this](int b) {
            if (b == 0) ShellExecuteW(nullptr, L"open", releasesPage().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        });
    }
    static bool newer(const std::wstring& a, const std::wstring& b) {  // a > b, both "X.Y.Z"
        int x[3] = {}, y[3] = {};
        swscanf_s(a.c_str(), L"%d.%d.%d", &x[0], &x[1], &x[2]); swscanf_s(b.c_str(), L"%d.%d.%d", &y[0], &y[1], &y[2]);
        return std::lexicographical_compare(y, y + 3, x, x + 3);
    }
    std::wstring releasesPage() const {
        std::wstring repo = sourceRepo;
        if (repo.size() > 4 && repo.compare(repo.size() - 4, 4, L".git") == 0) repo.resize(repo.size() - 4);
        return repo + L"/releases";
    }
    static constexpr Rect kTitle = {100, 205, 1500, 320};
    // The Steam logo in the title bar's right end: Lossless Scaling's store page. The game's frame
    // generator runs on the player's own copy of Lossless Scaling (its Lossless.dll).
    static constexpr Rect kSteam = {1784, 216, 1884, 316};
    static constexpr const wchar_t* kLosslessStorePage = L"https://store.steampowered.com/app/993090/Lossless_Scaling/";
    static constexpr Rect steamLabel() { return {kSteam.l - 1000, 222, kSteam.l - 24, 320}; }
    // The logo, and its label when shown, open the store page.
    bool steamHit(float x, float y) { return screen == Main && (kSteam.hit(x, y) || (!hasUpdate() && steamLabel().hit(x, y))); }

    void pressButton(int i) {
        if (screen == Main) { if (i == 0) startBuild(); else askExit(); return; }
        auto s = engine.snapshot();
        if (s.running) { if (i == 0) askExit(); else ShellExecuteW(nullptr, L"open", s.logPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
        else if (!s.failed && !s.cancelled) { if (i == 0) showInExplorer(s.apkPath); else DestroyWindow(hwnd); }
        else { if (i == 0) ShellExecuteW(nullptr, L"open", s.logPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL); else { screen = Main; InvalidateRect(hwnd, nullptr, FALSE); } }
    }

public:
    void toCanvas(int px, int py, float& x, float& y) const { x = (px - offsetX) / scale; y = (py - offsetY) / scale; }
    // The window draws through a DC render target bound to the WM_PAINT device context: on this
    // path every frame lands on screen (an HWND render target reported success and showed nothing).
    void doPaint(HDC dc) {
        if (!dcTarget) {
            auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96, 96);
            if (FAILED(factory->CreateDCRenderTarget(&properties, &dcTarget))) return;
            dcTarget.As(&target);
            target->CreateSolidColorBrush(kWhite, &brush);
            target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        }
        RECT rc; GetClientRect(hwnd, &rc);
        if (FAILED(dcTarget->BindDC(dc, &rc))) return;
        draw();
    }
    void draw() {
        auto size = target->GetSize();
        scale = std::min(size.width / kW, size.height / kH);
        offsetX = (size.width - kW * scale) / 2; offsetY = (size.height - kH * scale) / 2;
        target->BeginDraw();
        target->Clear(kBackground);
        target->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(offsetX, offsetY));
        if (screen == Main) drawMain(); else drawProgress();
        if (dialog.open) drawDialog();
        if (target->EndDraw() == D2DERR_RECREATE_TARGET) { brush.Reset(); target.Reset(); dcTarget.Reset(); }
    }
    // --render <png> [main|readme|progress|dialog]: the same drawing into a 2000x1800 bitmap (checks without a screen).
    HRESULT renderToFile(const std::wstring& path, const std::wstring& what) {
        if (what == L"readme") cleanPicture = true;
        if (what == L"progress" || what == L"progress-demo") screen = Progress;
        if (what == L"progress-demo") {  // a build part-way through: done, running at 60%, running without a length, failed
            demo = engine.snapshot();
            StepState states[] = {StepState::Done, StepState::Done, StepState::Skipped, StepState::Done, StepState::Running,
                                  StepState::Running, StepState::Failed};
            for (size_t i = 0; i < demo->steps.size() && i < std::size(states); ++i) demo->steps[i].state = states[i];
            if (demo->steps.size() > 5) { demo->steps[4].progress = 0.6; demo->steps[5].progress = -1; demo->current = 4; }
            demo->running = true; demo->status = T(S::StatusLift);
            buildStart = stepStart = GetTickCount64() - 754000;
        }
        if (what == L"dialog") openDialog(T(S::AskExit), {T(S::ButtonExit), T(S::ButtonCancel)}, 1, nullptr);
        // The end-of-build dialogs and a newer builder in the title, for checking their layout.
        if (what == L"dialog-failed") openDialog(T(S::Failed) + L"^" + T(S::ErrorNetwork), {T(S::ButtonRetry), T(S::ButtonShowLog), T(S::ButtonOk)}, 0, nullptr);
        if (what == L"dialog-done") openDialog(T(S::Done), {T(S::ButtonShowApk), T(S::ButtonCleanup), T(S::ButtonOk)}, 1, nullptr);
        if (what == L"dialog-cleanup") openDialog(withValue(T(S::AskCleanup), workDir), {T(S::ButtonDelete), T(S::ButtonCancel)}, 1, nullptr);
        if (what == L"update") { std::lock_guard<std::mutex> lock(updateMutex); newerRelease.version = L"1.1.0"; }
        if (what == L"dialog-update") nextNotes = tidyNotes(
            L"## Co nowego\n\n- **Ponów** po błędzie budowania\n- Usuwanie plików roboczych po udanym budowaniu\n"
            L"- Sprawdzanie i instalacja nowej wersji buildera\n- Sterowanie padem: krzyżak, A, B i Start\n"
            L"- Pełne ścieżki folderów przesuwają się, gdy się nie mieszczą\n\n## Poprawki\n\n"
            L"- Pasek przekładu gry rośnie płynnie zamiast stać kilka minut\n- Nierozpoczęte etapy pokazują `Czekam`\n"
            L"- Klucz podpisu ma stałą nazwę folderu we wszystkich językach\n- Wersja gry i wolne miejsce sprawdzane od razu\n"
            L"- Czas budowania i szacunek końca\n- Postęp na pasku zadań Windows\n- Kopia klucza podpisu na pendrive");
        if (what == L"dialog-update") openDialog(withValue(T(S::AskUpdate), L"1.1.0"), {T(S::ButtonUpdate), T(S::ButtonCancel)}, 0, nullptr);
        if (what == L"dialog-updating") { openDialog(withValue(T(S::Updating), L"42"), {}, 0, nullptr); demoUpdateBar = true; updateProgress = 0.42; }
        ComPtr<IWICImagingFactory> wic; ComPtr<IWICBitmap> bitmap;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        if (SUCCEEDED(hr)) hr = wic->CreateBitmap(2000, 1800, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap);
        if (SUCCEEDED(hr)) hr = factory->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96), &target);
        if (FAILED(hr)) return hr;
        target->CreateSolidColorBrush(kWhite, &brush);
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        draw();
        ComPtr<IWICStream> stream; ComPtr<IWICBitmapEncoder> encoder; ComPtr<IWICBitmapFrameEncode> frame;
        hr = wic->CreateStream(&stream);
        if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
        if (SUCCEEDED(hr)) hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
        if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
        if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
        if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
        if (SUCCEEDED(hr)) hr = frame->WriteSource(bitmap.Get(), nullptr);
        if (SUCCEEDED(hr)) hr = frame->Commit();
        if (SUCCEEDED(hr)) hr = encoder->Commit();
        return hr;
    }
    // No title bar: what is not a control (rows, buttons, dialog buttons) drags the window.
    bool interactive(int px, int py) {
        float x, y; toCanvas(px, py, x, y);
        if (dialog.open) {
            for (int i = 0; i < (int)dialog.buttons.size(); ++i) if (dialogButton(i).hit(x, y)) return true;
            return false;
        }
        for (const auto& b : kButtons) if (b.hit(x, y)) return true;
        if (steamHit(x, y)) return true;
        if (hasUpdate() && kTitle.hit(x, y)) return true;
        if (screen == Main)
            for (int i = 0; i < (int)mainRows().size(); ++i) if (rowRect(i, kMainTop).hit(x, y)) return true;
        return false;
    }
    void wheel(int delta) { scrollNotes(-delta / float(WHEEL_DELTA) * 120.f); }
    bool hasUpdate() { return !newerVersion().empty(); }
    void leave() { if (button != -1) { button = -1; InvalidateRect(hwnd, nullptr, FALSE); } }
    void doMouse(int px, int py, bool click) {
        float x, y; toCanvas(px, py, x, y);
        if (dialog.open) {
            for (int i = 0; i < (int)dialog.buttons.size(); ++i)
                if (dialogButton(i).hit(x, y)) { dialog.selected = i; if (click) choose(i); }
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        int hover = -1;
        for (int i = 0; i < 2; ++i) if (kButtons[i].hit(x, y)) hover = i;
        if (steamHit(x, y)) hover = 2;
        if (hover != button) { button = hover; InvalidateRect(hwnd, nullptr, FALSE); }
        if (click && hover == 2) { ShellExecuteW(nullptr, L"open", kLosslessStorePage, nullptr, nullptr, SW_SHOWNORMAL); return; }
        if (click && hover >= 0) { pressButton(hover); return; }
        if (click && hasUpdate() && kTitle.hit(x, y)) { askUpdate(); return; }
        if (screen != Main) return;
        auto rows = mainRows();
        for (int i = 0; i < (int)rows.size(); ++i) {
            Rect r = rowRect(i, kMainTop);
            if (!r.hit(x, y)) continue;
            if (i != row) { row = i; InvalidateRect(hwnd, nullptr, FALSE); }
            if (!click) return;
            // A two-value row flips wherever it is clicked (arrows included); the others open their picker.
            if (rows[i].choice) toggle(i, leftArrow(r).hit(x, y) ? -1 : 1); else activateRow(i);
            return;
        }
    }
    void doKey(WPARAM vk) {
        if (dialog.open) {
            int n = (int)dialog.buttons.size();
            if (n == 0) return;
            if (!dialog.notes.empty() && (vk == VK_UP || vk == VK_DOWN || vk == VK_PRIOR || vk == VK_NEXT)) {
                scrollNotes((vk == VK_UP ? -80.f : vk == VK_DOWN ? 80.f : vk == VK_PRIOR ? -600.f : 600.f));
                return;
            }
            if (vk == VK_LEFT || vk == VK_UP) dialog.selected = (dialog.selected + n - 1) % n;
            else if (vk == VK_RIGHT || vk == VK_DOWN || vk == VK_TAB) dialog.selected = (dialog.selected + 1) % n;
            else if (vk == VK_RETURN || vk == VK_SPACE) { choose(dialog.selected); return; }
            else if (vk == VK_ESCAPE) { choose(n - 1); return; }
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        if (vk == VK_ESCAPE) {
            if (screen == Progress && !engine.snapshot().running) { screen = Main; InvalidateRect(hwnd, nullptr, FALSE); }
            else askExit();
            return;
        }
        if (screen != Main) return;
        int n = (int)mainRows().size();
        if (vk == VK_UP) row = (row + n - 1) % n;
        else if (vk == VK_DOWN) row = (row + 1) % n;
        else if ((vk == VK_LEFT || vk == VK_RIGHT) && mainRows()[row].choice) toggle(row, vk == VK_LEFT ? -1 : 1);
        else if (vk == VK_RETURN) activateRow(row);
        else if (vk == L'B' || vk == VK_F5) startBuild();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
};

App* app = nullptr;

LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps); app->doPaint(dc); EndPaint(hwnd, &ps); return 0; }
        case WM_SIZE: InvalidateRect(hwnd, nullptr, FALSE); return 0;
        case WM_MOUSEMOVE: app->doMouse(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), false); return 0;
        case WM_LBUTTONUP: app->doMouse(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), true); return 0;
        case WM_KEYDOWN: app->doKey(wParam); return 0;
        case WM_MOUSEWHEEL: app->wheel(GET_WHEEL_DELTA_WPARAM(wParam)); return 0;
        case WM_TIMER: app->tick(); return 0;
        case WM_CLOSE: app->askExit(); return 0;
        case WM_NCHITTEST: {
            POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}; ScreenToClient(hwnd, &p);
            return app->interactive(p.x, p.y) ? HTCLIENT : HTCAPTION;
        }
        case WM_NCMOUSEMOVE: app->leave(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

std::wstring argument(int argc, wchar_t** argv, const wchar_t* name) {
    for (int i = 1; i + 1 < argc; ++i) if (!wcscmp(argv[i], name)) return argv[i + 1];
    return {};
}
bool flag(int argc, wchar_t** argv, const wchar_t* name) {
    for (int i = 1; i < argc; ++i) if (!wcscmp(argv[i], name)) return true;
    return false;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    {
        std::wstring self(32768, L'\0');
        self.resize(GetModuleFileNameW(nullptr, self.data(), (DWORD)self.size()));
        DeleteFileW((self + L".old").c_str());
    }
    int argc = 0; wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring repo = argument(argc, argv, L"--source"), ref = argument(argc, argv, L"--ref");

    // Unattended: --headless --game <dir> --work <dir> [--bundle] --accept-sdk-license.
    if (flag(argc, argv, L"--headless")) {
        Engine engine;
        BuildOptions options{argument(argc, argv, L"--game"), argument(argc, argv, L"--work"), flag(argc, argv, L"--bundle"),
                             flag(argc, argv, L"--accept-sdk-license"), repo.empty() ? BUILDER_SOURCE_REPO : repo,
                             ref.empty() ? BUILDER_SOURCE_REF : ref, argument(argc, argv, L"--icon"), flag(argc, argv, L"--diagnostics"),
                             argument(argc, argv, L"--lossless"), argument(argc, argv, L"--language")};
        engine.start(options);
        EngineSnapshot s;
        do { Sleep(500); s = engine.snapshot(); } while (!s.finished);
        return s.failed || s.cancelled ? 1 : 0;
    }

    App instanceApp; app = &instanceApp;
    if (!repo.empty()) app->sourceRepo = repo;
    if (!ref.empty()) app->sourceRef = ref;
    app->init();
    std::wstring render = argument(argc, argv, L"--render");
    if (!render.empty()) {
        std::wstring what = argc > 3 ? argv[argc - 1] : L"main";
        return FAILED(app->renderToFile(render, what)) ? 2 : 0;
    }

    app->checkForUpdate();
    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = windowProc; wc.hInstance = instance; wc.lpszClassName = L"NFSU2AndroidBuilder";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);
    RECT area; SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    int h = int((area.bottom - area.top) * 0.85), w = h * 10 / 9;
    RECT frame{0, 0, w, h};
    int fw = frame.right - frame.left, fh = frame.bottom - frame.top;
    app->hwnd = CreateWindowExW(0, wc.lpszClassName, L"NFSU2 Android Builder", WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU,
                                area.left + (area.right - area.left - fw) / 2, area.top + (area.bottom - area.top - fh) / 2, fw, fh,
                                nullptr, nullptr, instance, nullptr);
    ShowWindow(app->hwnd, show);
    SetTimer(app->hwnd, 1, 33, nullptr);  // about 30 repaints a second while something moves
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    app->engine.cancel();
    LocalFree(argv);
    return 0;
}
