#pragma once
// Administrator rights without a UAC prompt: the Task Scheduler task "RGBoris" runs the exe with highest
// privileges. It is registered by the first elevated start; a later start without rights only runs the task.
#include <string>

struct ElevationTask {
    bool exists = false;
    bool autostart = false;  // has a logon trigger
    bool matchesExe = false; // runs this very exe
};

ElevationTask QueryElevationTask();
bool RegisterElevationTask(bool autostart);  // needs an elevated process
bool RunElevationTask();
bool DeleteElevationTask();  // needs an elevated process
bool RelaunchElevated(const std::wstring& args);  // shows the UAC prompt; false if declined
