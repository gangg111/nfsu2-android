// Per-thread CPU and run-queue time of this process, from the kernel's /proc/self/task/<tid>/schedstat
// (time on a CPU, time runnable but waiting for one, in ns). Diagnostic builds sample it once per
// presented frame, so a frame that missed the display can say which threads (guest, DXVK, frame
// generator, audio) ran in it and which ones waited for a core. The phone's system tracing did not
// save a trace, and game.log showed the render thread waiting 16-22 ms a frame that no guest thread
// held the machine for (test 10, December 2026).
#pragma once
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

class ThreadSchedStats {
    // schedstat stays open and is re-read with pread; the thread list is rescanned every 60 samples.
    // Opening every thread's file each frame cost 4.8% of the render thread in an MW race on a
    // Galaxy A22 (simpleperf call graph, openat alone 3.1%).
    struct Thread { std::string name; unsigned long long run = 0, wait = 0, dRun = 0, dWait = 0; bool seen = false, read = false; int fd = -1; };
    std::unordered_map<int, Thread> threads_;
    unsigned samples_ = 0;
    static void forget(Thread& thread) { if (thread.fd >= 0) close(thread.fd); thread.fd = -1; }
    static bool readFile(const char* path, char* text, size_t size) {
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        ssize_t n = read(fd, text, size - 1);
        close(fd);
        if (n <= 0) return false;
        text[n] = 0;
        return true;
    }
public:
    /** Reads every thread of the process; the deltas cover the time since the previous call. */
    ThreadSchedStats() = default;
    ThreadSchedStats(const ThreadSchedStats&) = delete;
    ThreadSchedStats& operator=(const ThreadSchedStats&) = delete;
    ~ThreadSchedStats() { for (auto& entry : threads_) forget(entry.second); }
    void sample() {
        char path[64], text[96];
        if (samples_++ % 60 == 0) {
            for (auto& entry : threads_) entry.second.seen = false;
            if (DIR* dir = opendir("/proc/self/task")) {
                while (dirent* item = readdir(dir)) {
                    if (item->d_name[0] < '0' || item->d_name[0] > '9') continue;
                    int tid = std::atoi(item->d_name);
                    Thread& thread = threads_[tid];
                    thread.seen = true;
                    if (thread.fd >= 0) continue;
                    std::snprintf(path, sizeof path, "/proc/self/task/%d/schedstat", tid);
                    thread.fd = open(path, O_RDONLY | O_CLOEXEC);
                    std::snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
                    thread.name = readFile(path, text, sizeof text) ? std::string(text, strcspn(text, "\n")) : std::to_string(tid);
                }
                closedir(dir);
            }
            for (auto it = threads_.begin(); it != threads_.end();)
                if (it->second.seen && it->second.fd >= 0) ++it; else { forget(it->second); it = threads_.erase(it); }
        }
        for (auto it = threads_.begin(); it != threads_.end();) {
            Thread& thread = it->second;
            ssize_t n = pread(thread.fd, text, sizeof text - 1, 0);
            unsigned long long run = 0, wait = 0;
            if (n <= 0 || (text[n] = 0, std::sscanf(text, "%llu %llu", &run, &wait) != 2)) { forget(thread); it = threads_.erase(it); continue; }   // the thread ended
            if (thread.read) { thread.dRun = run - thread.run; thread.dWait = wait - thread.wait; }
            else thread.dRun = thread.dWait = 0;
            // A renamed thread (pthread_setname_np after it started): pick the new name up now and then.
            if (thread.read && (run & 0x3f) == 0) {
                std::snprintf(path, sizeof path, "/proc/self/task/%d/comm", it->first);
                if (readFile(path, text, sizeof text)) thread.name.assign(text, strcspn(text, "\n"));
            }
            thread.run = run; thread.wait = wait; thread.read = true;
            ++it;
        }
    }
    /** The busiest threads of the last interval: "name run/wait ms", most CPU plus run-queue wait first. */
    std::string busiest(unsigned count) const {
        std::vector<const Thread*> order;
        unsigned long long total = 0, waited = 0;
        for (auto& entry : threads_) { order.push_back(&entry.second); total += entry.second.dRun; waited += entry.second.dWait; }
        std::sort(order.begin(), order.end(), [](const Thread* a, const Thread* b) { return a->dRun + a->dWait > b->dRun + b->dWait; });
        char text[96];
        std::snprintf(text, sizeof text, "process CPU %.1f ms, waiting for a core %.1f ms;", total / 1e6, waited / 1e6);
        std::string result = text;
        for (size_t i = 0; i < order.size() && i < count; ++i) {
            if (!order[i]->dRun && !order[i]->dWait) break;
            std::snprintf(text, sizeof text, " %s %.1f/%.1f", order[i]->name.c_str(), order[i]->dRun / 1e6, order[i]->dWait / 1e6);
            result += text;
        }
        return result;
    }
};
