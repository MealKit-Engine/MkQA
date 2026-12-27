#pragma once

// Reads reports on a worker thread, so a big report or a slow disk never holds the window. The screen asks for the list's reports and
// for the picked one, which comes first and brings its screenshot, and takes what is ready every frame.
#include "mkqa/Reports.h"

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

struct SDL_Surface;

namespace mkqa::tool {

struct SurfaceDeleter {
    void operator()(SDL_Surface* surface) const;
};
using Surface = std::unique_ptr<SDL_Surface, SurfaceDeleter>;

class Loader {
public:
    struct Loaded {
        Report report;      // without the screenshot's bytes, megabytes each; a broken one has its error
        bool picked = false;
        Surface screenshot; // of the picked one, nullptr when it has none
    };

    Loader();
    ~Loader();

    void setSymbols(SymbolSource symbols); // for the names in the call stacks of crashes, of what is read from now on
    void load(std::vector<Entry> entries); // in this order, instead of the ones still waiting
    void pick(const Entry& entry);         // next, instead of the pick still waiting
    std::vector<Loaded> takeLoaded();
    bool busy() const; // something is waiting, being read or not taken yet
    void wait();       // until everything is read

private:
    void loop();

    mutable std::mutex m_mutex;
    std::condition_variable m_wake, m_idle;
    std::deque<Entry> m_waiting;
    SymbolSource m_symbols;
    std::optional<Entry> m_pick;
    std::vector<Loaded> m_loaded;
    bool m_reading = false;
    bool m_quit = false;
    std::thread m_thread;
};

} // namespace mkqa::tool
