// The worker that runs tests: exit codes, the time limit, Stop, and the programs a job started. The test is its own child program:
//   mkqa_runner_test --child <exit code|hang|crash>
#include "Runner.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <csignal>
#endif

namespace {

using mkqa::tool::Runner;
using Clock = std::chrono::steady_clock;

int g_failed = 0;
#define CHECK(x)                                                     \
    do {                                                             \
        if (!(x)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
            ++g_failed;                                              \
        }                                                            \
    } while (0)

void pause(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

int child(const char* what) {
    std::printf("child %s\n", what);
    std::fflush(stdout);
    if (std::strcmp(what, "hang") == 0)
        for (;;) pause(1000);
    if (std::strcmp(what, "crash") == 0) std::abort();
    return std::atoi(what);
}

// The next count finished jobs, or fewer after 20 s
std::vector<Runner::Job> finished(Runner& runner, size_t count) {
    std::vector<Runner::Job> all;
    for (int i = 0; i < 1000 && all.size() < count; ++i) {
        for (Runner::Job& j : runner.takeFinished()) all.push_back(std::move(j));
        pause(20);
    }
    return all;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--child") == 0) return child(argv[2]);
    const std::string self = argv[0];
    const auto args = [&](const char* what) { return std::vector<std::string>{self, "--child", what}; };
    {
        Runner runner;
        runner.add(args("0"));
        runner.add(args("3"));
        runner.add(args("crash"));
        runner.add({"no-such-program-here"});
        const std::vector<Runner::Job> jobs = finished(runner, 4);
        CHECK(jobs.size() == 4);
        if (jobs.size() == 4) {
            CHECK(jobs[0].exitCode == 0 && jobs[0].output.find("child 0") != std::string::npos);
            CHECK(jobs[1].exitCode == 3);
            CHECK(jobs[2].exitCode != 0 && jobs[2].output.find("child crash") != std::string::npos);
            CHECK(jobs[3].exitCode != 0 && jobs[3].output.find("cannot start") != std::string::npos);
        }
        CHECK(!runner.busy());
    }
    { // The limit ends a hung job and the next one runs
        Runner runner;
        runner.add(args("hang"), 1);
        runner.add(args("0"), 20);
        const std::vector<Runner::Job> jobs = finished(runner, 2);
        CHECK(jobs.size() == 2);
        if (jobs.size() == 2) {
            CHECK(jobs[0].timedOut && !jobs[0].stopped && jobs[0].exitCode != 0 && jobs[0].output.find("child hang") != std::string::npos);
            CHECK(!jobs[1].timedOut && jobs[1].exitCode == 0);
        }
    }
    { // Stop ends the running job, drops the waiting one, and the runner goes on
        Runner runner;
        runner.add(args("hang"));
        runner.add(args("hang"));
        pause(300);
        runner.stop();
        std::vector<Runner::Job> jobs = finished(runner, 1);
        CHECK(jobs.size() == 1 && jobs[0].stopped && !jobs[0].timedOut);
        CHECK(!runner.busy());
        runner.stop(); // nothing runs: the next job isn't stopped
        runner.add(args("0"));
        jobs = finished(runner, 1);
        CHECK(jobs.size() == 1 && !jobs[0].stopped && jobs[0].exitCode == 0);
    }
    { // Closing the window while a test hangs
        const Clock::time_point begin = Clock::now();
        {
            Runner runner;
            runner.add(args("hang"));
            pause(300);
        }
        CHECK(Clock::now() - begin < std::chrono::seconds(10));
    }
#if !defined(_WIN32)
    { // A program the job started ends with it
        Runner runner;
        runner.add({"sh", "-c", "sleep 600 & echo $!; wait"});
        pause(500);
        runner.stop();
        const std::vector<Runner::Job> jobs = finished(runner, 1);
        CHECK(jobs.size() == 1);
        const int pid = jobs.empty() ? 0 : std::atoi(jobs[0].output.c_str());
        CHECK(pid > 0);
        bool gone = false;
        for (int i = 0; pid > 0 && i < 100 && !gone; ++i) {
            gone = kill(pid, 0) != 0;
            pause(20);
        }
        CHECK(gone);
    }
#endif
    std::printf(g_failed ? "mkqa_runner_test: %d failed\n" : "mkqa_runner_test: ok\n", g_failed);
    return g_failed ? 1 : 0;
}
