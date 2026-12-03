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
    struct Thread { std::string name; unsigned long long run = 0, wait = 0, dRun = 0, dWait = 0; bool seen = false; };
    std::unordered_map<int, Thread> threads_;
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
    void sample() {
        for (auto& entry : threads_) entry.second.seen = false;
        DIR* dir = opendir("/proc/self/task");
        if (!dir) return;
        char path[64], text[96];
        while (dirent* item = readdir(dir)) {
            if (item->d_name[0] < '0' || item->d_name[0] > '9') continue;
            int tid = std::atoi(item->d_name);
            std::snprintf(path, sizeof path, "/proc/self/task/%d/schedstat", tid);
            if (!readFile(path, text, sizeof text)) continue;
            unsigned long long run = 0, wait = 0;
            if (std::sscanf(text, "%llu %llu", &run, &wait) != 2) continue;
            auto found = threads_.find(tid);
            bool fresh = found == threads_.end();
            Thread& thread = threads_[tid];
            if (fresh) {
                std::snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
                thread.name = readFile(path, text, sizeof text) ? std::string(text, strcspn(text, "\n")) : std::to_string(tid);
                thread.dRun = thread.dWait = 0;
            } else {
                thread.dRun = run - thread.run;
                thread.dWait = wait - thread.wait;
            }
            thread.run = run; thread.wait = wait; thread.seen = true;
            // A renamed thread (pthread_setname_np after it started): pick the new name up now and then.
            if (!fresh && (run & 0x3f) == 0) {
                std::snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
                if (readFile(path, text, sizeof text)) thread.name.assign(text, strcspn(text, "\n"));
            }
        }
        closedir(dir);
        for (auto it = threads_.begin(); it != threads_.end();) it = it->second.seen ? std::next(it) : threads_.erase(it);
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
