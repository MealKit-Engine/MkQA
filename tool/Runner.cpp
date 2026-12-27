#include "Runner.h"

#include <chrono>

#if defined(_WIN32)
#include <SDL3/SDL.h>
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

namespace mkqa::tool {

Runner::Runner() : m_thread([this] { loop(); }) {}

Runner::~Runner() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
        m_pending.clear();
        m_stop = true;
    }
    m_wake.notify_all();
    m_thread.join();
}

int Runner::add(std::vector<std::string> args, unsigned timeoutSeconds) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Job job;
    job.id = m_nextId++;
    job.args = std::move(args);
    job.timeoutSeconds = timeoutSeconds;
    m_pending.push_back(std::move(job));
    m_wake.notify_all();
    return m_pending.back().id;
}

std::vector<Runner::Job> Runner::takeFinished() {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<Job> out = std::move(m_finished);
    m_finished.clear();
    return out;
}

bool Runner::busy() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_running || !m_pending.empty();
}

void Runner::stop() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.clear();
    if (m_running) m_stop = true;
}

void Runner::loop() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_wake.wait(lock, [this] { return m_quit || !m_pending.empty(); });
            if (m_quit) return;
            job = std::move(m_pending.front());
            m_pending.pop_front();
            m_running = true;
            m_stop = false;
        }
        const auto begin = std::chrono::steady_clock::now();
        run(job);
        job.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        std::lock_guard<std::mutex> lock(m_mutex);
        m_running = false;
        m_finished.push_back(std::move(job));
    }
}

namespace {

// Says once when a job has to end
class Limit {
public:
    explicit Limit(unsigned seconds) : m_seconds(seconds), m_begin(std::chrono::steady_clock::now()) {}
    bool reached(const std::atomic<bool>& stop, Runner::Job& job) {
        if (job.stopped || job.timedOut) return false;
        if (stop) job.stopped = true;
        else if (m_seconds && std::chrono::steady_clock::now() - m_begin >= std::chrono::seconds(m_seconds)) job.timedOut = true;
        return job.stopped || job.timedOut;
    }

private:
    unsigned m_seconds;
    std::chrono::steady_clock::time_point m_begin;
};

} // namespace

#if defined(_WIN32)

void Runner::run(Job& job) {
    // stdout and stderr together, no console window
    const auto start = [](const std::vector<std::string>& args, SDL_ProcessIO out) {
        std::vector<const char*> argv;
        for (const std::string& a : args) argv.push_back(a.c_str());
        argv.push_back(nullptr);
        const SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, out);
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
        SDL_Process* process = SDL_CreateProcessWithProperties(props);
        SDL_DestroyProperties(props);
        return process;
    };
    SDL_Process* process = start(job.args, SDL_PROCESS_STDIO_APP);
    if (!process) {
        job.output = std::string("cannot start ") + job.args[0] + ": " + SDL_GetError() + "\n";
        return;
    }
    SDL_IOStream* out = SDL_GetProcessOutput(process); // doesn't block
    const auto drain = [&] {
        char buffer[4096];
        while (const size_t n = out ? SDL_ReadIO(out, buffer, sizeof buffer) : 0) job.output.append(buffer, n);
    };
    Limit limit(job.timeoutSeconds);
    int code = -1;
    // Without a console window (background) SDL gives 0 as the exit code to the wait that sees the end; a wait after it gets the real one
    while (!SDL_WaitProcess(process, false, nullptr)) {
        drain();
        if (limit.reached(m_stop, job)) {
            // With the programs it started: TerminateProcess ends only the one
            const Sint64 pid = SDL_GetNumberProperty(SDL_GetProcessProperties(process), SDL_PROP_PROCESS_PID_NUMBER, 0);
            if (SDL_Process* kill = start({"taskkill", "/PID", std::to_string(pid), "/T", "/F"}, SDL_PROCESS_STDIO_NULL)) {
                int ignored = 0;
                SDL_WaitProcess(kill, true, &ignored);
                SDL_DestroyProcess(kill);
            }
            SDL_KillProcess(process, true);
        }
        SDL_Delay(20);
    }
    drain();
    SDL_WaitProcess(process, false, &code);
    job.exitCode = code;
    SDL_DestroyProcess(process);
}

#else

// Not SDL_CreateProcess: its background processes always report exit code 0 here, and it can't end the programs a job started
void Runner::run(Job& job) {
    const auto failed = [&job](int error) { job.output = "cannot start " + job.args[0] + ": " + std::strerror(error) + "\n"; };
    int out[2];
    if (pipe(out) != 0) return failed(errno);
    fcntl(out[0], F_SETFD, FD_CLOEXEC);
    fcntl(out[1], F_SETFD, FD_CLOEXEC);
    fcntl(out[0], F_SETFL, O_NONBLOCK);

    std::vector<char*> argv;
    for (std::string& a : job.args) argv.push_back(a.data());
    argv.push_back(nullptr);
    // stdout and stderr together, in a process group of its own so that everything it starts can be ended with it
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&files, out[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&files, out[1], STDERR_FILENO);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attributes, 0);
    pid_t pid = 0;
    const int error = posix_spawnp(&pid, argv[0], &files, &attributes, argv.data(), environ);
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&attributes);
    close(out[1]);
    if (error) {
        close(out[0]);
        return failed(error);
    }

    bool open = true;
    const auto drain = [&] {
        char buffer[4096];
        while (open) {
            const ssize_t n = read(out[0], buffer, sizeof buffer);
            if (n > 0) job.output.append(buffer, static_cast<size_t>(n));
            else if (n < 0 && errno == EINTR) continue;
            else if (n < 0 && errno == EAGAIN) return;
            else open = false;
        }
    };
    Limit limit(job.timeoutSeconds);
    int status = 0;
    for (;;) {
        pollfd wait{out[0], POLLIN, 0};
        poll(open ? &wait : nullptr, open ? 1 : 0, 20);
        drain();
        const pid_t ended = waitpid(pid, &status, WNOHANG);
        if (ended == pid || (ended < 0 && errno != EINTR)) break;
        if (limit.reached(m_stop, job)) kill(-pid, SIGKILL);
    }
    drain(); // what it wrote last; a program it left behind may keep the pipe open, so not until the end of the file
    close(out[0]);
    if (WIFEXITED(status)) job.exitCode = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) job.exitCode = 128 + WTERMSIG(status); // as a shell reports it
}

#endif

} // namespace mkqa::tool
