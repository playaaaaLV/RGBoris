#include "runner.h"

#include <chrono>

#include "util.h"

using namespace std::chrono_literals;

DeviceRunner::DeviceRunner(std::unique_ptr<Device> device) : device_(std::move(device)) {
    for (auto& m : device_->Modules()) status_[m.id] = {false, "connecting…"};
}

DeviceRunner::~DeviceRunner() { Stop(); }

void DeviceRunner::Start() {
    if (!thread_.joinable()) thread_ = std::thread([this] { Loop(); });
}

void DeviceRunner::RequestStop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
}

void DeviceRunner::Stop() {
    RequestStop();
    if (thread_.joinable()) thread_.join();
}

void DeviceRunner::Submit(const ColorFrame& frame) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_ = frame;
        hasPending_ = true;
    }
    cv_.notify_all();
}

void DeviceRunner::SetSuspended(bool suspended) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        suspended_ = suspended;
    }
    cv_.notify_all();
}

std::map<std::string, ModuleStatus> DeviceRunner::Status() {
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

void DeviceRunner::SetStatus(bool ok, const std::string& msg) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& m : device_->Modules()) {
        std::string problem = ok ? device_->ModuleProblem(m.id) : msg;
        status_[m.id] = {problem.empty(), problem};
    }
}

static ColorFrame Black(const Device& d) {
    ColorFrame f;
    for (auto& m : d.Modules()) f[m.id] = std::vector<Rgb>(m.leds.size());
    return f;
}

void DeviceRunner::Loop() {
    bool opened = false;
    int failures = 0;
    auto nextOpen = std::chrono::steady_clock::now();
    std::string lastError;

    for (;;) {
        bool stop, suspended;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop = stop_;
            suspended = suspended_;
        }
        if (stop) break;

        if (suspended) {
            if (opened) {
                device_->Write(Black(*device_));
                device_->Close();
                opened = false;
                Log("%s: suspended", device_->Name().c_str());
            }
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait_for(lock, 1s, [&] { return stop_ || !suspended_; });
            nextOpen = std::chrono::steady_clock::now();
            continue;
        }

        if (!opened) {
            if (std::chrono::steady_clock::now() < nextOpen) {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait_until(lock, nextOpen, [&] { return stop_ || suspended_; });
                continue;
            }
            std::string err;
            if (device_->Open(err)) {
                opened = true;
                failures = 0;
                lastError.clear();
                SetStatus(true, {});
                Log("%s: opened", device_->Name().c_str());
            } else {
                if (err != lastError) Log("%s: open failed: %s", device_->Name().c_str(), err.c_str());
                lastError = err;
                SetStatus(false, err);
                nextOpen = std::chrono::steady_clock::now() + 5s;
                continue;
            }
        }

        ColorFrame frame;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            // Re-send the last frame once a second even without news: keeps devices from reverting.
            bool got = cv_.wait_for(lock, 1s, [&] { return stop_ || suspended_ || hasPending_; });
            if (stop_ || suspended_) continue;
            if (got && hasPending_) {
                last_ = std::move(pending_);
                hasPending_ = false;
            }
            frame = last_;
        }
        if (frame.empty()) continue;

        if (device_->Write(frame)) {
            if (failures) SetStatus(true, {});
            failures = 0;
        } else if (++failures >= 5) {
            Log("%s: write failed, reopening", device_->Name().c_str());
            SetStatus(false, "connection lost, reconnecting…");
            device_->Close();
            opened = false;
            nextOpen = std::chrono::steady_clock::now() + 2s;
        }
    }

    if (opened) {
        device_->Write(Black(*device_));
        device_->Close();
    }
}
