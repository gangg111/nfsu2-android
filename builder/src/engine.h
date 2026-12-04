// Build engine: everything the builder does between "Build" and the signed APK, on a worker
// thread. The window only reads snapshot() and answers questions through the options.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

enum class StepState { Waiting, Running, Done, Failed, Skipped };

struct StepInfo {
    std::wstring title;
    StepState state = StepState::Waiting;
    double progress = -1;  // 0..1, or -1 while unknown
};

struct BuildOptions {
    std::wstring gameDir, workDir;
    bool bundleData = false;
    bool sdkLicenseAccepted = false;
    std::wstring sourceRepo, sourceRef;  // the port's git repository and the commit to build
    std::wstring iconPath;               // the player's own launcher icon (PNG), empty for the port's
    bool diagnostics = false;            // diagnostic build: extra logging, game.log in Download/NFSU2
    std::wstring losslessDll;            // the player's own Lossless.dll for the frame generator, empty for none
    std::wstring gameLanguage;           // the game's language name ("German", ...), empty to follow the phone
};

// The game's languages: {label, the game's name for it, LANGUAGES/<file>.bin}, as the APK's GameOptions.LANGUAGES.
struct GameLanguage { std::wstring label, name, file; };
// The languages whose text bank is in gameDir\LANGUAGES. The Polish release keeps its text in English.bin,
// so that one is labelled Polski (the APK does the same).
std::vector<GameLanguage> gameLanguages(const std::wstring& gameDir);

struct EngineSnapshot {
    std::vector<StepInfo> steps;
    int current = -1;
    bool running = false, finished = false, failed = false, cancelled = false;
    std::wstring status;   // the last line of the running tool
    std::wstring error;    // why the build failed
    std::wstring apkPath;  // the result, in Documents
    std::wstring logPath;
    bool diagnostics = false;  // the APK was built with diagnostics (where its log is: Download/NFSU2)
};

struct ReleaseAsset {
    std::wstring version;  // "1.2.3", empty when there is no newer builder to offer
    std::wstring url;      // browser_download_url
    std::string sha256;    // from GitHub's asset digest; an asset without one is not installed
    uint64_t size = 0;
    std::wstring notes;    // the release's description (Markdown), shown before updating
};

class Engine {
public:
    Engine();
    ~Engine();
    void start(const BuildOptions& options);
    void cancel();
    EngineSnapshot snapshot();
    static std::vector<std::wstring> stepTitles();
    // The checks the first step makes, also used by the main screen before a build starts.
    static bool gameExeSupported(const std::wstring& gameDir);  // SPEED2.EXE is version 1.2
    // GB a build needs in workDir (less once the SDK is there; game data in the APK adds twice their size),
    // -1 when the game data are too large for an APK.
    static double diskNeededGb(const std::wstring& workDir, const std::wstring& gameDir, bool bundleData);
    static double diskFreeGb(const std::wstring& workDir);
    static uint64_t removeWorkFiles(const std::wstring& workDir);  // bytes freed
    // Self-update: the newest builder-vX.Y.Z release and its .exe, and a download kept only when its
    // SHA-256 matches the one GitHub lists for the asset.
    static ReleaseAsset latestBuilderRelease(const std::wstring& repoUrl);
    static ReleaseAsset releaseAsset(const std::wstring& repo, const std::wstring& tag, const std::string& suffix);
    static bool downloadVerified(const std::wstring& url, const std::wstring& path, const std::string& sha256,
                                 uint64_t size, const std::function<void(double)>& progress);

private:
    void run();
    bool step(int index, bool (Engine::*body)());
    bool preflight();
    bool downloadTools();
    bool unpackTools();
    bool androidSdk();
    bool sources();
    bool lift();
    bool signingKey();
    bool gradle();
    bool deliver();
    bool applyIcon();

    void setStatus(const std::wstring& text);
    void setProgress(double value);
    // While a tool prints nothing countable: progress runs from `from` toward `to` over about
    // `seconds` (stopping short of `to`); seconds 0 turns it off.
    void setSpan(double from, double to, double seconds);
    bool fail(const std::wstring& message);
    void log(const std::string& line);
    int exec(const std::wstring& commandLine, const std::wstring& directory, const std::string& input = std::string());

    BuildOptions options_;
    std::function<void(const std::wstring&)> lineHook_;  // per-step parser of tool output (progress)
    std::mutex mutex_;
    EngineSnapshot state_;
    std::thread worker_;
    std::atomic<bool> cancel_{false};
    void* job_ = nullptr;
    void* logFile_ = nullptr;
    double spanFrom_ = 0, spanTo_ = 0, spanSeconds_ = 0; unsigned long long spanStart_ = 0;

    std::wstring tools_, cache_, src_, port_, pcrecomp_, tmp_, gradleHome_, sdk_, jdk_, python_, git_;
    std::wstring keyDir_, versionName_, apkBuilt_;
    bool hasServerDll_ = false;
};
