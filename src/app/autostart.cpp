#include "app/autostart.h"

#include "core/util.h"

#include <objbase.h>

#include <taskschd.h>
#pragma comment(lib, "taskschd.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

namespace autostart {
namespace {

struct ComInit {
    bool ok = false;
    ComInit() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ok = SUCCEEDED(hr);
    }
    ~ComInit() {
        if (ok) CoUninitialize();
    }
};

BSTR B(const std::wstring& s) { return SysAllocString(s.c_str()); }

ITaskService* ConnectService() {
    ITaskService* svc = nullptr;
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
                                IID_ITaskService, (void**)&svc)))
        return nullptr;
    VARIANT v;
    VariantInit(&v);
    if (FAILED(svc->Connect(v, v, v, v))) {
        svc->Release();
        return nullptr;
    }
    return svc;
}

ITaskFolder* GetRoot(ITaskService* svc) {
    ITaskFolder* root = nullptr;
    BSTR path = B(L"\\");
    svc->GetFolder(path, &root);
    SysFreeString(path);
    return root;
}

} // namespace

bool Query() {
    ComInit com;
    ITaskService* svc = ConnectService();
    if (!svc) return false;
    ITaskFolder* root = GetRoot(svc);
    bool found = false;
    if (root) {
        IRegisteredTask* task = nullptr;
        BSTR name = B(APP_TASK_NAME);
        found = SUCCEEDED(root->GetTask(name, &task)) && task != nullptr;
        SysFreeString(name);
        if (task) task->Release();
        root->Release();
    }
    svc->Release();
    return found;
}

bool Enable() {
    ComInit com;
    ITaskService* svc = ConnectService();
    if (!svc) {
        LogLine(L"autostart: connect task service failed");
        return false;
    }
    ITaskFolder* root = GetRoot(svc);
    if (!root) {
        svc->Release();
        return false;
    }
    bool ok = false;
    ITaskDefinition* def = nullptr;
    if (SUCCEEDED(svc->NewTask(0, &def))) {
        // 基本信息
        IRegistrationInfo* reg = nullptr;
        if (SUCCEEDED(def->get_RegistrationInfo(&reg)) && reg) {
            BSTR author = B(L"MouseKeyboard-Stattrack");
            reg->put_Author(author);
            SysFreeString(author);
            BSTR desc = B(L"键盘与鼠标使用统计，登录时以最高权限启动");
            reg->put_Description(desc);
            SysFreeString(desc);
            reg->Release();
        }
        // 设置
        ITaskSettings* set = nullptr;
        if (SUCCEEDED(def->get_Settings(&set)) && set) {
            set->put_StartWhenAvailable(VARIANT_TRUE);
            set->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
            set->put_StopIfGoingOnBatteries(VARIANT_FALSE);
            set->put_AllowHardTerminate(VARIANT_FALSE);
            BSTR noLimit = B(L"PT0S");
            set->put_ExecutionTimeLimit(noLimit);
            SysFreeString(noLimit);
            set->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
            set->put_Priority(3); // 3 = 普通（进程内部再提升为高优先级）
            set->Release();
        }
        // 触发器：登录时，延迟 8 秒
        ITriggerCollection* trigs = nullptr;
        if (SUCCEEDED(def->get_Triggers(&trigs)) && trigs) {
            ITrigger* trig = nullptr;
            if (SUCCEEDED(trigs->Create(TASK_TRIGGER_LOGON, &trig)) && trig) {
                ILogonTrigger* lt = nullptr;
                if (SUCCEEDED(trig->QueryInterface(IID_ILogonTrigger, (void**)&lt)) && lt) {
                    BSTR delay = B(L"PT8S");
                    lt->put_Delay(delay);
                    SysFreeString(delay);
                    lt->Release();
                }
                trig->Release();
            }
            trigs->Release();
        }
        // 动作：启动 exe
        IActionCollection* acts = nullptr;
        if (SUCCEEDED(def->get_Actions(&acts)) && acts) {
            IAction* act = nullptr;
            if (SUCCEEDED(acts->Create(TASK_ACTION_EXEC, &act)) && act) {
                IExecAction* ex = nullptr;
                if (SUCCEEDED(act->QueryInterface(IID_IExecAction, (void**)&ex)) && ex) {
                    BSTR path = B(GetExePath());
                    BSTR dir = B(GetExeDir());
                    BSTR args = B(L"/autostart");
                    ex->put_Path(path);
                    ex->put_WorkingDirectory(dir);
                    ex->put_Arguments(args);
                    SysFreeString(args);
                    SysFreeString(path);
                    SysFreeString(dir);
                    ex->Release();
                }
                act->Release();
            }
            acts->Release();
        }
        // 主体：当前用户、最高权限、交互式令牌
        IPrincipal* pr = nullptr;
        if (SUCCEEDED(def->get_Principal(&pr)) && pr) {
            pr->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN);
            pr->put_RunLevel(TASK_RUNLEVEL_HIGHEST);
            pr->Release();
        }

        IRegisteredTask* task = nullptr;
        BSTR name = B(APP_TASK_NAME);
        VARIANT empty;
        VariantInit(&empty);
        HRESULT hr = root->RegisterTaskDefinition(name, def, TASK_CREATE_OR_UPDATE, empty, empty,
                                                 TASK_LOGON_INTERACTIVE_TOKEN, empty, &task);
        ok = SUCCEEDED(hr);
        LogLine(L"autostart enable: hr=0x%08X", (unsigned)hr);
        if (task) task->Release();
        SysFreeString(name);
        def->Release();
    }
    root->Release();
    svc->Release();
    return ok;
}

bool Disable() {
    ComInit com;
    ITaskService* svc = ConnectService();
    if (!svc) return false;
    ITaskFolder* root = GetRoot(svc);
    bool ok = false;
    if (root) {
        BSTR name = B(APP_TASK_NAME);
        HRESULT hr = root->DeleteTask(name, 0);
        ok = SUCCEEDED(hr);
        LogLine(L"autostart disable: hr=0x%08X", (unsigned)hr);
        SysFreeString(name);
        root->Release();
    }
    svc->Release();
    return ok;
}

} // namespace autostart
