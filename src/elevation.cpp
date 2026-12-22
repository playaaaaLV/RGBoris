#include "elevation.h"

#include <windows.h>
#include <shellapi.h>
#include <taskschd.h>
#include <wrl/client.h>
#define SECURITY_WIN32
#include <security.h>

#include <iterator>

#include "util.h"

using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t kTaskName[] = L"RGBoris";

class Bstr {
public:
    explicit Bstr(const std::wstring& s) : b_(SysAllocStringLen(s.data(), (UINT)s.size())) {}
    ~Bstr() { SysFreeString(b_); }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    operator BSTR() const { return b_; }

private:
    BSTR b_;
};

std::wstring ExePath() {
    wchar_t exe[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, exe, (DWORD)std::size(exe));
    return std::wstring(exe, n);
}

std::wstring XmlEscape(const std::wstring& s) {
    std::wstring r;
    for (wchar_t c : s) {
        switch (c) {
        case L'&': r += L"&amp;"; break;
        case L'<': r += L"&lt;"; break;
        case L'>': r += L"&gt;"; break;
        case L'"': r += L"&quot;"; break;
        default: r += c;
        }
    }
    return r;
}

ComPtr<ITaskFolder> RootFolder() {
    ComPtr<ITaskService> svc;
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&svc)))) return nullptr;
    VARIANT none{};
    if (FAILED(svc->Connect(none, none, none, none))) return nullptr;
    ComPtr<ITaskFolder> root;
    if (FAILED(svc->GetFolder(Bstr(L"\\"), &root))) return nullptr;
    return root;
}

ComPtr<IRegisteredTask> FindTask() {
    ComPtr<IRegisteredTask> task;
    if (auto root = RootFolder()) root->GetTask(Bstr(kTaskName), &task);
    return task;
}

std::wstring TaskExe(ITaskDefinition* def) {
    ComPtr<IActionCollection> actions;
    ComPtr<IAction> action;
    ComPtr<IExecAction> exec;
    BSTR path = nullptr;
    if (FAILED(def->get_Actions(&actions)) || FAILED(actions->get_Item(1, &action)) || FAILED(action.As(&exec)) ||
        FAILED(exec->get_Path(&path)) || !path)
        return {};
    std::wstring p = path;
    SysFreeString(path);
    if (p.size() >= 2 && p.front() == L'"' && p.back() == L'"') p = p.substr(1, p.size() - 2);
    return p;
}

bool HasLogonTrigger(ITaskDefinition* def) {
    ComPtr<ITriggerCollection> triggers;
    long count = 0;
    if (FAILED(def->get_Triggers(&triggers)) || FAILED(triggers->get_Count(&count))) return false;
    for (long i = 1; i <= count; ++i) {
        ComPtr<ITrigger> trigger;
        TASK_TRIGGER_TYPE2 type;
        if (SUCCEEDED(triggers->get_Item(i, &trigger)) && SUCCEEDED(trigger->get_Type(&type)) && type == TASK_TRIGGER_LOGON)
            return true;
    }
    return false;
}

}  // namespace

ElevationTask QueryElevationTask() {
    ElevationTask t;
    auto task = FindTask();
    if (!task) return t;
    t.exists = true;
    ComPtr<ITaskDefinition> def;
    if (FAILED(task->get_Definition(&def))) return t;
    t.autostart = HasLogonTrigger(def.Get());
    t.matchesExe = _wcsicmp(TaskExe(def.Get()).c_str(), ExePath().c_str()) == 0;
    return t;
}

bool RegisterElevationTask(bool autostart) {
    auto root = RootFolder();
    if (!root) return false;
    wchar_t user[256];
    ULONG n = (ULONG)std::size(user);
    if (!GetUserNameExW(NameSamCompatible, user, &n)) return false;
    std::wstring u = XmlEscape(user);
    std::wstring triggers;
    if (autostart)
        triggers = L"<Triggers><LogonTrigger><Enabled>true</Enabled><UserId>" + u +
                   L"</UserId><Delay>PT5S</Delay></LogonTrigger></Triggers>\r\n";
    std::wstring xml =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"<RegistrationInfo><Description>RGBoris lighting (runs with administrator rights for the RAM SMBus)</Description></RegistrationInfo>\r\n" +
        triggers +
        L"<Principals><Principal id=\"Author\"><UserId>" + u +
        L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>4</Priority></Settings>\r\n"
        L"<Actions Context=\"Author\"><Exec><Command>\"" + XmlEscape(ExePath()) + L"\"</Command><Arguments>--task</Arguments></Exec></Actions>\r\n"
        L"</Task>\r\n";
    ComPtr<IRegisteredTask> registered;
    VARIANT none{};
    HRESULT hr = root->RegisterTask(Bstr(kTaskName), Bstr(xml), TASK_CREATE_OR_UPDATE, none, none,
                                    TASK_LOGON_INTERACTIVE_TOKEN, none, &registered);
    Log("Register task (autostart=%d): %08lX", autostart, hr);
    return SUCCEEDED(hr);
}

bool RunElevationTask() {
    auto task = FindTask();
    if (!task) return false;
    VARIANT none{};
    ComPtr<IRunningTask> running;
    HRESULT hr = task->Run(none, &running);
    if (FAILED(hr)) Log("Run task: %08lX", hr);
    return SUCCEEDED(hr);
}

bool DeleteElevationTask() {
    auto root = RootFolder();
    HRESULT hr = root ? root->DeleteTask(Bstr(kTaskName), 0) : E_FAIL;
    Log("Delete task: %08lX", hr);
    return SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

bool RelaunchElevated(const std::wstring& args) {
    std::wstring exe = ExePath();
    SHELLEXECUTEINFOW sei{sizeof sei};
    sei.fMask = SEE_MASK_NOASYNC;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}
