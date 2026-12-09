// Shared state and core functions (core.cpp) used by the window (ui.cpp).
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

constexpr const char* kAppName = "NFS Unbound Controller Fix";
constexpr const char* kDefaultProcess = "NeedForSpeedUnbound.exe";

struct Settings {
    bool enabled = true;
    int delay = 40;  // seconds, 5..120 in the UI
    std::string process = kDefaultProcess;
    std::string match = "Xbox|XINPUT|Wireless Controller|DualSense|Gamepad|Game Controller";
    bool popups = true;
    std::string sound = "voice";  // voice | chime | off: spoken/chime alerts (work in fullscreen)
    std::string device;  // PnP InstanceId; empty = all detected
};

struct Device {
    std::string friendlyName, instanceId, cls;
    std::string category;  // Device Manager category, e.g. "Xbox Peripherals"
};

// Everything below is guarded by g_mu.
extern std::mutex g_mu;
extern Settings g_cfg;
extern std::vector<std::string> g_logs;
extern bool g_gameOn;
extern std::string g_phase;  // idle | waiting | fixing
extern std::string g_lastFix;

// Bumped whenever logs/phase/game state change, so the window knows to repaint.
extern std::atomic<unsigned> g_stateVersion;

void Logf(const std::string& line);
void LoadCfg();
void SaveCfg();  // caller holds g_mu

bool IsAdmin();
bool RelaunchAsAdmin(bool background);

void StartWatcher();
void Replug(const std::string& reason);  // blocking; run on a worker thread
std::vector<Device> ListDevices();       // blocking (PowerShell)

bool AutostartOn();                                 // blocking (schtasks)
bool SetAutostart(bool on, std::string& errOut);    // blocking (schtasks)

std::wstring Widen(const std::string& s);
std::string Narrow(const std::wstring& w);
std::string Trim(const std::string& s);
std::wstring AppDir();
