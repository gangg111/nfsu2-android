// Build engine (see engine.h). Every tool it needs is downloaded into the work folder at a
// pinned version and checked against its SHA-256 before use; nothing is installed system-wide.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "engine.h"
#include "text.h"

#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <wincodec.h>
#include <winhttp.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <regex>
#include <sstream>

namespace fs = std::filesystem;

namespace {

// ---- Pinned inputs ----------------------------------------------------------------------------
struct Download { const wchar_t* file; const wchar_t* url; const char* sha256; double megabytes; };
const Download kDownloads[] = {
    {L"MinGit-2.56.1.2-64-bit.zip",
     L"https://github.com/git-for-windows/git/releases/download/v2.56.1.windows.2/MinGit-2.56.1.2-64-bit.zip",
     "e9a9cad9be796c049d2bf709aadb728d85615011675b8e0c67548bda66f30d28", 40},
    {L"python-3.12.10-embed-amd64.zip",
     L"https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip",
     "4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3", 11},
    {L"capstone-5.0.9-py3-none-win_amd64.whl",
     L"https://files.pythonhosted.org/packages/50/e6/6f06fdb6a9ed32b2f7cd9c036b92d5324112c3ef7080f2c71efc367d40dd/capstone-5.0.9-py3-none-win_amd64.whl",
     "732cedbbb56d42e723f14d7af6387f1454194a820b4b96b56d1e53f865ef85d0", 2},
    {L"pefile-2024.8.26-py3-none-any.whl",
     L"https://files.pythonhosted.org/packages/54/16/12b82f791c7f50ddec566873d5bdd245baa1491bac11d15ffb98aecc8f8b/pefile-2024.8.26-py3-none-any.whl",
     "76f8b485dcd3b1bb8166f1128d395fa3d87af26360c2358fb75b80019b957c6f", 1},
    {L"OpenJDK17U-jdk_x64_windows_hotspot_17.0.21.1_2.zip",
     L"https://github.com/adoptium/temurin17-binaries/releases/download/jdk-17.0.21.1%2B2/OpenJDK17U-jdk_x64_windows_hotspot_17.0.21.1_2.zip",
     "eafba0944f777abdc74d5aad16049c9b5a1275b6ce99e2939ba9f7f3e6f08c87", 190},
    {L"commandlinetools-win-16111833_latest.zip",
     L"https://dl.google.com/android/repository/commandlinetools-win-16111833_latest.zip",
     "e5885e2e59038c0778a85fc19f01de7ce7c567c105553f7617b936b1e0e87b2b", 148},
    {L"glslang-16.6.0-windows-x86_64-release.zip",
     L"https://github.com/KhronosGroup/glslang/releases/download/16.6.0/glslang-16.6.0-windows-x86_64-release.zip",
     "82bf434e69b9bb4829de7e2b4bc2c5e7a7861e53d66cf75e5cc70f5f694a8d9b", 14},
};
enum { kGit, kPython, kCapstone, kPefile, kJdk, kCmdline, kGlslang };

const char* kGameExeSha256 = "f9dd86c054878ce6276beb07c1fd61874f7a1e4bf1f241b084c65b73e24168a7";
const wchar_t* kPcrecompUrl = L"https://github.com/sp00nznet/pcrecomp.git";
const wchar_t* kPcrecompCommit = L"35548b8d0fd8aa853da67edcf7cd6134f6b9cdc7";
// DXVK native 1.9.2b (zlib), adapted to Android by ports/dxvk_android/prepare.py.
const wchar_t* kDxvkUrl = L"https://github.com/Joshua-Ashton/dxvk-native.git";
const wchar_t* kDxvkCommit = L"c8dc91fabd00cac11d697ccf07426e798393cd40";
const wchar_t* kNdkShaderTools = L"\\ndk\\28.2.13676358\\shader-tools\\windows-x86_64";
const wchar_t* kSdkPackages =
    L"\"platforms;android-35\" \"build-tools;35.0.0\" \"build-tools;34.0.0\" \"ndk;28.2.13676358\" \"cmake;3.30.5\"";

// ---- Small helpers ----------------------------------------------------------------------------
std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string out(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), size, nullptr, nullptr);
    return out;
}
std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0);
    std::wstring out(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), size);
    return out;
}
std::wstring quote(const std::wstring& path) { return L"\"" + path + L"\""; }
std::wstring forward(std::wstring path) { std::replace(path.begin(), path.end(), L'\\', L'/'); return path; }
bool exists(const std::wstring& path) { std::error_code e; return fs::exists(path, e); }
void makeDirs(const std::wstring& path) { std::error_code e; fs::create_directories(path, e); }
void removeTree(const std::wstring& path) { std::error_code e; fs::remove_all(path, e); }

std::string readText(const std::wstring& path) {
    std::ifstream in(fs::path(path), std::ios::binary);
    std::stringstream buffer; buffer << in.rdbuf(); return buffer.str();
}
bool writeText(const std::wstring& path, const std::string& text) {
    std::wstring part = path + L".part";
    { std::ofstream out(fs::path(part), std::ios::binary | std::ios::trunc); if (!out) return false; out << text; if (!out) return false; }
    return MoveFileExW(part.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

struct Sha256 {
    BCRYPT_ALG_HANDLE algorithm = nullptr; BCRYPT_HASH_HANDLE hash = nullptr;
    Sha256() { BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0); BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0); }
    ~Sha256() { if (hash) BCryptDestroyHash(hash); if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0); }
    void add(const void* data, size_t size) { BCryptHashData(hash, (PUCHAR)data, (ULONG)size, 0); }
    std::string hex() {
        unsigned char digest[32]; BCryptFinishHash(hash, digest, 32, 0);
        static const char* digits = "0123456789abcdef"; std::string out;
        for (unsigned char b : digest) { out += digits[b >> 4]; out += digits[b & 15]; }
        return out;
    }
};
std::string sha256File(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    Sha256 sha; std::vector<char> buffer(1 << 20); DWORD read = 0;
    while (ReadFile(file, buffer.data(), (DWORD)buffer.size(), &read, nullptr) && read) sha.add(buffer.data(), read);
    CloseHandle(file); return sha.hex();
}
std::string sha256Text(const std::string& text) { Sha256 sha; sha.add(text.data(), text.size()); return sha.hex(); }

std::wstring knownFolder(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr; std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &path))) out = path;
    CoTaskMemFree(path); return out;
}

std::wstring randomHex(int bytes) {
    std::vector<unsigned char> data(bytes);
    BCryptGenRandom(nullptr, data.data(), (ULONG)bytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    static const wchar_t* digits = L"0123456789abcdef"; std::wstring out;
    for (unsigned char b : data) { out += digits[b >> 4]; out += digits[b & 15]; }
    return out;
}

std::wstring stripAnsi(const std::string& line) {
    static const std::regex ansi("\x1b\\[[0-9;?]*[A-Za-z]");
    return widen(std::regex_replace(line, ansi, ""));
}

// A tool's .bat needs cmd.exe; /s keeps the outer quotes around the whole command.
std::wstring viaCmd(const std::wstring& batch, const std::wstring& arguments) {
    return L"cmd.exe /d /s /c \"" + quote(batch) + L" " + arguments + L"\"";
}

}  // namespace

// ---- Engine -----------------------------------------------------------------------------------
Engine::Engine() {
    for (const auto& title : stepTitles()) state_.steps.push_back({title});
    job_ = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof limits);
}

Engine::~Engine() {
    cancel();
    if (worker_.joinable()) worker_.join();
    if (job_) CloseHandle(job_);
    if (logFile_) CloseHandle(logFile_);
}

std::vector<std::wstring> Engine::stepTitles() {
    return {T(S::StepCheck), T(S::StepDownload), T(S::StepUnpack), T(S::StepSdk), T(S::StepSources),
            T(S::StepLift), T(S::StepKey), T(S::StepGradle), T(S::StepDeliver)};
}

void Engine::start(const BuildOptions& options) {
    if (worker_.joinable()) worker_.join();
    options_ = options;
    cancel_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_ = EngineSnapshot{};
        for (const auto& title : stepTitles()) state_.steps.push_back({title});
        state_.running = true;
    }
    worker_ = std::thread([this] { run(); });
}

void Engine::cancel() {
    cancel_ = true;
    if (job_) TerminateJobObject(job_, 1);
}

EngineSnapshot Engine::snapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    EngineSnapshot copy = state_;
    if (spanSeconds_ > 0 && copy.current >= 0 && copy.steps[copy.current].state == StepState::Running) {
        double elapsed = double(GetTickCount64() - spanStart_) / 1000.0;
        double estimate = spanFrom_ + (spanTo_ - spanFrom_) * std::min(0.97, elapsed / spanSeconds_);
        copy.steps[copy.current].progress = std::max(copy.steps[copy.current].progress, estimate);
    }
    return copy;
}

void Engine::setSpan(double from, double to, double seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    spanFrom_ = from; spanTo_ = to; spanSeconds_ = seconds; spanStart_ = GetTickCount64();
}

void Engine::setStatus(const std::wstring& text) { std::lock_guard<std::mutex> lock(mutex_); state_.status = text; }

void Engine::setProgress(double value) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_.current >= 0) state_.steps[state_.current].progress = std::clamp(value, 0.0, 1.0);
}

bool Engine::fail(const std::wstring& message) {
    log("BLAD: " + narrow(message));
    std::lock_guard<std::mutex> lock(mutex_);
    if (state_.error.empty()) state_.error = message;
    return false;
}

void Engine::log(const std::string& line) {
    if (!logFile_) return;
    SYSTEMTIME now; GetLocalTime(&now);
    char stamp[32]; std::snprintf(stamp, sizeof stamp, "%02d:%02d:%02d ", now.wHour, now.wMinute, now.wSecond);
    std::string text = stamp + line + "\r\n"; DWORD written = 0;
    WriteFile((HANDLE)logFile_, text.data(), (DWORD)text.size(), &written, nullptr);
}

// Runs one tool hidden, inside the job (cancel and builder exit kill its whole tree), with its
// output going to the log and its last line to the status. Returns the exit code, -1 when cancelled.
int Engine::exec(const std::wstring& commandLine, const std::wstring& directory, const std::string& input) {
    if (cancel_) return -1;
    log("> " + narrow(commandLine));
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE outRead = nullptr, outWrite = nullptr, inRead = nullptr, inWrite = nullptr;
    CreatePipe(&outRead, &outWrite, &inherit, 0); SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    CreatePipe(&inRead, &inWrite, &inherit, 0); SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);

    // Environment: this process's, plus the tools in front of PATH.
    std::map<std::wstring, std::wstring> env;
    if (wchar_t* block = GetEnvironmentStringsW()) {
        for (wchar_t* entry = block; *entry; entry += wcslen(entry) + 1) {
            std::wstring item = entry; size_t at = item.find(L'=', 1);
            if (at != std::wstring::npos) {
                std::wstring key = item.substr(0, at); std::transform(key.begin(), key.end(), key.begin(), ::towupper);
                env[key] = item.substr(at + 1);
            }
        }
        FreeEnvironmentStringsW(block);
    }
    env[L"JAVA_HOME"] = jdk_;
    env[L"ANDROID_HOME"] = sdk_; env[L"ANDROID_SDK_ROOT"] = sdk_;
    env[L"GRADLE_USER_HOME"] = gradleHome_;
    env[L"TMP"] = tmp_; env[L"TEMP"] = tmp_;
    env[L"PCRECOMP"] = pcrecomp_;
    env[L"PYTHONUTF8"] = L"1"; env[L"PYTHONIOENCODING"] = L"utf-8"; env[L"PYTHONDONTWRITEBYTECODE"] = L"1";
    env.erase(L"PYTHONHOME"); env.erase(L"PYTHONPATH"); env.erase(L"_JAVA_OPTIONS"); env.erase(L"NFSU2_EXE_BUILD");
    env[L"PATH"] = git_ + L"\\cmd;" + python_ + L";" + jdk_ + L"\\bin;" + tools_ + L"\\glslang\\bin;" + sdk_ + kNdkShaderTools + L";" + env[L"PATH"];
    std::wstring block;
    for (const auto& [key, value] : env) block += key + L"=" + value + L'\0';
    block += L'\0';

    STARTUPINFOW startup{sizeof startup};
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = outWrite; startup.hStdError = outWrite; startup.hStdInput = inRead;
    PROCESS_INFORMATION process{};
    std::wstring line = commandLine;
    BOOL ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED, block.data(),
                             directory.empty() ? nullptr : directory.c_str(), &startup, &process);
    CloseHandle(outWrite); CloseHandle(inRead);
    if (!ok) {
        CloseHandle(outRead); CloseHandle(inWrite);
        log("CreateProcess failed: " + std::to_string(GetLastError()));
        return -2;
    }
    AssignProcessToJobObject((HANDLE)job_, process.hProcess);
    ResumeThread(process.hThread);
    if (!input.empty()) { DWORD written = 0; WriteFile(inWrite, input.data(), (DWORD)input.size(), &written, nullptr); }
    CloseHandle(inWrite);

    std::string pending; char buffer[4096]; DWORD read = 0;
    auto flush = [&](bool all) {
        size_t start = 0;
        for (size_t i = 0; i < pending.size(); ++i) {
            if (pending[i] == '\n' || pending[i] == '\r') {
                std::string text = pending.substr(start, i - start); start = i + 1;
                if (text.empty()) continue;
                log(text);
                std::wstring clean = stripAnsi(text);
                setStatus(clean);
                if (lineHook_) lineHook_(clean);
            }
        }
        pending.erase(0, start);
        if (all && !pending.empty()) { log(pending); setStatus(stripAnsi(pending)); pending.clear(); }
    };
    while (ReadFile(outRead, buffer, sizeof buffer, &read, nullptr) && read) { pending.append(buffer, read); flush(false); }
    flush(true);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1; GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess); CloseHandle(process.hThread); CloseHandle(outRead);
    log("< exit " + std::to_string((int)code));
    return cancel_ ? -1 : (int)code;
}

bool Engine::step(int index, bool (Engine::*body)()) {
    if (cancel_) return false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.current = index; state_.steps[index].state = StepState::Running; state_.steps[index].progress = -1;
        state_.status.clear();
    }
    log("== " + narrow(stepTitles()[index]));
    bool ok = (this->*body)();
    lineHook_ = nullptr;
    setSpan(0, 0, 0);
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancel_) { state_.steps[index].state = StepState::Failed; return false; }
    state_.steps[index].state = ok ? StepState::Done : StepState::Failed;
    if (ok) state_.steps[index].progress = 1;
    return ok;
}

void Engine::run() {
    const std::wstring& w = options_.workDir;
    tools_ = w + L"\\tools"; cache_ = w + L"\\cache"; src_ = w + L"\\src"; tmp_ = w + L"\\tmp";
    gradleHome_ = w + L"\\gradle"; sdk_ = tools_ + L"\\android-sdk"; jdk_ = tools_ + L"\\jdk";
    python_ = tools_ + L"\\python"; git_ = tools_ + L"\\git";
    port_ = src_ + L"\\nfsu2-recompiled"; pcrecomp_ = src_ + L"\\pcrecomp";
    makeDirs(w); makeDirs(tmp_);
    std::wstring logPath = w + L"\\builder.log";
    logFile_ = CreateFileW(logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (logFile_ == INVALID_HANDLE_VALUE) logFile_ = nullptr;
    { std::lock_guard<std::mutex> lock(mutex_); state_.logPath = logPath; }
    log("==== NFSU2 Android Builder: " + narrow(options_.gameDir) + " -> " + narrow(w));

    using Body = bool (Engine::*)();
    const Body bodies[] = {&Engine::preflight, &Engine::downloadTools, &Engine::unpackTools, &Engine::androidSdk,
                           &Engine::sources, &Engine::lift, &Engine::signingKey, &Engine::gradle, &Engine::deliver};
    bool ok = true;
    for (int i = 0; i < (int)std::size(bodies) && ok; ++i) ok = step(i, bodies[i]);
    removeTree(tmp_ + L"\\signing");

    std::lock_guard<std::mutex> lock(mutex_);
    state_.running = false; state_.finished = true;
    state_.cancelled = cancel_;
    state_.failed = !ok && !cancel_;
    if (state_.failed && state_.error.empty()) state_.error = T(S::ErrorSeeLog);
    log(ok ? "==== OK" : cancel_ ? "==== PRZERWANO" : "==== BLAD");
}

// ---- Steps ------------------------------------------------------------------------------------
bool Engine::preflight() {
    const std::wstring& w = options_.workDir;
    for (wchar_t c : w)
        if (c > 127 || c == L' ') return fail(T(S::ErrorWorkDirName));
    if (w.size() > 40) return fail(T(S::ErrorWorkDirLong));
    std::wstring exe = options_.gameDir + L"\\SPEED2.EXE";
    if (!exists(exe)) return fail(T(S::ErrorNoExe));
    setStatus(T(S::StatusCheckingGame));
    if (!gameExeSupported(options_.gameDir)) return fail(T(S::ErrorWrongExe));
    hasServerDll_ = exists(options_.gameDir + L"\\server.dll");
    if (!hasServerDll_) log("server.dll: brak, hostowanie LAN bedzie niedostepne");

    double needed = diskNeededGb(w, options_.gameDir, options_.bundleData);
    if (needed < 0) return fail(T(S::ErrorDataTooBig));
    if (diskFreeGb(w) < needed) return fail(T(S::ErrorDiskSpace) + std::to_wstring((int)needed + 1) + L" GB");
    return true;
}

bool Engine::gameExeSupported(const std::wstring& gameDir) {
    std::wstring exe = gameDir + L"\\SPEED2.EXE";
    return exists(exe) && sha256File(exe) == kGameExeSha256;
}

std::vector<GameLanguage> gameLanguages(const std::wstring& gameDir) {
    static const GameLanguage all[] = {
        {L"English", L"English UK", L"English"}, {L"Español", L"Spanish", L"Spanish"},
        {L"Français", L"French", L"French"}, {L"Deutsch", L"German", L"German"},
        {L"Italiano", L"Italian", L"Italian"}, {L"Nederlands", L"Dutch", L"Dutch"},
        {L"Svenska", L"Swedish", L"Swedish"}, {L"Dansk", L"Danish", L"Danish"},
        {L"日本語", L"Japanese", L"Japanese"}, {L"한국어", L"Korean", L"Korean"},
        {L"繁體中文", L"Chinese (Traditional)", L"Chinese"},
        {L"ไทย", L"Thai", L"Thailand"}};
    std::vector<GameLanguage> found;
    if (gameDir.empty()) return found;
    for (const auto& language : all) {
        std::wstring bank = gameDir + L"\\LANGUAGES\\" + language.file + L".bin";
        if (!exists(bank)) continue;
        if (language.file == L"English") {
            std::ifstream in(fs::path(bank), std::ios::binary);
            std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (data.find("Serwerem EA") != std::string::npos) { found.push_back({L"Polski", language.name, language.file}); continue; }
        }
        found.push_back(language);
    }
    return found;
}

double Engine::diskNeededGb(const std::wstring& workDir, const std::wstring& gameDir, bool bundleData) {
    // Measured: 5.5 GB for a full first build without game data (SDK and NDK 2.8 GB of it).
    double needed = exists(workDir + L"\\tools\\android-sdk\\ndk") ? 3.0 : 8.0;
    if (bundleData) {
        uint64_t game = 0; std::error_code e;
        for (auto& entry : fs::recursive_directory_iterator(gameDir, e))
            if (entry.is_regular_file(e)) game += entry.file_size(e);
        if (game > 3800ull << 20) return -1;
        needed += 2.0 * game / (1 << 30);
    }
    return needed;
}

double Engine::diskFreeGb(const std::wstring& workDir) {
    ULARGE_INTEGER free{};
    if (!GetDiskFreeSpaceExW((fs::path(workDir).root_path()).c_str(), &free, nullptr, nullptr)) return 0;
    return free.QuadPart / double(1ull << 30);
}

// Only what a build creates (run() and gradle()): a work folder the player pointed at a folder
// holding other files keeps them, and the folder itself goes only when nothing else is left.
uint64_t Engine::removeWorkFiles(const std::wstring& workDir) {
    uint64_t freed = 0; std::error_code e;
    for (const wchar_t* part : {L"tools", L"cache", L"src", L"tmp", L"gradle", L"bundle", L"builder.log"}) {
        fs::path path = fs::path(workDir) / part;
        if (fs::is_directory(path, e)) {
            for (auto& entry : fs::recursive_directory_iterator(path, fs::directory_options::skip_permission_denied, e))
                if (entry.is_regular_file(e)) freed += entry.file_size(e);
        } else if (fs::is_regular_file(path, e)) freed += fs::file_size(path, e);
        fs::remove_all(path, e);
    }
    if (fs::is_empty(workDir, e)) fs::remove(workDir, e);
    return freed;
}

namespace {
// "owner/name" from https://github.com/owner/name(.git), empty for anything else.
std::wstring githubRepo(const std::wstring& url) {
    const std::wstring prefix = L"https://github.com/";
    if (url.rfind(prefix, 0) != 0) return {};
    std::wstring repo = url.substr(prefix.size());
    if (repo.size() > 4 && repo.compare(repo.size() - 4, 4, L".git") == 0) repo.resize(repo.size() - 4);
    return repo;
}

// One GET to the GitHub API; the body, or nothing on any failure. Short timeouts: the builder
// waits for this when it closes.
std::string githubApi(const std::wstring& path) {
    std::string body;
    HINTERNET session = WinHttpOpen(L"NFSU2AndroidBuilder/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (session) WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
    HINTERNET connection = session ? WinHttpConnect(session, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                         WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    DWORD status = 0, size = sizeof status;
    if (request && WinHttpSendRequest(request, L"Accept: application/vnd.github+json\r\n", (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, nullptr) &&
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr) && status == 200) {
        char buffer[16384]; DWORD got = 0;
        while (WinHttpReadData(request, buffer, sizeof buffer, &got) && got && body.size() < (8u << 20)) body.append(buffer, got);
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    if (session) WinHttpCloseHandle(session);
    return body;
}

// The first top-level-looking "key": "string" in a JSON text, unescaped (\n, \", \uXXXX with
// surrogate pairs). Scanned by hand: release notes run to kilobytes, too long for std::regex.
std::wstring jsonString(const std::string& json, const std::string& key) {
    size_t at = json.find("\"" + key + "\"");
    if (at == std::string::npos) return {};
    at = json.find(':', at + key.size() + 2);
    if (at == std::string::npos) return {};
    at = json.find_first_not_of(" \t\r\n", at + 1);
    if (at == std::string::npos || json[at] != '"') return {};
    std::string out;
    auto utf8 = [&out](uint32_t c) {
        if (c < 0x80) out += char(c);
        else if (c < 0x800) { out += char(0xC0 | (c >> 6)); out += char(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { out += char(0xE0 | (c >> 12)); out += char(0x80 | ((c >> 6) & 0x3F)); out += char(0x80 | (c & 0x3F)); }
        else { out += char(0xF0 | (c >> 18)); out += char(0x80 | ((c >> 12) & 0x3F)); out += char(0x80 | ((c >> 6) & 0x3F)); out += char(0x80 | (c & 0x3F)); }
    };
    for (size_t i = at + 1; i < json.size(); ++i) {
        char c = json[i];
        if (c == '"') break;
        if (c != '\\' || i + 1 >= json.size()) { out += c; continue; }
        char e = json[++i];
        switch (e) {
            case 'n': out += '\n'; break;
            case 'r': break;
            case 't': out += '\t'; break;
            case 'b': case 'f': break;
            case 'u': {
                if (i + 4 >= json.size()) break;
                uint32_t code = std::stoul(json.substr(i + 1, 4), nullptr, 16); i += 4;
                if (code >= 0xD800 && code < 0xDC00 && i + 6 < json.size() && json[i + 1] == '\\' && json[i + 2] == 'u') {
                    uint32_t low = std::stoul(json.substr(i + 3, 4), nullptr, 16);
                    if (low >= 0xDC00 && low < 0xE000) { code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00); i += 6; }
                }
                utf8(code); break;
            }
            default: out += e;  // \" \\ \/
        }
    }
    return widen(out);
}
}  // namespace

// Builder releases are tagged builder-vX.Y.Z in the source repository, next to the port's own
// releases. The newest one, with its .exe asset, or an empty version when there is none or
// GitHub cannot be reached.
ReleaseAsset Engine::latestBuilderRelease(const std::wstring& repoUrl) {
    std::wstring repo = githubRepo(repoUrl);
    if (repo.empty()) return {};
    std::string body = githubApi(L"/repos/" + repo + L"/releases?per_page=50");
    // Newest by version, not by list order: "tag_name":"builder-v1.2.3".
    std::wstring best; int bestVersion[3] = {-1, -1, -1};
    std::smatch m; std::regex tag("\"tag_name\"\\s*:\\s*\"builder-v(\\d+)\\.(\\d+)\\.(\\d+)\"");
    for (auto it = body.cbegin(); std::regex_search(it, body.cend(), m, tag); it = m.suffix().first) {
        int v[3] = {std::stoi(m[1]), std::stoi(m[2]), std::stoi(m[3])};
        if (std::lexicographical_compare(bestVersion, bestVersion + 3, v, v + 3)) {
            std::copy(v, v + 3, bestVersion);
            best = std::to_wstring(v[0]) + L"." + std::to_wstring(v[1]) + L"." + std::to_wstring(v[2]);
        }
    }
    if (best.empty()) return {};
    ReleaseAsset asset = releaseAsset(repo, L"builder-v" + best, ".exe");
    asset.version = best;
    return asset;
}

// The first asset of release `tag` whose name ends in `suffix`, with its download address, size
// and the SHA-256 GitHub computed on upload ("digest": "sha256:..."). The fields of one asset
// follow its "name" in the API's order: size, digest, browser_download_url.
ReleaseAsset Engine::releaseAsset(const std::wstring& repo, const std::wstring& tag, const std::string& suffix) {
    std::string body = githubApi(L"/repos/" + repo + L"/releases/tags/" + tag);
    ReleaseAsset asset;
    asset.notes = jsonString(body, "body");
    std::smatch m;
    std::regex name("\"name\"\\s*:\\s*\"([^\"]+)\"");
    for (auto it = body.cbegin(); std::regex_search(it, body.cend(), m, name); it = m.suffix().first) {
        std::string file = m[1];
        if (file.size() < suffix.size() || file.compare(file.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
        std::string rest(m.suffix().first, body.cend());
        rest = rest.substr(0, std::min<size_t>(rest.size(), rest.find("\"browser_download_url\"") + 600));
        std::smatch f;
        if (std::regex_search(rest, f, std::regex("\"size\"\\s*:\\s*(\\d+)"))) asset.size = std::stoull(f[1]);
        if (std::regex_search(rest, f, std::regex("\"digest\"\\s*:\\s*\"sha256:([0-9a-f]{64})\""))) asset.sha256 = f[1];
        if (std::regex_search(rest, f, std::regex("\"browser_download_url\"\\s*:\\s*\"([^\"]+)\""))) asset.url = widen(f[1]);
        break;
    }
    return asset;
}

// Downloads `url` to `path` and keeps it only when its SHA-256 is `sha256`. progress gets 0..1.
bool Engine::downloadVerified(const std::wstring& url, const std::wstring& path, const std::string& sha256,
                              uint64_t size, const std::function<void(double)>& progress) {
    if (sha256.size() != 64) return false;
    HINTERNET session = WinHttpOpen(L"NFSU2AndroidBuilder/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof redirect);
    URL_COMPONENTS parts{sizeof parts};
    wchar_t host[256], urlPath[2048];
    parts.lpszHostName = host; parts.dwHostNameLength = 256; parts.lpszUrlPath = urlPath; parts.dwUrlPathLength = 2048;
    bool ok = WinHttpCrackUrl(url.c_str(), 0, 0, &parts);
    HINTERNET connection = ok ? WinHttpConnect(session, host, parts.nPort, 0) : nullptr;
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", urlPath, nullptr, WINHTTP_NO_REFERER,
                                                         WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    DWORD status = 0, statusSize = sizeof status;
    ok = request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
         WinHttpReceiveResponse(request, nullptr) &&
         WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &statusSize, nullptr) && status == 200;
    if (ok) {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        ok = file != INVALID_HANDLE_VALUE;
        Sha256 sha; std::vector<char> buffer(1 << 18); DWORD got = 0; uint64_t bytes = 0;
        while (ok && WinHttpReadData(request, buffer.data(), (DWORD)buffer.size(), &got) && got) {
            DWORD written = 0;
            ok = WriteFile(file, buffer.data(), got, &written, nullptr) && written == got;
            sha.add(buffer.data(), got); bytes += got;
            if (progress && size) progress(std::min(1.0, double(bytes) / double(size)));
        }
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        ok = ok && sha.hex() == sha256;
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

bool Engine::downloadTools() {
    makeDirs(cache_);
    double total = 0, done = 0;
    for (const auto& d : kDownloads) total += d.megabytes;
    HINTERNET session = WinHttpOpen(L"NFSU2AndroidBuilder/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return fail(T(S::ErrorNetwork));
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof redirect);
    bool ok = true;
    for (const auto& d : kDownloads) {
        if (cancel_) { ok = false; break; }
        std::wstring target = cache_ + L"\\" + d.file;
        if (exists(target) && sha256File(target) == d.sha256) { done += d.megabytes; setProgress(done / total); continue; }
        setStatus(d.file);
        log("GET " + narrow(d.url));
        URL_COMPONENTS parts{sizeof parts};
        wchar_t host[256], path[2048];
        parts.lpszHostName = host; parts.dwHostNameLength = 256; parts.lpszUrlPath = path; parts.dwUrlPathLength = 2048;
        WinHttpCrackUrl(d.url, 0, 0, &parts);
        HINTERNET connection = WinHttpConnect(session, host, parts.nPort, 0);
        HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
        bool sent = request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                    WinHttpReceiveResponse(request, nullptr);
        DWORD status = 0, size = sizeof status;
        if (sent) WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr);
        if (!sent || status != 200) {
            if (request) WinHttpCloseHandle(request);
            if (connection) WinHttpCloseHandle(connection);
            ok = fail(T(S::ErrorDownload) + d.file + L" (HTTP " + std::to_wstring(status) + L")");
            break;
        }
        std::wstring part = target + L".part";
        HANDLE file = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        Sha256 sha; std::vector<char> buffer(1 << 18); DWORD got = 0; double bytes = 0;
        while (!cancel_ && WinHttpReadData(request, buffer.data(), (DWORD)buffer.size(), &got) && got) {
            DWORD written = 0; WriteFile(file, buffer.data(), got, &written, nullptr); sha.add(buffer.data(), got);
            bytes += got;
            setProgress((done + std::min(bytes / (1 << 20), d.megabytes)) / total);
        }
        CloseHandle(file);
        WinHttpCloseHandle(request); WinHttpCloseHandle(connection);
        if (cancel_) { ok = false; break; }
        std::string hash = sha.hex();
        if (hash != d.sha256) {
            DeleteFileW(part.c_str());
            ok = fail(T(S::ErrorChecksum) + d.file);
            break;
        }
        MoveFileExW(part.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING);
        done += d.megabytes; setProgress(done / total);
        log("OK " + narrow(d.file) + " sha256 " + hash);
    }
    WinHttpCloseHandle(session);
    return ok;
}

bool Engine::unpackTools() {
    std::wstring tar = knownFolder(FOLDERID_System) + L"\\tar.exe";
    if (!exists(tar)) return fail(T(S::ErrorNoTar));
    // One tool: a folder written next to the target, swapped in whole, stamped with its archive's hash.
    auto unpack = [&](int download, const std::wstring& target, const std::function<bool(const std::wstring&)>& finish) {
        const auto& d = kDownloads[download];
        std::wstring stamp = target + L"\\.builder-ok";
        if (readText(stamp) == d.sha256) return true;
        setStatus(d.file);
        std::wstring part = target + L".part";
        removeTree(part); makeDirs(part);
        if (exec(quote(tar) + L" -xf " + quote(cache_ + L"\\" + d.file) + L" -C " + quote(part), L"") != 0)
            return fail(T(S::ErrorUnpack) + d.file);
        if (finish && !finish(part)) return fail(T(S::ErrorUnpack) + d.file);
        removeTree(target); makeDirs(fs::path(target).parent_path().wstring());
        std::error_code e; fs::rename(part, target, e);
        if (e) return fail(T(S::ErrorUnpack) + d.file);
        return writeText(stamp, d.sha256);
    };
    // Archives with one top folder: its content becomes the tool's folder.
    auto lift = [](const std::wstring& part) {
        std::vector<fs::path> entries; std::error_code e;
        for (auto& entry : fs::directory_iterator(part, e)) entries.push_back(entry.path());
        if (entries.size() != 1 || !fs::is_directory(entries[0])) return false;
        fs::path inner = fs::path(part).parent_path() / (fs::path(part).filename().wstring() + L".inner");
        fs::remove_all(inner, e); fs::rename(entries[0], inner, e); if (e) return false;
        fs::remove_all(part, e); fs::rename(inner, part, e); return !e;
    };
    setProgress(0);
    if (!unpack(kGit, git_, nullptr)) return false;
    setProgress(0.15);
    // Python: the embeddable build reads its paths from python312._pth; without that file it is a
    // regular interpreter (stdlib from python312.zip, site-packages under Lib) the scripts can use.
    if (!unpack(kPython, python_, [&](const std::wstring& part) {
            std::error_code e; fs::remove(fs::path(part) / L"python312._pth", e);
            std::wstring site = part + L"\\Lib\\site-packages"; makeDirs(site);
            for (int wheel : {kCapstone, kPefile})
                if (exec(quote(tar) + L" -xf " + quote(cache_ + L"\\" + kDownloads[wheel].file) + L" -C " + quote(site), L"") != 0) return false;
            return true;
        })) return false;
    // The wheels belong to the Python folder: a new wheel means a new Python stamp.
    setProgress(0.3);
    if (!unpack(kJdk, jdk_, lift)) return false;
    setProgress(0.7);
    if (!unpack(kCmdline, sdk_ + L"\\cmdline-tools\\latest", lift)) return false;
    setProgress(0.95);
    // glslang ships its validator as glslang.exe; DXVK's shader script calls glslangValidator.
    return unpack(kGlslang, tools_ + L"\\glslang", [](const std::wstring& part) {
        return CopyFileW((part + L"\\bin\\glslang.exe").c_str(), (part + L"\\bin\\glslangValidator.exe").c_str(), FALSE) != 0;
    });
}

bool Engine::androidSdk() {
    std::wstring stamp = sdk_ + L"\\.builder-packages";
    if (readText(stamp) == narrow(kSdkPackages) && exists(sdk_ + L"\\ndk\\28.2.13676358")) return true;
    if (!options_.sdkLicenseAccepted) return fail(T(S::ErrorLicense));
    std::wstring manager = sdk_ + L"\\cmdline-tools\\latest\\bin\\sdkmanager.bat";
    std::string yes; for (int i = 0; i < 40; ++i) yes += "y\n";
    setStatus(T(S::StatusLicenses));
    if (exec(viaCmd(manager, L"--sdk_root=" + quote(sdk_) + L" --licenses"), sdk_, yes) != 0) return fail(T(S::ErrorSdk));
    static const std::wregex percent(L"(\\d+)%");
    lineHook_ = [&](const std::wstring& line) {
        std::wsmatch match;
        if (std::regex_search(line, match, percent)) setProgress(std::stoi(match[1]) / 100.0);
    };
    if (exec(viaCmd(manager, L"--sdk_root=" + quote(sdk_) + L" --install " + kSdkPackages), sdk_) != 0) return fail(T(S::ErrorSdk));
    return writeText(stamp, narrow(kSdkPackages));
}

bool Engine::sources() {
    std::wstring gitExe = quote(git_ + L"\\cmd\\git.exe");
    std::wstring identity = L" -c user.name=builder -c user.email=builder@localhost -c core.autocrlf=false ";
    // One repository at one commit: fetched shallow when remote, checked out detached.
    auto checkout = [&](const std::wstring& dir, const std::wstring& url, const std::wstring& ref) {
        if (!exists(dir + L"\\.git")) {
            removeTree(dir); makeDirs(dir);
            if (exec(gitExe + identity + L"init -q", dir) != 0) return false;
            if (exec(gitExe + L" config core.autocrlf false", dir) != 0) return false;
            if (exec(gitExe + L" remote add origin " + quote(url), dir) != 0) return false;
        } else if (exec(gitExe + L" remote set-url origin " + quote(url), dir) != 0) return false;
        bool remote = url.rfind(L"http", 0) == 0;
        if (exec(gitExe + identity + L"fetch -q " + (remote ? L"--depth 1 " : L"") + L"origin " + quote(ref), dir) != 0) return false;
        return exec(gitExe + identity + L"checkout -q --force --detach FETCH_HEAD", dir) == 0;
    };
    setStatus(options_.sourceRepo);
    if (!checkout(port_, options_.sourceRepo, options_.sourceRef)) return fail(T(S::ErrorSources));
    if (exec(gitExe + identity + L"submodule update --init --recursive --force", port_) != 0) return fail(T(S::ErrorSources));
    setProgress(0.3);
    // The patch set comes with the port: rebuild pcrecomp whenever it changes.
    std::vector<fs::path> patches; std::error_code e;
    for (auto& entry : fs::directory_iterator(port_ + L"\\patches\\pcrecomp", e))
        if (entry.path().extension() == L".patch") patches.push_back(entry.path());
    std::sort(patches.begin(), patches.end());
    std::string key = narrow(kPcrecompCommit);
    for (auto& patch : patches) key += sha256File(patch.wstring());
    key = sha256Text(key);
    std::wstring stamp = src_ + L"\\.pcrecomp-ok";
    if (readText(stamp) != key || !exists(pcrecomp_ + L"\\runtime")) {
        setStatus(kPcrecompUrl);
        removeTree(pcrecomp_);
        if (!checkout(pcrecomp_, kPcrecompUrl, kPcrecompCommit)) return fail(T(S::ErrorSources));
        std::wstring list; for (auto& patch : patches) list += L" " + quote(patch.wstring());
        if (exec(gitExe + identity + L"am -q" + list, pcrecomp_) != 0) return fail(T(S::ErrorPatches));
        if (!writeText(stamp, key)) return fail(T(S::ErrorSources));
    }
    setProgress(0.6);
    // DXVK: the pinned source, prepared for Android and with its built-in shaders compiled. The
    // stamp is the preparation script's hash, the same check the port's CMake makes.
    std::wstring dxvk = src_ + L"\\dxvk-native", prepared = port_ + L"\\build\\dxvk-source";
    std::string prepareHash = sha256File(port_ + L"\\ports\\dxvk_android\\prepare.py");
    std::string shadersHash = sha256File(port_ + L"\\ports\\dxvk_android\\shaders.py");
    std::wstring dxvkStamp = prepared + L"\\.builder-ok";
    if (readText(dxvkStamp) != prepareHash + shadersHash) {
        setStatus(kDxvkUrl);
        if (!checkout(dxvk, kDxvkUrl, kDxvkCommit)) return fail(T(S::ErrorSources));
        removeTree(prepared);
        std::wstring python = quote(python_ + L"\\python.exe");
        if (exec(python + L" ports\\dxvk_android\\prepare.py " + quote(dxvk) + L" " + quote(prepared), port_) != 0) return fail(T(S::ErrorDxvk));
        if (exec(python + L" ports\\dxvk_android\\shaders.py " + quote(prepared), port_) != 0) return fail(T(S::ErrorDxvk));
        if (!writeText(dxvkStamp, prepareHash + shadersHash)) return fail(T(S::ErrorDxvk));
    }
    std::smatch match; std::string gradleFile = readText(port_ + L"\\android\\app\\build.gradle");
    if (std::regex_search(gradleFile, match, std::regex("versionName\\s+'([^']+)'"))) versionName_ = widen(match[1]);
    return true;
}

bool Engine::lift() {
    std::wstring python = quote(python_ + L"\\python.exe");
    std::wstring head = port_ + L"\\.git\\HEAD";
    std::string key = sha256Text(std::string(kGameExeSha256) + readText(head) + readText(src_ + L"\\.pcrecomp-ok") +
                                 (hasServerDll_ ? sha256File(options_.gameDir + L"\\server.dll") : std::string()));
    std::wstring stamp = port_ + L"\\work\\.lift-ok";
    if (readText(stamp) == key && exists(port_ + L"\\src\\recomp\\gen\\recomp_dispatch.c")) return true;
    makeDirs(port_ + L"\\work");
    DeleteFileW(stamp.c_str());
    std::wstring exe = options_.gameDir + L"\\SPEED2.EXE";
    std::vector<std::pair<std::wstring, std::wstring>> commands = {
        {T(S::StatusNormalize), L"scripts\\normalize_exe.py " + quote(exe) + L" work\\SPEED2.analysis.exe"},
        {T(S::StatusSeeds), quote(pcrecomp_ + L"\\tools\\cpp\\vtable_scan.py") + L" work\\SPEED2.analysis.exe --seeds work\\vtable_seeds.json"},
        {T(S::StatusSeeds), quote(pcrecomp_ + L"\\tools\\cpp\\rtti.py") + L" work\\SPEED2.analysis.exe --seeds work\\rtti_seeds.json"},
        {T(S::StatusSeeds), L"scripts\\merge_seeds.py work\\seeds_all.json work\\vtable_seeds.json work\\rtti_seeds.json"},
        {T(S::StatusCatalog), L"scripts\\run_lift.py catalog work\\SPEED2.analysis.exe work\\seeds_all.json work\\catalog.json"},
        {T(S::StatusLift), L"scripts\\run_lift.py lift work\\SPEED2.analysis.exe work\\catalog.json src\\recomp\\gen"},
    };
    removeTree(port_ + L"\\src\\recomp\\gen_server");
    if (hasServerDll_) {
        commands.push_back({T(S::StatusServer), L"scripts\\prepare_module.py " + quote(options_.gameDir + L"\\server.dll") +
                                                    L" 0x00A00000 work\\server.analysis.dll work\\server_seeds.json"});
        commands.push_back({T(S::StatusServer), L"scripts\\run_lift.py catalog work\\server.analysis.dll work\\server_seeds.json work\\server_catalog.json"});
        commands.push_back({T(S::StatusServer), L"scripts\\run_lift.py lift work\\server.analysis.dll work\\server_catalog.json src\\recomp\\gen_server --prefix server_"});
    }
    // Share of the step per command, in seconds measured on a full build: the function catalog prints
    // nothing until it ends (about 200 s), the lift counts "N/M lifted" (about 75 s), the rest take seconds.
    std::vector<double> weights = {1, 1, 1, 1, 200, 75, 2, 10, 10};
    weights.resize(commands.size());
    double total = 0; for (double w : weights) total += w;
    double done = 0;
    for (size_t i = 0; i < commands.size(); ++i) {
        double from = done / total, to = (done + weights[i]) / total;
        done += weights[i];
        setProgress(from);
        setSpan(from, to, weights[i]);
        lineHook_ = [this, from, to](const std::wstring& text) {
            unsigned long n = 0, m = 0;
            if (text.find(L"lifted") != std::wstring::npos && swscanf_s(text.c_str(), L"[*] %lu/%lu", &n, &m) == 2 && m)
                setProgress(from + (to - from) * double(n) / double(m));
        };
        setStatus(commands[i].first);
        if (exec(python + L" " + commands[i].second, port_) != 0) {
            if (i >= 6) {  // server.dll: the game still builds, without LAN hosting
                log("server.dll nie przelozyl sie, buduje bez hostowania LAN");
                removeTree(port_ + L"\\src\\recomp\\gen_server");
                break;
            }
            return fail(T(S::ErrorLift));
        }
    }
    return writeText(stamp, key);
}

bool Engine::signingKey() {
    keyDir_ = keyFolderIn(knownFolder(FOLDERID_Documents));
    makeDirs(keyDir_);
    std::wstring store = keyDir_ + L"\\nfsu2-release.jks", password = keyDir_ + L"\\nfsu2-release.password";
    std::wstring keytool = quote(jdk_ + L"\\bin\\keytool.exe");
    std::wstring work = tmp_ + L"\\signing"; removeTree(work); makeDirs(work);
    if (exists(store) != exists(password)) return fail(T(S::ErrorKeyHalf) + keyDir_);
    if (!exists(store)) {
        setStatus(T(S::StatusNewKey));
        std::wstring secret = randomHex(24);
        if (!writeText(work + L"\\password", narrow(secret))) return fail(T(S::ErrorKey));
        // A fixed name in the certificate: the Windows account name put there before travelled with every
        // APK the player shared. Keys made that way keep working; only new ones change.
        std::wstring user = L"Player";
        std::wstring created = work + L"\\new.jks";
        if (exec(keytool + L" -genkeypair -keystore " + quote(created) + L" -storetype PKCS12 -alias nfsu2 -keyalg RSA -keysize 2048"
                 L" -validity 10950 -storepass:file " + quote(work + L"\\password") + L" -keypass:file " + quote(work + L"\\password") +
                 L" -dname \"CN=NFSU2 Android, OU=" + std::wstring(user) + L"\"", work) != 0)
            return fail(T(S::ErrorKey));
        // The password first: a keystore without it would be useless.
        if (!writeText(password, narrow(secret))) return fail(T(S::ErrorKey));
        if (!CopyFileW(created.c_str(), (store + L".part").c_str(), FALSE) ||
            !MoveFileExW((store + L".part").c_str(), store.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return fail(T(S::ErrorKey));
        writeText(keyDir_ + L"\\" + T(S::KeyReadmeName), narrow(T(S::KeyReadme)));
        log("nowy klucz: " + narrow(store));
    }
    // The build reads a copy in the work folder (an ASCII path), never the Documents original.
    std::string secret = readText(password);
    while (!secret.empty() && (secret.back() == '\n' || secret.back() == '\r' || secret.back() == ' ')) secret.pop_back();
    std::wstring copy = work + L"\\key.jks";
    if (!CopyFileW(store.c_str(), copy.c_str(), FALSE)) return fail(T(S::ErrorKey));
    if (!writeText(work + L"\\password", secret)) return fail(T(S::ErrorKey));
    if (exec(keytool + L" -list -keystore " + quote(copy) + L" -storepass:file " + quote(work + L"\\password") + L" -alias nfsu2", work) != 0)
        return fail(T(S::ErrorKeyPassword) + keyDir_);
    std::string properties = "storeFile=" + narrow(forward(copy)) + "\nstorePassword=" + secret +
                             "\nkeyAlias=nfsu2\nkeyPassword=" + secret + "\n";
    return writeText(work + L"\\signing.properties", properties);
}

// The player's icon replaces the port's in the work copy only (the next checkout restores it):
// the full picture as icono.png, a 432x432 adaptive-icon foreground filling the mask, and the
// background colour taken from the picture's edge, as the port's own icon is made.
bool Engine::applyIcon() {
    using Microsoft::WRL::ComPtr;
    std::wstring res = port_ + L"\\android\\app\\src\\main\\res";
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IWICImagingFactory> wic; ComPtr<IWICBitmapDecoder> decoder; ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateDecoderFromFilename(options_.iconPath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)))
        return fail(T(S::ErrorIcon));
    UINT width = 0, height = 0; frame->GetSize(&width, &height);
    if (width < 48 || height < 48) return fail(T(S::ErrorIcon));
    auto save = [&](const std::wstring& path, UINT size, std::vector<uint8_t>* pixels) {
        ComPtr<IWICBitmapScaler> scaler; ComPtr<IWICFormatConverter> converter;
        if (FAILED(wic->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(frame.Get(), size, size, WICBitmapInterpolationModeHighQualityCubic)) ||
            FAILED(wic->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
            return false;
        if (pixels) { pixels->resize(size_t(size) * size * 4); if (FAILED(converter->CopyPixels(nullptr, size * 4, (UINT)pixels->size(), pixels->data()))) return false; }
        ComPtr<IWICStream> stream; ComPtr<IWICBitmapEncoder> encoder; ComPtr<IWICBitmapFrameEncode> out;
        return SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
               SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
               SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&out, nullptr)) &&
               SUCCEEDED(out->Initialize(nullptr)) && SUCCEEDED(out->WriteSource(converter.Get(), nullptr)) &&
               SUCCEEDED(out->Commit()) && SUCCEEDED(encoder->Commit());
    };
    std::vector<uint8_t> pixels;
    if (!save(res + L"\\drawable\\icono.png", std::min<UINT>(1024, std::min(width, height)), nullptr) ||
        !save(res + L"\\drawable-nodpi\\ic_launcher_foreground.png", 432, &pixels))
        return fail(T(S::ErrorIcon));
    double sum[3] = {}; int count = 0;
    for (int y = 0; y < 432; ++y)
        for (int x = 0; x < 432; ++x)
            if (x < 6 || y < 6 || x >= 426 || y >= 426) {
                const uint8_t* p = &pixels[(size_t(y) * 432 + x) * 4];
                for (int c = 0; c < 3; ++c) sum[c] += p[c];
                ++count;
            }
    char colour[16]; std::snprintf(colour, sizeof colour, "#FF%02X%02X%02X", int(sum[2] / count), int(sum[1] / count), int(sum[0] / count));
    std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<resources>\n    <color name=\"ic_launcher_background\">" +
                      std::string(colour) + "</color>\n</resources>\n";
    if (!writeText(res + L"\\values\\ic_launcher_colors.xml", xml)) return fail(T(S::ErrorIcon));
    log("ikona: " + narrow(options_.iconPath) + " tlo " + colour);
    return true;
}

bool Engine::gradle() {
    std::wstring android = port_ + L"\\android";
    if (!options_.iconPath.empty() && !applyIcon()) return false;
    if (!writeText(android + L"\\local.properties", "sdk.dir=" + narrow(forward(sdk_)) + "\n")) return fail(T(S::ErrorGradle));
    std::wstring extra;
    if (options_.bundleData) {
        setStatus(T(S::StatusBundle));
        std::wstring bundle = options_.workDir + L"\\bundle";
        if (exec(quote(python_ + L"\\python.exe") + L" scripts\\stage_bundle_data.py " + quote(options_.gameDir) + L" " + quote(bundle), port_) != 0)
            return fail(T(S::ErrorBundle));
        extra = L" -PnfsBundleData=" + quote(forward(bundle));
    }
    // The player's own Lossless.dll goes into the APK (the frame generator's shaders come from it).
    if (!options_.losslessDll.empty()) {
        if (!exists(options_.losslessDll)) return fail(T(S::ErrorLossless));
        extra += L" -PnfsLosslessDll=" + quote(forward(options_.losslessDll));
    }
    // The game's language chosen in the builder; without it the APK follows the phone's language.
    if (!options_.gameLanguage.empty()) extra += L" -PnfsGameLanguage=" + quote(options_.gameLanguage);
    std::wstring arguments = L"assembleRelease --no-daemon --console=plain -PnfsSigning=" +
                             quote(forward(tmp_ + L"\\signing\\signing.properties")) + extra +
                             (options_.diagnostics ? L" -PnfsDiagnostics=ON" : L"");
    // Gradle prints no compile progress: count the object files this run wrote against the
    // ones build.ninja (written by the CMake configure) lists.
    std::atomic<bool> building{true};
    auto started = fs::file_time_type::clock::now();
    std::thread watcher([&] {
        while (building) {
            std::error_code e; fs::path ninja; fs::file_time_type newest{};
            for (auto it = fs::recursive_directory_iterator(android + L"\\app\\.cxx", e); !e && it != fs::recursive_directory_iterator(); it.increment(e))
                if (it->path().filename() == L"build.ninja" && it->last_write_time(e) > newest) { newest = it->last_write_time(e); ninja = it->path(); }
            if (!ninja.empty()) {
                std::ifstream in(ninja); std::string line; size_t total = 0, done = 0;
                while (std::getline(in, line)) if (line.rfind("build ", 0) == 0 && line.find(".o:") != std::string::npos) ++total;
                for (auto it = fs::recursive_directory_iterator(ninja.parent_path(), e); !e && it != fs::recursive_directory_iterator(); it.increment(e))
                    if (it->path().extension() == L".o" && it->last_write_time(e) >= started) ++done;
                if (total) setProgress(0.95 * std::min(1.0, double(done) / total));
            }
            for (int i = 0; i < 20 && building; ++i) Sleep(100);
        }
    });
    int code = exec(viaCmd(android + L"\\gradlew.bat", arguments), android);
    building = false; watcher.join();
    if (code != 0) return fail(T(S::ErrorGradle));
    apkBuilt_ = android + L"\\app\\build\\outputs\\apk\\release\\app-release.apk";
    if (!exists(apkBuilt_)) return fail(T(S::ErrorGradle));
    return true;
}

bool Engine::deliver() {
    std::wstring apksigner = sdk_ + L"\\build-tools\\35.0.0\\apksigner.bat";
    if (exec(viaCmd(apksigner, L"verify --print-certs " + quote(apkBuilt_)), tmp_) != 0) return fail(T(S::ErrorVerify));
    std::wstring folder = knownFolder(FOLDERID_Documents) + L"\\NFSU2 Android";
    makeDirs(folder);
    std::wstring name = L"NFSU2-Android-" + (versionName_.empty() ? std::wstring(L"build") : versionName_) +
                        (options_.bundleData ? L"-full" : L"") + (options_.losslessDll.empty() ? L"" : L"-lsfg") +
                        (options_.diagnostics ? L"-diagnostics" : L"") + L".apk";
    std::wstring target = folder + L"\\" + name;
    if (!CopyFileW(apkBuilt_.c_str(), (target + L".part").c_str(), FALSE) ||
        !MoveFileExW((target + L".part").c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return fail(T(S::ErrorDeliver));
    std::lock_guard<std::mutex> lock(mutex_);
    state_.apkPath = target;
    state_.diagnostics = options_.diagnostics;
    return true;
}
