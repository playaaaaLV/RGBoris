#pragma once
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "devices/device.h"

struct ModuleStatus {
    bool ok = false;
    std::string message;  // empty when ok
};

// Runs one Device on its own thread: opens it (retrying), writes the newest color frame, blanks it on stop.
class DeviceRunner {
public:
    explicit DeviceRunner(std::unique_ptr<Device> device);
    ~DeviceRunner();

    const Device& device() const { return *device_; }
    Device& device() { return *device_; }
    bool present = false;  // its hardware was found: its modules are shown and it runs (main thread only)
    void Start();          // once; later calls do nothing
    void RequestStop();          // asks the thread to blank, close and end, without waiting for it
    void Stop();                 // blank + close, joins the thread
    void Submit(const ColorFrame& frame);
    void SetSuspended(bool suspended);  // system sleep: blank and close; resume: reopen
    std::map<std::string, ModuleStatus> Status();

private:
    void Loop();
    void SetStatus(bool ok, const std::string& msg);

    std::unique_ptr<Device> device_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable cv_;
    ColorFrame pending_;
    ColorFrame last_;
    bool hasPending_ = false;
    bool stop_ = false;
    bool suspended_ = false;
    std::map<std::string, ModuleStatus> status_;
};
