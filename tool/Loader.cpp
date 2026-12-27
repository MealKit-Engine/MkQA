#include "Loader.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <exception>
#include <utility>

namespace mkqa::tool {

void SurfaceDeleter::operator()(SDL_Surface* surface) const { SDL_DestroySurface(surface); }

Loader::Loader() : m_thread([this] { loop(); }) {}

Loader::~Loader() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
    }
    m_wake.notify_all();
    m_thread.join();
}

void Loader::setSymbols(SymbolSource symbols) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_symbols = std::move(symbols);
}

void Loader::load(std::vector<Entry> entries) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_waiting.assign(std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
    m_wake.notify_all();
}

void Loader::pick(const Entry& entry) {
    std::lock_guard<std::mutex> lock(m_mutex);
    // The pick it replaces may have been taken out of the list below: it still has to be read for its row
    if (m_pick && m_pick->path != entry.path) m_waiting.push_front(std::move(*m_pick));
    std::erase_if(m_waiting, [&](const Entry& e) { return e.path == entry.path; });
    m_pick = entry;
    m_wake.notify_all();
}

std::vector<Loader::Loaded> Loader::takeLoaded() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return std::exchange(m_loaded, {});
}

bool Loader::busy() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_reading || m_pick || !m_waiting.empty() || !m_loaded.empty();
}

void Loader::wait() {
    std::unique_lock<std::mutex> lock(m_mutex);
    m_idle.wait(lock, [this] { return !m_reading && !m_pick && m_waiting.empty(); });
}

void Loader::loop() {
    std::unique_lock<std::mutex> lock(m_mutex);
    for (;;) {
        m_wake.wait(lock, [this] { return m_quit || m_pick || !m_waiting.empty(); });
        if (m_quit) return;
        Loaded next;
        next.picked = m_pick.has_value();
        Entry entry;
        if (next.picked) {
            entry = std::move(*m_pick);
            m_pick.reset();
        } else {
            entry = std::move(m_waiting.front());
            m_waiting.pop_front();
        }
        m_reading = true;
        const SymbolSource symbols = m_symbols;
        lock.unlock();
        try {
            loadReport(entry, next.report);
            resolveCrash(next.report, symbols);
            const std::vector<uint8_t> png = std::exchange(next.report.screenshot, {});
            if (next.picked && !png.empty())
                if (SDL_IOStream* io = SDL_IOFromConstMem(png.data(), png.size())) next.screenshot.reset(SDL_LoadPNG_IO(io, true));
        } catch (const std::exception& e) { // out of memory
            next.report = Report{};
            next.report.entry = entry;
            next.report.loaded = true;
            next.report.error = e.what();
        }
        lock.lock();
        m_reading = false;
        m_loaded.push_back(std::move(next));
        if (!m_pick && m_waiting.empty()) m_idle.notify_all();
    }
}

} // namespace mkqa::tool
