#pragma once
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "GameWire.h"
#include "Transport.h"

namespace GL {
class NetThread {
    std::mutex m; std::condition_variable wake; std::deque<std::function<void()>> jobs; std::function<void()> beat; HANDLE self = nullptr; bool nudge = false, quit = false;
    void Loop() {
        for (;;) {
            std::function<void()> job, tick;
            {
                std::unique_lock<std::mutex> l(m);
                if (jobs.empty() && !nudge && !quit) { if (beat) wake.wait_for(l, std::chrono::milliseconds(4)); else wake.wait(l, [&] { return quit || !jobs.empty() || beat; }); }
                nudge = false; if (quit && jobs.empty()) return;
                if (!jobs.empty()) { job = std::move(jobs.front()); jobs.pop_front(); } else tick = beat;
            }
            if (job) job(); else if (tick) tick();
        }
    }
    NetThread() { std::thread t([this] { Loop(); }); SetThreadDescription(t.native_handle(), L"GlacierLink network"); DuplicateHandle(GetCurrentProcess(), t.native_handle(), GetCurrentProcess(), &self, SYNCHRONIZE, FALSE, 0); t.detach(); }
public:
    static std::atomic<NetThread*>& Made() { static std::atomic<NetThread*> n{ nullptr }; return n; }
    static NetThread& Get() { static NetThread& n = *new NetThread; Made() = &n; return n; }
    static void Stop() { NetThread* n = Made(); if (!n) return; { std::lock_guard<std::mutex> l(n->m); n->quit = true; n->beat = {}; } n->wake.notify_one(); WaitForSingleObject(n->self, 5000); }
    void Beat(std::function<void()> f) { { std::lock_guard<std::mutex> l(m); beat = std::move(f); } wake.notify_one(); }
    void Nudge() { { std::lock_guard<std::mutex> l(m); nudge = true; } wake.notify_one(); }
    bool Run(std::function<void()> f) {
        auto done = std::make_shared<HANDLE>(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        { std::lock_guard<std::mutex> l(m); jobs.push_back([f = std::move(f), done] { f(); SetEvent(*done); }); }
        wake.notify_one(); const HANDLE both[2] = { *done, self }; const bool ok = WaitForMultipleObjects(2, both, FALSE, INFINITE) == WAIT_OBJECT_0;
        if (ok) CloseHandle(*done); return ok;
    }
};

class Pumped final : public ITransport {
    struct Core {
        std::unique_ptr<ITransport> link; std::mutex m; std::string text; std::deque<std::pair<bool, GameWire::Bytes>> in; std::deque<GameWire::Message> out; size_t held = 0;
        std::atomic<LinkState> state{ LinkState::Idle }; std::atomic<bool> host{ false };
        void Keep(bool lobby, const uint8_t* d, size_t n) {
            std::lock_guard<std::mutex> l(m); in.emplace_back(lobby, GameWire::Bytes(d, d + n)); held += n;
            while (held > kHeld) { auto old = std::find_if(in.begin(), in.end(), [](const auto& p) { return !p.first; }); if (old == in.end()) break; held -= old->second.size(); in.erase(old); }
        }
        void Seen() { std::string t = link->Describe(); std::lock_guard<std::mutex> l(m); text = std::move(t); host = link->IsHost(); state = link->State(); }
        void Beat() {
            std::deque<GameWire::Message> mine; { std::lock_guard<std::mutex> l(m); mine.swap(out); }
            for (auto& p : mine) link->Send(p.bytes.data(), p.bytes.size(), p.reliable);
            link->Poll([this](const uint8_t* d, size_t n) { Keep(false, d, n); }); link->Flush(); Seen();
        }
    };
    static constexpr size_t kHeld = 32u << 20;
    std::shared_ptr<Core> core = std::make_shared<Core>();
    bool Open(const std::function<bool(std::string&)>& f, std::string& err) {
        bool ok = false; const auto c = core;
        NetThread::Get().Run([&] { ok = f(err); c->Seen(); }); if (ok) NetThread::Get().Beat([c] { c->Beat(); }); return ok;
    }
public:
    explicit Pumped(std::unique_ptr<ITransport> link) { core->link = std::move(link); core->link->OnLobby([c = core.get()](const uint8_t* d, size_t n) { c->Keep(true, d, n); }); }
    ~Pumped() override { Close(); const auto c = core; NetThread::Get().Run([c] { c->link.reset(); }); }
    bool Host(uint16_t port, std::string& err) override { return Open([&](std::string& e) { return core->link->Host(port, e); }, err); }
    bool Join(const std::string& target, std::string& err) override { return Open([&](std::string& e) { return core->link->Join(target, e); }, err); }
    bool AutoHostOrJoin(uint16_t port, std::string& err) override { return Open([&](std::string& e) { return core->link->AutoHostOrJoin(port, e); }, err); }
    void Close() override {
        NetThread::Get().Beat({}); const auto c = core;
        NetThread::Get().Run([c] { if (c->state == LinkState::Connected) c->Beat(); c->link->Close(); c->Seen(); });
        std::lock_guard<std::mutex> l(core->m); core->in.clear(); core->out.clear(); core->held = 0;
    }
    void Send(const void* d, size_t n, bool reliable) override {
        if (core->state != LinkState::Connected || !n) return;
        { std::lock_guard<std::mutex> l(core->m); if (core->out.size() < 8192) core->out.push_back({ GameWire::Bytes((const uint8_t*)d, (const uint8_t*)d + n), reliable }); }
        NetThread::Get().Nudge();
    }
    void Poll(const std::function<void(const uint8_t*, size_t)>& deliver) override {
        NetThread::Get().Nudge();
        for (int j = 0; j < 512; ++j) {
            std::pair<bool, GameWire::Bytes> p; { std::lock_guard<std::mutex> l(core->m); if (core->in.empty()) return; p = std::move(core->in.front()); core->in.pop_front(); core->held -= p.second.size(); }
            if (p.first) LocalGhost::EosDeliver(p.second); else deliver(p.second.data(), p.second.size());
        }
    }
    void Flush() override { const auto c = core; if (c->state == LinkState::Connected) NetThread::Get().Run([c] { c->Beat(); }); }
    LinkState State() const override { return core->state; }
    const char* Name() const override { return core->link->Name(); }
    std::string Describe() const override { std::lock_guard<std::mutex> l(core->m); return core->text; }
    bool IsHost() const override { return core->host; }
};
}
