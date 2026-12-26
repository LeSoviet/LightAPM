#include "fps_task.h"

#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <sddl.h>
#include <taskschd.h>

namespace {

constexpr wchar_t kTaskName[] = L"LightAPM FPS";

const GUID kClsidTaskScheduler = { 0x0f87369f, 0xa4e5, 0x4cfc,
                                  { 0xbd, 0x3e, 0x73, 0xe6, 0x15, 0x45, 0x72, 0xdd } };
const GUID kIidTaskService = { 0x2faba4c7, 0x4da9, 0x4013,
                               { 0x96, 0x97, 0x20, 0xcc, 0x3f, 0xd4, 0x0f, 0x85 } };
const GUID kIidExecAction = { 0x4c3d624d, 0xfd6b, 0x49a3,
                              { 0xb9, 0xb7, 0x09, 0xcb, 0x3c, 0xd3, 0xf0, 0x47 } };

class ComInit {
public:
    ComInit()
    {
        hr_ = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    }
    ~ComInit()
    {
        if (SUCCEEDED(hr_))
            CoUninitialize();
    }
    ComInit(const ComInit&) = delete;
    ComInit& operator=(const ComInit&) = delete;

private:
    HRESULT hr_ = E_FAIL;
};

class Bstr {
public:
    explicit Bstr(const std::wstring& value)
        : value_(SysAllocStringLen(value.data(), static_cast<UINT>(value.size())))
    {
    }
    ~Bstr()
    {
        if (value_)
            SysFreeString(value_);
    }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;

    BSTR get() const { return value_; }
    operator BSTR() const { return value_; }

private:
    BSTR value_ = nullptr;
};

std::wstring take_bstr(BSTR value)
{
    if (!value)
        return std::wstring();
    std::wstring result(value, SysStringLen(value));
    SysFreeString(value);
    return result;
}

std::wstring executable_path()
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length =
            GetModuleFileNameW(nullptr, &path[0], static_cast<DWORD>(path.size()));
        if (length == 0)
            return std::wstring();
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

std::wstring current_user_sid()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return std::wstring();
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<unsigned char> buffer(size);
    std::wstring result;
    if (size > 0 &&
        GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
        const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
        LPWSTR text = nullptr;
        if (ConvertSidToStringSidW(user->User.Sid, &text)) {
            result = text;
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return result;
}

ITaskService* connect_service()
{
    ITaskService* service = nullptr;
    HRESULT hr = CoCreateInstance(kClsidTaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
                                  kIidTaskService, reinterpret_cast<void**>(&service));
    if (FAILED(hr) || !service)
        return nullptr;
    VARIANT empty;
    VariantInit(&empty);
    hr = service->Connect(empty, empty, empty, empty);
    if (FAILED(hr)) {
        service->Release();
        return nullptr;
    }
    return service;
}

} // namespace

bool fps_task_ensure_installed()
{
    ComInit com;
    ITaskService* service = connect_service();
    if (!service)
        return false;

    bool installed = false;
    ITaskFolder* folder = nullptr;
    ITaskDefinition* definition = nullptr;
    IRegistrationInfo* info = nullptr;
    IPrincipal* principal = nullptr;
    ITaskSettings* settings = nullptr;
    IActionCollection* actions = nullptr;
    IAction* action = nullptr;
    IExecAction* exec = nullptr;
    IRegisteredTask* registered = nullptr;

    Bstr root(L"\\");
    if (SUCCEEDED(service->GetFolder(root, &folder)) && folder &&
        SUCCEEDED(service->NewTask(0, &definition)) && definition) {
        if (SUCCEEDED(definition->get_RegistrationInfo(&info)) && info) {
            Bstr description(L"Run LightAPM elevated for the FPS counter");
            info->put_Description(description);
        }

        const std::wstring sid = current_user_sid();
        if (SUCCEEDED(definition->get_Principal(&principal)) && principal && !sid.empty()) {
            Bstr user(sid);
            principal->put_UserId(user);
            principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN);
            principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST);
        }

        if (SUCCEEDED(definition->get_Settings(&settings)) && settings) {
            settings->put_AllowHardTerminate(VARIANT_TRUE);
            settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
            settings->put_StopIfGoingOnBatteries(VARIANT_FALSE);
            settings->put_StartWhenAvailable(VARIANT_FALSE);
            settings->put_RunOnlyIfNetworkAvailable(VARIANT_FALSE);
            settings->put_Enabled(VARIANT_TRUE);
            settings->put_Hidden(VARIANT_FALSE);
            settings->put_RunOnlyIfIdle(VARIANT_FALSE);
            settings->put_WakeToRun(VARIANT_FALSE);
            settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
            Bstr limit(L"PT0S");
            settings->put_ExecutionTimeLimit(limit);
        }

        const std::wstring exe = executable_path();
        bool action_ok = false;
        if (SUCCEEDED(definition->get_Actions(&actions)) && actions && !exe.empty()) {
            if (SUCCEEDED(actions->Create(TASK_ACTION_EXEC, &action)) && action &&
                SUCCEEDED(action->QueryInterface(kIidExecAction,
                                                 reinterpret_cast<void**>(&exec))) &&
                exec) {
                Bstr path(exe);
                Bstr arguments(L"--takeover");
                action_ok = SUCCEEDED(exec->put_Path(path)) &&
                            SUCCEEDED(exec->put_Arguments(arguments));
            }
        }

        if (!sid.empty() && !exe.empty() && action_ok) {
            Bstr name(kTaskName);
            VARIANT user;
            VariantInit(&user);
            VARIANT password;
            VariantInit(&password);
            VARIANT sddl;
            VariantInit(&sddl);
            const HRESULT hr = folder->RegisterTaskDefinition(
                name, definition, TASK_CREATE_OR_UPDATE, user, password,
                TASK_LOGON_INTERACTIVE_TOKEN, sddl, &registered);
            installed = SUCCEEDED(hr);
        }
    }

    if (registered)
        registered->Release();
    if (exec)
        exec->Release();
    if (action)
        action->Release();
    if (actions)
        actions->Release();
    if (settings)
        settings->Release();
    if (principal)
        principal->Release();
    if (info)
        info->Release();
    if (definition)
        definition->Release();
    if (folder)
        folder->Release();
    service->Release();
    return installed;
}

bool fps_task_matches_current_exe()
{
    ComInit com;
    ITaskService* service = connect_service();
    if (!service)
        return false;

    bool matches = false;
    ITaskFolder* folder = nullptr;
    IRegisteredTask* task = nullptr;
    ITaskDefinition* definition = nullptr;
    IPrincipal* principal = nullptr;
    IActionCollection* actions = nullptr;
    IAction* action = nullptr;
    IExecAction* exec = nullptr;

    Bstr root(L"\\");
    Bstr name(kTaskName);
    if (SUCCEEDED(service->GetFolder(root, &folder)) && folder &&
        SUCCEEDED(folder->GetTask(name, &task)) && task) {
        VARIANT_BOOL enabled = VARIANT_FALSE;
        bool task_ok = SUCCEEDED(task->get_Enabled(&enabled)) && enabled == VARIANT_TRUE;
        if (task_ok &&
            SUCCEEDED(task->get_Definition(&definition)) && definition &&
            SUCCEEDED(definition->get_Principal(&principal)) && principal) {
            TASK_RUNLEVEL_TYPE run_level = TASK_RUNLEVEL_LUA;
            TASK_LOGON_TYPE logon_type = TASK_LOGON_NONE;
            task_ok = SUCCEEDED(principal->get_RunLevel(&run_level)) &&
                      run_level == TASK_RUNLEVEL_HIGHEST &&
                      SUCCEEDED(principal->get_LogonType(&logon_type)) &&
                      logon_type == TASK_LOGON_INTERACTIVE_TOKEN;
        } else {
            task_ok = false;
        }
        if (task_ok &&
            SUCCEEDED(definition->get_Actions(&actions)) && actions) {
            LONG count = 0;
            if (SUCCEEDED(actions->get_Count(&count)) && count == 1) {
                if (SUCCEEDED(actions->get_Item(1, &action)) && action &&
                    SUCCEEDED(action->QueryInterface(kIidExecAction,
                                                     reinterpret_cast<void**>(&exec))) &&
                    exec) {
                    BSTR path = nullptr;
                    BSTR arguments = nullptr;
                    if (SUCCEEDED(exec->get_Path(&path)) && path &&
                        SUCCEEDED(exec->get_Arguments(&arguments))) {
                        std::wstring task_path = take_bstr(path);
                        // Tasks created via schtasks.exe keep the exe path
                        // quoted in the action command; compare unquoted.
                        if (task_path.size() >= 2 && task_path.front() == L'"' && task_path.back() == L'"')
                            task_path = task_path.substr(1, task_path.size() - 2);
                        path = nullptr;
                        const std::wstring task_arguments = take_bstr(arguments);
                        arguments = nullptr;
                        const std::wstring exe = executable_path();
                        matches = !exe.empty() &&
                                  _wcsicmp(task_path.c_str(), exe.c_str()) == 0 &&
                                  task_arguments.find(L"--takeover") != std::wstring::npos;
                    }
                    if (path)
                        SysFreeString(path);
                    if (arguments)
                        SysFreeString(arguments);
                }
            }
        }
    }

    if (exec)
        exec->Release();
    if (action)
        action->Release();
    if (actions)
        actions->Release();
    if (principal)
        principal->Release();
    if (definition)
        definition->Release();
    if (task)
        task->Release();
    if (folder)
        folder->Release();
    service->Release();
    return matches;
}

bool fps_task_run()
{
    ComInit com;
    ITaskService* service = connect_service();
    if (!service)
        return false;

    bool started = false;
    ITaskFolder* folder = nullptr;
    IRegisteredTask* task = nullptr;
    Bstr root(L"\\");
    Bstr name(kTaskName);
    if (SUCCEEDED(service->GetFolder(root, &folder)) && folder &&
        SUCCEEDED(folder->GetTask(name, &task)) && task) {
        VARIANT parameters;
        VariantInit(&parameters);
        IRunningTask* running = nullptr;
        if (SUCCEEDED(task->Run(parameters, &running))) {
            started = true;
            if (running)
                running->Release();
        }
    }

    if (task)
        task->Release();
    if (folder)
        folder->Release();
    service->Release();
    return started;
}
