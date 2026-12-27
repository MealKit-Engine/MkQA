#pragma once

// Runs command lines one after another on a worker thread (scenario tests, mp_test) and keeps each one's output and exit code.
// The screen adds jobs and polls finished ones every frame. A job that is stopped or runs too long is ended together with the
// programs it started (mp_test starts several games).
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mkqa::tool {

class Runner {
public:
    struct Job {
        int id = 0;
        std::vector<std::string> args;
        unsigned timeoutSeconds = 0; // 0: no limit
        std::string output;
        int exitCode = -1;
        double seconds = 0.0;  // how long it ran
        bool timedOut = false; // ended by the limit
        bool stopped = false;  // ended by stop()
    };

    Runner();
    ~Runner(); // ends the running job

    int add(std::vector<std::string> args, unsigned timeoutSeconds = 0); // job id
    std::vector<Job> takeFinished();
    bool busy() const;
    void stop(); // ends the running job (it still comes out of takeFinished, stopped) and drops the waiting ones

private:
    void loop();
    void run(Job& job);

    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    std::deque<Job> m_pending;
    std::vector<Job> m_finished;
    int m_nextId = 1;
    bool m_running = false;
    bool m_quit = false;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

} // namespace mkqa::tool
