// Core logic: settings, game watcher, controller replug, autostart.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <objbase.h>
#include <winioctl.h>
#include <usbioctl.h>
#include <initguid.h>  // defines GUID_DEVINTERFACE_USB_HUB in this file
#include <usbiodef.h>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "cfgmgr32.lib")
#pragma comment(lib, "ole32.lib")

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <regex>
#include <sstream>
#include <thread>

#include "app.h"
#include "json.h"
#include "toast.h"

std::mutex g_mu;
Settings g_cfg;
std::vector<std::string> g_logs;
bool g_gameOn = false;
std::string g_phase = "idle";
std::string g_lastFix;
std::atomic<unsigned> g_stateVersion{0};

static std::wstring g_cfgPath;
static const wchar_t* kTaskName = L"cynexc\\NFS Controller Fix";

// ---------- string helpers ----------
std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string Trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n"), e = s.find_last_not_of(" \t\r\n");
    return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
}

static std::string NowHMS() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    char buf[16];
    snprintf(buf, sizeof buf, "%02d:%02d:%02d", t.wHour, t.wMinute, t.wSecond);
    return buf;
}

static std::wstring Env(const wchar_t* name) {
    std::wstring buf(32767, L'\0');
    DWORD n = GetEnvironmentVariableW(name, buf.data(), DWORD(buf.size()));
    return (n && n < buf.size()) ? buf.substr(0, n) : std::wstring();
}

static std::wstring ExePath() {
    std::wstring p(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, p.data(), DWORD(p.size()));
        if (n < p.size()) { p.resize(n); return p; }
        p.resize(p.size() * 2);
    }
}

// Quote one argument per the CommandLineToArgvW rules.
static std::wstring QuoteArg(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring o = L"\"";
    size_t bs = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { ++bs; continue; }
        if (c == L'"') { o.append(bs * 2 + 1, L'\\'); o += c; bs = 0; continue; }
        o.append(bs, L'\\');
        bs = 0;
        o += c;
    }
    o.append(bs * 2, L'\\');
    return o + L"\"";
}

static void Bump() { g_stateVersion.fetch_add(1); }

void Logf(const std::string& line) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_logs.push_back(NowHMS() + "  " + line);
        if (g_logs.size() > 60) g_logs.erase(g_logs.begin(), g_logs.end() - 60);
    }
    Bump();
}

static void SetPhase(const char* p) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_phase = p;
    }
    Bump();
}

bool PopupsEnabled() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_cfg.popups;
}

std::string SoundMode() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_cfg.sound;
}

// ---------- settings ----------
static bool ReadFileAll(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char buf[4096];
    DWORD n;
    while (ReadFile(h, buf, sizeof buf, &n, nullptr) && n) out.append(buf, n);
    CloseHandle(h);
    return true;
}

static bool WriteFileAll(const std::wstring& path, const std::string& data) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n;
    BOOL ok = WriteFile(h, data.data(), DWORD(data.size()), &n, nullptr);
    CloseHandle(h);
    return ok && n == data.size();
}

std::wstring AppDir() { return Env(L"APPDATA") + L"\\cynexc"; }

void LoadCfg() {
    std::wstring dir = AppDir();
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
#ifndef NFSFIX_NO_ELEVATE
    g_cfgPath = dir + L"\\nfs-controller-fix.json";
#else  // test builds never touch the real settings
    g_cfgPath = dir + L"\\nfs-controller-fix.test.json";
#endif
    std::string data;
    json::Value v;
    if (!ReadFileAll(g_cfgPath, data) || !json::parse(data, v) || v.type != json::Value::Object) return;
    Settings& s = g_cfg;
    if (auto x = v.get("enabled"); x && x->type == json::Value::Bool) s.enabled = x->b;
    if (auto x = v.get("delay"); x && x->type == json::Value::Number) s.delay = int(x->n);
    if (auto x = v.get("process"); x && x->type == json::Value::String) s.process = x->s;
    if (auto x = v.get("match"); x && x->type == json::Value::String) s.match = x->s;
    if (auto x = v.get("popups"); x && x->type == json::Value::Bool) s.popups = x->b;
    if (auto x = v.get("sound"); x && x->type == json::Value::String) s.sound = x->s;
    if (s.sound != "voice" && s.sound != "chime" && s.sound != "off") s.sound = "voice";
    if (auto x = v.get("device"); x && x->type == json::Value::String) s.device = x->s;
    if (s.delay < 5) s.delay = 5;
    if (s.delay > 300) s.delay = 300;
    if (Trim(s.process).empty()) s.process = kDefaultProcess;
}

void SaveCfg() {
    const Settings& s = g_cfg;
    std::ostringstream o;
    o << "{\n  \"enabled\": " << json::boolean(s.enabled) << ",\n  \"delay\": " << s.delay
      << ",\n  \"process\": " << json::quote(s.process) << ",\n  \"match\": " << json::quote(s.match)
      << ",\n  \"popups\": " << json::boolean(s.popups) << ",\n  \"sound\": " << json::quote(s.sound) << ",\n  \"device\": " << json::quote(s.device) << "\n}";
    WriteFileAll(g_cfgPath, o.str());
}

// ---------- admin ----------
bool IsAdmin() {
    HANDLE tok;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION el{};
    DWORD n;
    BOOL ok = GetTokenInformation(tok, TokenElevation, &el, sizeof el, &n);
    CloseHandle(tok);
    return ok && el.TokenIsElevated;
}

bool RelaunchAsAdmin(bool background) {
    std::wstring exe = ExePath();
    INT_PTR r = (INT_PTR)ShellExecuteW(nullptr, L"runas", exe.c_str(), background ? L"--background" : L"",
                                      nullptr, SW_SHOWNORMAL);
    return r > 32;
}

// ---------- process detection ----------
static bool ProcRunning(const std::string& name) {
    std::wstring w = Widen(name);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e{sizeof e};
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) {
        if (_wcsicmp(e.szExeFile, w.c_str()) == 0) { found = true; break; }
    }
    CloseHandle(snap);
    return found;
}

// ---------- hidden child processes ----------
struct RunResult {
    bool started = false;
    DWORD exitCode = 1;
    std::string output;  // stdout (+ stderr when combined)
};

// Runs cmdline with no window and captures its output. extraEnv entries are "NAME=value".
static RunResult Run(const std::wstring& cmdline, const std::vector<std::wstring>& extraEnv = {},
                     bool combined = false) {
    RunResult res;
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return res;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             OPEN_EXISTING, 0, nullptr);

    std::vector<wchar_t> envBlock;
    if (!extraEnv.empty()) {
        if (wchar_t* cur = GetEnvironmentStringsW()) {
            for (wchar_t* p = cur; *p; p += wcslen(p) + 1) {
                bool overridden = false;
                for (auto& x : extraEnv)
                    if (_wcsnicmp(p, x.c_str(), x.find(L'=') + 1) == 0) overridden = true;
                if (!overridden) envBlock.insert(envBlock.end(), p, p + wcslen(p) + 1);
            }
            FreeEnvironmentStringsW(cur);
        }
        for (auto& x : extraEnv) envBlock.insert(envBlock.end(), x.c_str(), x.c_str() + x.size() + 1);
        envBlock.push_back(L'\0');
    }

    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nul;
    si.hStdOutput = wr;
    si.hStdError = combined ? wr : nul;
    PROCESS_INFORMATION pi{};
    std::wstring cl = cmdline;
    DWORD flags = CREATE_NO_WINDOW | (envBlock.empty() ? 0 : CREATE_UNICODE_ENVIRONMENT);
    BOOL ok = CreateProcessW(nullptr, cl.data(), nullptr, nullptr, TRUE, flags,
                             envBlock.empty() ? nullptr : envBlock.data(), nullptr, &si, &pi);
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) { CloseHandle(rd); return res; }
    res.started = true;
    char buf[4096];
    DWORD n;
    while (ReadFile(rd, buf, sizeof buf, &n, nullptr) && n) res.output.append(buf, n);
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &res.exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return res;
}

static std::wstring SystemTool(const wchar_t* rel) {
    wchar_t dir[MAX_PATH];
    GetSystemDirectoryW(dir, MAX_PATH);
    return std::wstring(dir) + L"\\" + rel;
}

// ---------- controller control (SetupAPI, same API Device Manager uses) ----------
// No PowerShell or WMI: works even when the "Windows Management Instrumentation"
// service is disabled.
static const wchar_t* kClasses[] = {L"XnaComposite", L"HIDClass", L"XboxComposite", L"XboxGipComposite"};

static std::wstring RegProp(HDEVINFO set, SP_DEVINFO_DATA& d, DWORD prop) {
    wchar_t buf[512];
    DWORD type = 0;
    if (!SetupDiGetDeviceRegistryPropertyW(set, &d, prop, &type, reinterpret_cast<PBYTE>(buf), sizeof buf - 2,
                                           nullptr) ||
        type != REG_SZ)
        return {};
    buf[511] = 0;
    return buf;
}

static std::string LastErrorText(DWORD e) {
    wchar_t* msg = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, e, 0, reinterpret_cast<LPWSTR>(&msg), 0, nullptr);
    std::string s = msg ? Trim(Narrow(msg)) : std::string();
    if (msg) LocalFree(msg);
    char code[16];
    snprintf(code, sizeof code, "0x%08lX", e);
    return s.empty() ? std::string("error ") + code : s + " (" + code + ")";
}

// Present controllers matching the name filter that are working, or disabled
// (Device Manager problem 22, e.g. left disabled by an interrupted fix). The caller owns `set`.
struct Found {
    SP_DEVINFO_DATA data;
    Device dev;
    bool disabled = false;
};

static HDEVINFO FindControllers(const std::string& match, std::vector<Found>& out, std::string& err) {
    std::wregex re;
    try {
        re = std::wregex(Widen(match), std::regex::ECMAScript | std::regex::icase);
    } catch (const std::regex_error&) {
        err = "The controller name filter under Advanced is not a valid pattern.";
        return INVALID_HANDLE_VALUE;
    }
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) {
        err = "Could not read the device list: " + LastErrorText(GetLastError());
        return set;
    }
    SP_DEVINFO_DATA d{sizeof d};
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &d); ++i) {
        std::wstring cls = RegProp(set, d, SPDRP_CLASS);
        bool wanted = false;
        for (auto c : kClasses)
            if (_wcsicmp(c, cls.c_str()) == 0) wanted = true;
        if (!wanted) continue;
        std::wstring name = RegProp(set, d, SPDRP_FRIENDLYNAME);
        if (name.empty()) name = RegProp(set, d, SPDRP_DEVICEDESC);  // what Device Manager shows
        if (name.empty() || !std::regex_search(name, re)) continue;
        ULONG status = 0, problem = 0;
        if (CM_Get_DevNode_Status(&status, &problem, d.DevInst, 0) != CR_SUCCESS) continue;
        bool working = (status & DN_STARTED) && !(status & DN_HAS_PROBLEM);
        bool disabled = (status & DN_HAS_PROBLEM) && problem == CM_PROB_DISABLED;
        if (!working && !disabled) continue;
        wchar_t id[MAX_DEVICE_ID_LEN];
        if (!SetupDiGetDeviceInstanceIdW(set, &d, id, MAX_DEVICE_ID_LEN, nullptr)) continue;
        Found f{d, {}, disabled};
        f.dev.friendlyName = Narrow(name);
        f.dev.instanceId = Narrow(id);
        f.dev.cls = Narrow(cls);
        wchar_t desc[256];
        f.dev.category = SetupDiGetClassDescriptionW(&d.ClassGuid, desc, 256, nullptr) ? Narrow(desc) : f.dev.cls;
        if (disabled) f.dev.category += " \xC2\xB7 disabled (Fix now re-enables it)";
        out.push_back(f);
    }
    return set;
}

static std::string ClassDescription(const std::string& guid) {
    GUID g;
    std::wstring w = Widen(guid);
    if (guid.empty() || FAILED(CLSIDFromString(w.c_str(), &g))) return {};
    wchar_t buf[256];
    if (!SetupDiGetClassDescriptionW(&g, buf, 256, nullptr)) return {};
    return Narrow(buf);
}

std::vector<Device> ListDevices() {
    std::string match;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        match = g_cfg.match;
    }
    std::vector<Found> found;
    std::string err;
    HDEVINFO set = FindControllers(match, found, err);
    if (set != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(set);
    else Logf(err);
    std::vector<Device> out;
    for (auto& f : found) out.push_back(f.dev);
#ifdef NFSFIX_FAKE_DEVICES  // test builds only: populate the dropdown without hardware
    out.push_back({"Xbox Wireless Controller", "USB\\VID_045E&PID_0B12\\FAKE1", "XboxGipComposite",
                   "Xbox Peripherals"});
    out.push_back({"DualSense Wireless Controller", "HID\\VID_054C&PID_0CE6\\FAKE2", "HIDClass",
                   ClassDescription("{745a17a0-74d3-11d0-b6fe-00a0c90f57da}")});
#endif
    return out;
}

static bool SetDeviceState(HDEVINFO set, SP_DEVINFO_DATA& d, DWORD state) {
    SP_PROPCHANGE_PARAMS p{};
    p.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
    p.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
    p.StateChange = state;
    p.Scope = DICS_FLAG_GLOBAL;
    return SetupDiSetClassInstallParamsW(set, &d, &p.ClassInstallHeader, sizeof p) &&
           SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, set, &d);
}

static std::string CrText(CONFIGRET cr) {
    char code[16];
    snprintf(code, sizeof code, "CR 0x%02lX", cr);
    DWORD e = CM_MapCrToWin32Err(cr, 0);
    return e ? LastErrorText(e) + ", " + code : std::string(code);
}

// Waits until the device with this instance id is back and running.
static bool WaitStarted(const std::wstring& id, DWORD ms) {
    for (DWORD t = 0; t <= ms; t += 250) {
        DEVINST dn;
        ULONG st = 0, prob = 0;
        if (CM_Locate_DevNodeW(&dn, const_cast<wchar_t*>(id.c_str()), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
            CM_Get_DevNode_Status(&st, &prob, dn, 0) == CR_SUCCESS && (st & DN_STARTED) && !(st & DN_HAS_PROBLEM))
            return true;
        Sleep(250);
    }
    return false;
}

// ---------- USB port power-cycle: an electrical unplug/replug ----------
// Unlike disable/remove, this can't be vetoed by a program (e.g. the game) that has
// the controller open, exactly like pulling the cable.
// GUID_DEVINTERFACE_USB_HUB (usbiodef.h), defined here so no extra library is needed.
static const GUID kUsbHubInterface = {0xf18a0e88, 0xc30c, 0x11d0, {0x88, 0x15, 0x00, 0xa0, 0xc9, 0x06, 0xbe, 0xd8}};

static bool HubInterfacePath(DEVINST hub, std::wstring& path) {
    wchar_t id[MAX_DEVICE_ID_LEN];
    if (CM_Get_Device_IDW(hub, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) return false;
    ULONG len = 0;
    GUID g = kUsbHubInterface;
    if (CM_Get_Device_Interface_List_SizeW(&len, &g, id, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS ||
        len < 2)
        return false;
    std::vector<wchar_t> buf(len);
    if (CM_Get_Device_Interface_ListW(&g, id, buf.data(), len, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS ||
        !buf[0])
        return false;
    path = buf.data();
    return true;
}

static bool CycleUsbPort(DEVINST dn, std::string& err) {
    DEVINST node = dn, parent;
    while (CM_Get_Parent(&parent, node, 0) == CR_SUCCESS) {
        std::wstring hub;
        if (HubInterfacePath(parent, hub)) {
            ULONG port = 0, size = sizeof port, type = 0;
            if (CM_Get_DevNode_Registry_PropertyW(node, CM_DRP_ADDRESS, &type, &port, &size, 0) != CR_SUCCESS ||
                !port) {
                err = "could not find which USB port it uses";
                return false;
            }
            HANDLE h = CreateFileW(hub.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                err = "could not open the USB hub: " + LastErrorText(GetLastError());
                return false;
            }
            USB_CYCLE_PORT_PARAMS p{port, 0};
            DWORD ret = 0;
            BOOL ok = DeviceIoControl(h, IOCTL_USB_HUB_CYCLE_PORT, &p, sizeof p, &p, sizeof p, &ret, nullptr);
            DWORD e = GetLastError();
            CloseHandle(h);
            if (!ok) {
                err = "power-cycling USB port " + std::to_string(port) + " failed: " + LastErrorText(e);
                return false;
            }
            return true;
        }
        node = parent;
    }
    err = "not a USB device (e.g. Bluetooth)";
    return false;
}

static std::string VetoText(PNP_VETO_TYPE v, const wchar_t* name) {
    switch (v) {
        case PNP_VetoOutstandingOpen: return "a program has the controller open (probably the game)";
        case PNP_VetoWindowsApp: return "the app " + Narrow(name);
        case PNP_VetoWindowsService: return "the service " + Narrow(name);
        case PNP_VetoDriver: return "its driver";
        case PNP_VetoNonDisableable: return "Windows (this device can't be disabled)";
        case PNP_VetoInsufficientRights: return "missing admin rights";
        default: return (name && *name ? Narrow(name) : std::string("another program")) + " (veto type " +
                        std::to_string(int(v)) + ")";
    }
}

// Replugs one device. Tries four ways, first that works wins:
//  1. power-cycle its USB port (electrical replug; can't be blocked by the game)
//  2. installer disable/enable (what Device Manager's Disable does)
//  3. direct Plug and Play disable/enable (skips the installer)
//  4. software unplug + "scan for hardware changes" on its parent
// Problem 22 = disabled in Device Manager.
static bool IsDisabled(const std::wstring& id) {
    DEVINST dn;
    ULONG st = 0, prob = 0;
    return CM_Locate_DevNodeW(&dn, const_cast<wchar_t*>(id.c_str()), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
           CM_Get_DevNode_Status(&st, &prob, dn, 0) == CR_SUCCESS && (st & DN_HAS_PROBLEM) &&
           prob == CM_PROB_DISABLED;
}

// Clears a (persistent) disable and starts the device: what Device Manager's "Enable device"
// does, with a direct fallback. Uses a fresh device handle, so it also works after a replug.
static bool EnableById(const std::wstring& id) {
    HDEVINFO s = SetupDiCreateDeviceInfoList(nullptr, nullptr);
    if (s != INVALID_HANDLE_VALUE) {
        SP_DEVINFO_DATA d{sizeof d};
        if (SetupDiOpenDeviceInfoW(s, id.c_str(), nullptr, 0, &d)) SetDeviceState(s, d, DICS_ENABLE);
        SetupDiDestroyDeviceInfoList(s);
    }
    if (!WaitStarted(id, 3000)) {
        DEVINST dn;
        if (CM_Locate_DevNodeW(&dn, const_cast<wchar_t*>(id.c_str()), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS)
            CM_Enable_DevNode(dn, 0);
    }
    return WaitStarted(id, 5000);
}

static bool ReplugOne(HDEVINFO set, Found& f) {
    const std::string& name = f.dev.friendlyName;
    const std::wstring id = Widen(f.dev.instanceId);
    DEVINST dn = f.data.DevInst, parent = 0;
    CM_Get_Parent(&parent, dn, 0);

    // 0. Left disabled (e.g. by an interrupted fix)? Enabling it is the fix.
    if (f.disabled) {
        Logf(name + " is disabled in Device Manager \xE2\x80\x94 re-enabling\xE2\x80\xA6");
        if (EnableById(id)) {
            Logf("Re-enabled " + name + ".");
            return true;
        }
        Logf("Could not re-enable " + name + " \xE2\x80\x94 enable it in Device Manager.");
        return false;
    }

    // 1. USB port power-cycle
    std::string perr;
    if (CycleUsbPort(dn, perr)) {
        Sleep(1500);  // let the hub drop and re-detect it
        if (WaitStarted(id, 15000)) {
            Logf("Replugged " + name + " (USB port power-cycle).");
            return true;
        }
        if (IsDisabled(id)) {  // came back with a leftover "disabled" flag
            Logf(name + " came back disabled \xE2\x80\x94 re-enabling\xE2\x80\xA6");
            if (EnableById(id)) {
                Logf("Replugged " + name + " (USB port power-cycle + re-enable).");
                return true;
            }
        }
        Logf("USB port was power-cycled but " + name +
             " hasn't come back within 15 s \xE2\x80\x94 if it stays missing, unplug and replug it.");
        return false;  // don't poke a device that is still re-enumerating
    }
    Logf("USB port method: " + perr + "; trying installer\xE2\x80\xA6");

    // 2. installer
    if (SetDeviceState(set, f.data, DICS_DISABLE)) {
        Sleep(2000);
        bool on = SetDeviceState(set, f.data, DICS_ENABLE);
        if (!on) { Sleep(1000); on = SetDeviceState(set, f.data, DICS_ENABLE); }
        if (on && WaitStarted(id, 5000)) {
            Logf("Replugged " + name + " (installer).");
            return true;
        }
        Logf("Installer method did not bring " + name + " back; trying direct\xE2\x80\xA6");
        EnableById(id);  // never leave it disabled
    } else {
        Logf("Installer method: " + LastErrorText(GetLastError()) + "; trying direct\xE2\x80\xA6");
        // A refused disable can still be saved for the next reconnect: undo it right away.
        SetDeviceState(set, f.data, DICS_ENABLE);
    }

    // 2. direct PnP disable/enable
    CONFIGRET cr = CM_Disable_DevNode(dn, CM_DISABLE_UI_NOT_OK);
    if (cr == CR_SUCCESS) {
        Sleep(2000);
        cr = CM_Enable_DevNode(dn, 0);
        if (cr != CR_SUCCESS) { Sleep(1000); cr = CM_Enable_DevNode(dn, 0); }
        if (cr == CR_SUCCESS && WaitStarted(id, 5000)) {
            Logf("Replugged " + name + " (direct).");
            return true;
        }
        Logf("Direct method could not re-enable " + name + ": " + CrText(cr) + "; trying unplug\xE2\x80\xA6");
        CM_Enable_DevNode(dn, 0);  // make sure it isn't left disabled
    } else {
        Logf("Direct method: " + CrText(cr) + "; trying unplug\xE2\x80\xA6");
    }

    // 3. software unplug, then rescan the parent (like re-inserting the cable)
    PNP_VETO_TYPE veto = PNP_VetoTypeUnknown;
    wchar_t vetoName[MAX_PATH] = L"";
    cr = CM_Query_And_Remove_SubTreeW(dn, &veto, vetoName, MAX_PATH, CM_REMOVE_NO_RESTART | CM_REMOVE_UI_NOT_OK);
    if (cr == CR_SUCCESS) Sleep(2000);
    else if (cr == CR_REMOVE_VETOED)
        Logf("Unplug blocked: " + VetoText(veto, vetoName) + ".");
    else
        Logf("Unplug method: " + CrText(cr) + ".");
    if (parent) CM_Reenumerate_DevNode(parent, CM_REENUMERATE_SYNCHRONOUS);
    CM_Setup_DevNode(dn, CM_SETUP_DEVNODE_READY);
    if (cr == CR_SUCCESS && WaitStarted(id, 8000)) {
        Logf("Replugged " + name + " (unplug + rescan).");
        return true;
    }
    if (!WaitStarted(id, 0))
        Logf(name + " is not running now \xE2\x80\x94 unplug and replug it, or use Scan for hardware changes in "
             "Device Manager.");
    return false;
}

void Replug(const std::string& reason) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_phase == "fixing") return;
        g_phase = "fixing";
    }
    Bump();
    Logf("Replugging controller (" + reason + ")\xE2\x80\xA6");
    std::string match, want;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        match = g_cfg.match;
        want = g_cfg.device;
    }
    std::vector<Found> found;
    std::string err;
    HDEVINFO set = FindControllers(match, found, err);
    if (set == INVALID_HANDLE_VALUE) {
        Logf("Failed: " + err);
        Toast("Controller fix failed", "Couldn't read devices \xE2\x80\x94 see the app.", ToastFail, "Controller fix failed.");
        SetPhase("idle");
        return;
    }
    if (!want.empty())
        found.erase(std::remove_if(found.begin(), found.end(),
                                   [&](const Found& f) { return _stricmp(f.dev.instanceId.c_str(), want.c_str()) != 0; }),
                    found.end());
    // Skip devices that sit under another device in the list (e.g. the "HID-compliant game
    // controller" child of an Xbox 360 pad): replugging the parent already resets them.
    {
        auto isAncestorIn = [&](DEVINST node) {
            DEVINST cur = node, parent;
            while (CM_Get_Parent(&parent, cur, 0) == CR_SUCCESS) {
                for (auto& f : found)
                    if (f.data.DevInst == parent) return true;
                cur = parent;
            }
            return false;
        };
        std::vector<Found> top;
        for (auto& f : found)
            if (!isAncestorIn(f.data.DevInst)) top.push_back(f);
        found.swap(top);
    }

    if (found.empty()) {
        Logf("Selected controller not found \xE2\x80\x94 is it connected? Pick it again under Controller to fix.");
        Toast("Controller fix failed", "Controller not found. Is it connected?", ToastFail, "Controller fix failed. Controller not found.");
    } else {
        std::string names, failed;
        for (auto& f : found) {
            if (ReplugOne(set, f)) names += (names.empty() ? "" : " | ") + f.dev.friendlyName;
            else failed += (failed.empty() ? "" : " | ") + f.dev.friendlyName;
        }
        if (names.empty()) {
            Logf("Failed: no method could replug " + failed + ".");
            Toast("Controller fix failed", "Couldn't replug \xE2\x80\x94 try Fix now in the app.", ToastFail, "Controller fix failed.");
        } else {
            Logf("Done \xE2\x9C\x93 " + names);
            if (!failed.empty()) Logf("Not replugged: " + failed);
            Toast("Controller fixed \xE2\x9C\x93", "Re-detected: " + names, ToastOK, "Controller fixed successfully.");
            std::lock_guard<std::mutex> lk(g_mu);
            g_lastFix = NowHMS();
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    SetPhase("idle");
}

// ---------- watcher ----------
static void WatchLoop() {
    for (;;) {
        std::string name;
        bool en;
        int delay;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            name = g_cfg.process;
            en = g_cfg.enabled;
            delay = g_cfg.delay;
        }
        bool running = ProcRunning(name);
        bool was;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            was = g_gameOn;
            g_gameOn = running;
        }
        if (running != was) Bump();
        if (running && !was) {
            Logf(name + " detected.");
            if (en) {
                Toast("NFS Unbound detected", "Controller fix runs in " + std::to_string(delay) + "s\xE2\x80\xA6",
                      ToastWait,
                      "Need for Speed detected. Fixing your controller in " + std::to_string(delay) + " seconds.");
                std::thread([name, delay] {
                    SetPhase("waiting");
                    Logf("Waiting " + std::to_string(delay) + "s for the main menu\xE2\x80\xA6");
                    std::this_thread::sleep_for(std::chrono::seconds(delay));
                    SetPhase("idle");
                    if (ProcRunning(name)) Replug("auto");
                }).detach();
            } else {
                Toast("NFS Unbound detected", "Auto-fix is off \xE2\x80\x94 open the app to fix manually.", ToastInfo,
                      "Need for Speed detected. Auto fix is off.");
            }
        } else if (!running && was) {
            Logf(name + " closed.");
        }
        std::this_thread::sleep_for(std::chrono::seconds(3));
    }
}

void StartWatcher() { std::thread(WatchLoop).detach(); }

// ---------- autostart (Task Scheduler, runs elevated at logon, no UAC prompt) ----------
static std::wstring XmlEscape(const std::wstring& s) {
    std::wstring o;
    for (wchar_t c : s) {
        switch (c) {
            case L'&': o += L"&amp;"; break;
            case L'<': o += L"&lt;"; break;
            case L'>': o += L"&gt;"; break;
            case L'"': o += L"&quot;"; break;
            default: o += c;
        }
    }
    return o;
}

static std::wstring Schtasks() { return QuoteArg(SystemTool(L"schtasks.exe")); }

bool AutostartOn() {
    RunResult r = Run(Schtasks() + L" /Query /TN " + QuoteArg(kTaskName));
    return r.started && r.exitCode == 0;
}

bool SetAutostart(bool on, std::string& err) {
    RunResult r;
    if (on) {
        std::wstring user = XmlEscape(Env(L"USERDOMAIN") + L"\\" + Env(L"USERNAME"));
        std::wstring xml =
            L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
            L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
            L" <RegistrationInfo><Description>" + Widen(kAppName) + L" by cynexc</Description></RegistrationInfo>\r\n"
            L" <Triggers><LogonTrigger><Enabled>true</Enabled><UserId>" + user +
            L"</UserId><Delay>PT10S</Delay></LogonTrigger></Triggers>\r\n"
            L" <Principals><Principal id=\"Author\"><UserId>" + user +
            L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
            L" <Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>"
            L"<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries><StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>"
            L"<ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Enabled>true</Enabled></Settings>\r\n"
            L" <Actions Context=\"Author\"><Exec><Command>" + XmlEscape(ExePath()) +
            L"</Command><Arguments>--background</Arguments></Exec></Actions>\r\n"
            L"</Task>";
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        std::wstring file = std::wstring(tmp) + L"cx-nfsfix-task.xml";
        std::string bytes = "\xFF\xFE";  // UTF-16 LE BOM
        bytes.append(reinterpret_cast<const char*>(xml.data()), xml.size() * sizeof(wchar_t));
        if (!WriteFileAll(file, bytes)) { err = "could not write task file"; return false; }
        r = Run(Schtasks() + L" /Create /F /TN " + QuoteArg(kTaskName) + L" /XML " + QuoteArg(file), {}, true);
        DeleteFileW(file.c_str());
    } else {
        r = Run(Schtasks() + L" /Delete /F /TN " + QuoteArg(kTaskName), {}, true);
    }
    if (!r.started || r.exitCode != 0) {
        // schtasks prints in the console (OEM) code page.
        const std::string& out = r.output;
        int n = MultiByteToWideChar(CP_OEMCP, 0, out.data(), int(out.size()), nullptr, 0);
        std::wstring w(n, L'\0');
        MultiByteToWideChar(CP_OEMCP, 0, out.data(), int(out.size()), w.data(), n);
        err = Trim(Narrow(w));
        if (err.empty()) err = "schtasks failed";
        return false;
    }
    return true;
}
