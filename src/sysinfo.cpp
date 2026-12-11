// Winsock 2 must come before windows.h for the network adapter list.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include "sysinfo.h"

#include "crash.h"

#include <atomic>
#include <bluetoothapis.h>
#include <endpointvolume.h>
#include <iphlpapi.h>
#include <mmdeviceapi.h>
#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <powrprof.h>
#include <shellapi.h>
#include <wbemidl.h>
#include <wlanapi.h>

#include <condition_variable>
#include <thread>

namespace {

HWND g_notify = nullptr;
std::mutex g_mu;
sys::Status g_status;
std::vector<sys::Network> g_networks;

// ---------------------------------------------------------------------------------------------
// Volume

class VolumeCallback : public IAudioEndpointVolumeCallback {
public:
    virtual ~VolumeCallback() = default;
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&ref_); }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = InterlockedDecrement(&ref_);
        if (!r) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** p) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioEndpointVolumeCallback)) {
            *p = static_cast<IAudioEndpointVolumeCallback*>(this);
            AddRef();
            return S_OK;
        }
        *p = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA d) override {
        if (d) {
            std::lock_guard<std::mutex> lock(g_mu);
            g_status.volume = d->fMasterVolume;
            g_status.muted = d->bMuted != FALSE;
        }
        if (g_notify) PostMessageW(g_notify, WM_MC_STATUS, 0, 0);
        return S_OK;
    }

private:
    LONG ref_ = 1;
};

ComPtr<IAudioEndpointVolume> g_vol;
VolumeCallback* g_volCb = nullptr;
double g_volCheckedAt = 0;

void EnsureVolume() {
    const double now = mc::Now();
    if (g_vol && now - g_volCheckedAt < 8.0) return;
    g_volCheckedAt = now;
    // The default speaker can change (headphones plugged in): look it up again now and then.
    ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return;
    ComPtr<IMMDevice> dev;
    if (FAILED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, &dev))) {
        if (g_vol && g_volCb) g_vol->UnregisterControlChangeNotify(g_volCb);
        g_vol.Reset();
        return;
    }
    ComPtr<IAudioEndpointVolume> vol;
    if (FAILED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                             reinterpret_cast<void**>(vol.GetAddressOf()))))
        return;
    if (g_vol.Get() == vol.Get()) return;
    if (g_vol && g_volCb) g_vol->UnregisterControlChangeNotify(g_volCb);
    g_vol = vol;
    if (!g_volCb) g_volCb = new VolumeCallback();
    g_vol->RegisterControlChangeNotify(g_volCb);
}

// ---------------------------------------------------------------------------------------------
// Wifi

HANDLE g_wlan = nullptr;
GUID g_wlanIf = {};
bool g_haveIf = false;

std::atomic<bool> g_joining{false};
std::atomic<double> g_joinSince{0};

void WINAPI WlanNotify(PWLAN_NOTIFICATION_DATA d, PVOID) {
    if (!d || !g_notify) return;
    if (d->NotificationSource == WLAN_NOTIFICATION_SOURCE_ACM) {
        // Joining a network: the menu bar's Wi-Fi icon sweeps until it is in (or it failed).
        switch (d->NotificationCode) {
        case wlan_notification_acm_connection_start:
            g_joining = true;
            g_joinSince = mc::Now();
            break;
        case wlan_notification_acm_connection_complete:
        case wlan_notification_acm_connection_attempt_fail:
        case wlan_notification_acm_disconnected:
        case wlan_notification_acm_interface_removal: g_joining = false; break;
        default: break;
        }
    }
    if (d->NotificationSource == WLAN_NOTIFICATION_SOURCE_ACM &&
        d->NotificationCode == wlan_notification_acm_scan_complete)
        PostMessageW(g_notify, WM_MC_NETWORKS, 0, 0);
    else
        PostMessageW(g_notify, WM_MC_STATUS, 0, 0);
}

void OpenWlan() {
    if (g_wlan) return;
    DWORD ver = 0;
    if (WlanOpenHandle(2, nullptr, &ver, &g_wlan) != ERROR_SUCCESS) {
        g_wlan = nullptr;
        return;
    }
    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    if (WlanEnumInterfaces(g_wlan, nullptr, &list) == ERROR_SUCCESS && list) {
        if (list->dwNumberOfItems > 0) {
            g_wlanIf = list->InterfaceInfo[0].InterfaceGuid;
            g_haveIf = true;
        }
        WlanFreeMemory(list);
    }
    WlanRegisterNotification(g_wlan, WLAN_NOTIFICATION_SOURCE_ACM | WLAN_NOTIFICATION_SOURCE_MSM, TRUE, WlanNotify,
                             nullptr, nullptr, nullptr);
}

int BarsFor(ULONG quality) { return quality >= 67 ? 3 : quality >= 34 ? 2 : quality > 0 ? 1 : 0; }

std::wstring SsidText(const DOT11_SSID& s) {
    std::string raw(reinterpret_cast<const char*>(s.ucSSID), std::min<ULONG>(s.uSSIDLength, 32));
    return mc::Utf8ToWide(raw);
}

void ReadWifi(sys::Status& st) {
    OpenWlan();
    st.wifiAdapter = g_wlan && g_haveIf;
    if (!st.wifiAdapter) return;
    DWORD size = 0;
    PWLAN_RADIO_STATE radio = nullptr;
    WLAN_OPCODE_VALUE_TYPE type;
    st.wifiOn = true;
    if (WlanQueryInterface(g_wlan, &g_wlanIf, wlan_intf_opcode_radio_state, nullptr, &size,
                           reinterpret_cast<PVOID*>(&radio), &type) == ERROR_SUCCESS &&
        radio) {
        bool on = false;
        for (DWORD i = 0; i < radio->dwNumberOfPhys; ++i)
            if (radio->PhyRadioState[i].dot11SoftwareRadioState == dot11_radio_state_on &&
                radio->PhyRadioState[i].dot11HardwareRadioState == dot11_radio_state_on)
                on = true;
        st.wifiOn = on;
        WlanFreeMemory(radio);
    }
    PWLAN_CONNECTION_ATTRIBUTES conn = nullptr;
    st.wifiConnected = false;
    st.ssid.clear();
    if (WlanQueryInterface(g_wlan, &g_wlanIf, wlan_intf_opcode_current_connection, nullptr, &size,
                           reinterpret_cast<PVOID*>(&conn), &type) == ERROR_SUCCESS &&
        conn) {
        if (conn->isState == wlan_interface_state_connected) {
            st.wifiConnected = true;
            st.ssid = SsidText(conn->wlanAssociationAttributes.dot11Ssid);
            st.wifiBars = BarsFor(conn->wlanAssociationAttributes.wlanSignalQuality);
        }
        WlanFreeMemory(conn);
    }
}

bool EthernetUp() {
    ULONG size = 16 * 1024;
    std::vector<BYTE> buf(size);
    auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    ULONG r = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                                  GAA_FLAG_SKIP_DNS_SERVER,
                                   nullptr, a, &size);
    if (r == ERROR_BUFFER_OVERFLOW) {
        buf.resize(size);
        a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
        r = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_GATEWAYS, nullptr, a, &size);
    }
    if (r != NO_ERROR) return false;
    for (; a; a = a->Next)
        if (a->IfType == IF_TYPE_ETHERNET_CSMACD && a->OperStatus == IfOperStatusUp && a->FirstGatewayAddress) return true;
    return false;
}

// ---------------------------------------------------------------------------------------------
// Brightness (worker thread: WMI for laptop screens, DDC/CI for external monitors)

std::thread g_brightThread;
std::mutex g_brightMu;
std::condition_variable g_brightCv;
std::atomic<float> g_brightness{-1.0f};
float g_brightWant = -1.0f;
bool g_brightStop = false;
std::atomic<bool> g_brightSupported{false};

bool WmiBrightness(float* get, float set) {
    ComPtr<IWbemLocator> loc;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator,
                                reinterpret_cast<void**>(loc.GetAddressOf()))))
        return false;
    ComPtr<IWbemServices> svc;
    BSTR ns = SysAllocString(L"ROOT\\WMI");
    HRESULT hr = loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc);
    SysFreeString(ns);
    if (FAILED(hr)) return false;
    CoSetProxyBlanket(svc.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                      RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    BSTR lang = SysAllocString(L"WQL");
    bool ok = false;
    if (get) {
        BSTR q = SysAllocString(L"SELECT CurrentBrightness FROM WmiMonitorBrightness");
        ComPtr<IEnumWbemClassObject> en;
        if (SUCCEEDED(svc->ExecQuery(lang, q, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en))) {
            ComPtr<IWbemClassObject> obj;
            ULONG n = 0;
            if (en->Next(2000, 1, &obj, &n) == S_OK && n) {
                VARIANT v;
                VariantInit(&v);
                if (SUCCEEDED(obj->Get(L"CurrentBrightness", 0, &v, nullptr, nullptr))) {
                    *get = (v.vt == VT_UI1 ? v.bVal : v.uintVal) / 100.0f;
                    ok = true;
                }
                VariantClear(&v);
            }
        }
        SysFreeString(q);
    } else {
        BSTR q = SysAllocString(L"SELECT * FROM WmiMonitorBrightnessMethods");
        ComPtr<IEnumWbemClassObject> en;
        if (SUCCEEDED(svc->ExecQuery(lang, q, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en))) {
            ComPtr<IWbemClassObject> obj;
            ULONG n = 0;
            if (en->Next(2000, 1, &obj, &n) == S_OK && n) {
                VARIANT path;
                VariantInit(&path);
                obj->Get(L"__PATH", 0, &path, nullptr, nullptr);
                ComPtr<IWbemClassObject> cls, inDef, in;
                BSTR clsName = SysAllocString(L"WmiMonitorBrightnessMethods");
                BSTR method = SysAllocString(L"WmiSetBrightness");
                if (SUCCEEDED(svc->GetObject(clsName, 0, nullptr, &cls, nullptr)) &&
                    SUCCEEDED(cls->GetMethod(method, 0, &inDef, nullptr)) && SUCCEEDED(inDef->SpawnInstance(0, &in))) {
                    VARIANT t;
                    VariantInit(&t);
                    t.vt = VT_I4;
                    t.lVal = 0;
                    in->Put(L"Timeout", 0, &t, CIM_UINT32);
                    VARIANT b;
                    VariantInit(&b);
                    b.vt = VT_UI1;
                    b.bVal = static_cast<BYTE>(mc::Clamp(set, 0, 1) * 100 + 0.5f);
                    in->Put(L"Brightness", 0, &b, CIM_UINT8);
                    ok = SUCCEEDED(svc->ExecMethod(path.bstrVal, method, 0, nullptr, in.Get(), nullptr, nullptr));
                }
                SysFreeString(clsName);
                SysFreeString(method);
                VariantClear(&path);
            }
        }
        SysFreeString(q);
    }
    SysFreeString(lang);
    return ok;
}

bool DdcBrightness(float* get, float set) {
    HMONITOR mon = mc::HomeMonitor();
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(mon, &count) || !count) return false;
    std::vector<PHYSICAL_MONITOR> pm(count);
    if (!GetPhysicalMonitorsFromHMONITOR(mon, count, pm.data())) return false;
    bool ok = false;
    for (auto& m : pm) {
        DWORD lo = 0, cur = 0, hi = 0;
        if (!GetMonitorBrightness(m.hPhysicalMonitor, &lo, &cur, &hi) || hi <= lo) continue;
        if (get) {
            *get = (cur - lo) / static_cast<float>(hi - lo);
            ok = true;
        } else {
            ok = SetMonitorBrightness(m.hPhysicalMonitor, lo + static_cast<DWORD>((hi - lo) * mc::Clamp(set, 0, 1) + 0.5f)) || ok;
        }
        if (ok) break;
    }
    DestroyPhysicalMonitors(count, pm.data());
    return ok;
}

void BrightnessThread() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    CoInitializeSecurity(nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr,
                         EOAC_NONE, nullptr);
    int source = 0; // 1 wmi, 2 ddc
    float v = -1;
    if (WmiBrightness(&v, 0)) source = 1;
    else if (DdcBrightness(&v, 0)) source = 2;
    g_brightness = v;
    g_brightSupported = source != 0;
    if (g_notify) PostMessageW(g_notify, WM_MC_STATUS, 0, 0);
    for (;;) {
        float want;
        {
            std::unique_lock<std::mutex> lock(g_brightMu);
            g_brightCv.wait(lock, [] { return g_brightStop || g_brightWant >= 0; });
            if (g_brightStop) break;
            want = g_brightWant;
            g_brightWant = -1;
        }
        if (source == 1) WmiBrightness(nullptr, want);
        else if (source == 2) DdcBrightness(nullptr, want);
        g_brightness = want;
    }
    CoUninitialize();
}

// ---------------------------------------------------------------------------------------------

DWORD ReadDword(HKEY root, const wchar_t* key, const wchar_t* name, DWORD def) {
    DWORD v = def, size = sizeof(v);
    if (RegGetValueW(root, key, name, RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS) return def;
    return v;
}

void WriteDword(HKEY root, const wchar_t* key, const wchar_t* name, DWORD v) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(root, key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    RegSetValueExW(k, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
    RegCloseKey(k);
}

const wchar_t kPersonalize[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
const wchar_t kNotifications[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Notifications\\Settings";

double g_slowReadAt = 0;

void Key(WORD vk) {
    INPUT in[2] = {};
    in[0].type = in[1].type = INPUT_KEYBOARD;
    in[0].ki.wVk = in[1].ki.wVk = vk;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

bool EnableShutdownPrivilege() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return false;
    TOKEN_PRIVILEGES tp = {};
    LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid);
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    const BOOL ok = AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
    CloseHandle(token);
    return ok != FALSE;
}

} // namespace

namespace sys {

void Start(HWND notify) {
    g_notify = notify;
    Refresh();
    if (!g_brightThread.joinable()) g_brightThread = std::thread(BrightnessThread);
}

void Stop() {
    if (g_vol && g_volCb) g_vol->UnregisterControlChangeNotify(g_volCb);
    g_vol.Reset();
    if (g_wlan) {
        WlanRegisterNotification(g_wlan, WLAN_NOTIFICATION_SOURCE_NONE, TRUE, nullptr, nullptr, nullptr, nullptr);
        WlanCloseHandle(g_wlan, nullptr);
        g_wlan = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(g_brightMu);
        g_brightStop = true;
    }
    g_brightCv.notify_all();
    if (g_brightThread.joinable()) g_brightThread.detach(); // WMI can be slow; never wait on it
    g_notify = nullptr;
}

void Refresh() {
    Status st;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        st = g_status;
    }
    SYSTEM_POWER_STATUS ps = {};
    if (GetSystemPowerStatus(&ps)) {
        st.hasBattery = !(ps.BatteryFlag & 128) && ps.BatteryFlag != 255 && ps.BatteryLifePercent <= 100;
        st.battery = ps.BatteryLifePercent <= 100 ? ps.BatteryLifePercent / 100.0f : 1.0f;
        st.charging = ps.ACLineStatus == 1;
    }
    EnsureVolume();
    st.hasAudio = g_vol != nullptr;
    if (g_vol) {
        float v = 0;
        BOOL m = FALSE;
        if (SUCCEEDED(g_vol->GetMasterVolumeLevelScalar(&v))) st.volume = v;
        if (SUCCEEDED(g_vol->GetMute(&m))) st.muted = m != FALSE;
    }
    ReadWifi(st);
    const double now = mc::Now();
    if (now - g_slowReadAt > 6.0) {
        g_slowReadAt = now;
        st.ethernet = EthernetUp();
        BLUETOOTH_FIND_RADIO_PARAMS p = {sizeof(p)};
        HANDLE radio = nullptr;
        HBLUETOOTH_RADIO_FIND f = BluetoothFindFirstRadio(&p, &radio);
        if (f) {
            st.bluetooth = 1;
            CloseHandle(radio);
            BluetoothFindRadioClose(f);
        } else {
            st.bluetooth = -1;
        }
    }
    std::lock_guard<std::mutex> lock(g_mu);
    g_status = st;
}

bool RefreshPower() {
    SYSTEM_POWER_STATUS ps = {};
    if (!GetSystemPowerStatus(&ps)) return false;
    std::lock_guard<std::mutex> lock(g_mu);
    Status& st = g_status;
    const bool has = !(ps.BatteryFlag & 128) && ps.BatteryFlag != 255 && ps.BatteryLifePercent <= 100;
    const float pct = ps.BatteryLifePercent <= 100 ? ps.BatteryLifePercent / 100.0f : 1.0f;
    const bool chg = ps.ACLineStatus == 1;
    if (has == st.hasBattery && pct == st.battery && chg == st.charging) return false;
    st.hasBattery = has;
    st.battery = pct;
    st.charging = chg;
    return true;
}

bool g_useTest = false;
Status g_testStatus;

void SetTestStatus(const Status* s) {
    std::lock_guard<std::mutex> lock(g_mu);
    g_useTest = s != nullptr;
    if (s) g_testStatus = *s;
}

Status Get() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_useTest) return g_testStatus;
    Status s = g_status;
    // A join that never reported back stops counting after 30 seconds.
    s.wifiConnecting = g_joining && mc::Now() - g_joinSince < 30.0;
    return s;
}

void SetVolume(float v) {
    EnsureVolume();
    if (g_vol) g_vol->SetMasterVolumeLevelScalar(mc::Clamp(v, 0, 1), nullptr);
    if (g_vol && v > 0.001f) g_vol->SetMute(FALSE, nullptr);
    std::lock_guard<std::mutex> lock(g_mu);
    g_status.volume = mc::Clamp(v, 0, 1);
}

void SetMuted(bool m) {
    EnsureVolume();
    if (g_vol) g_vol->SetMute(m ? TRUE : FALSE, nullptr);
    std::lock_guard<std::mutex> lock(g_mu);
    g_status.muted = m;
}

float Brightness() { return g_brightness; }
bool BrightnessSupported() { return g_brightSupported; }

void SetBrightness(float v) {
    g_brightness = mc::Clamp(v, 0, 1);
    {
        std::lock_guard<std::mutex> lock(g_brightMu);
        g_brightWant = mc::Clamp(v, 0, 1);
    }
    g_brightCv.notify_one();
}

bool AppsDark() { return ReadDword(HKEY_CURRENT_USER, kPersonalize, L"AppsUseLightTheme", 1) == 0; }

void SetDarkMode(bool dark) {
    WriteDword(HKEY_CURRENT_USER, kPersonalize, L"AppsUseLightTheme", dark ? 0 : 1);
    WriteDword(HKEY_CURRENT_USER, kPersonalize, L"SystemUsesLightTheme", dark ? 0 : 1);
    std::thread([] {
        DWORD_PTR r = 0;
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"),
                            SMTO_ABORTIFHUNG, 500, &r);
    }).detach();
}

bool DoNotDisturb() { return ReadDword(HKEY_CURRENT_USER, kNotifications, L"NOC_GLOBAL_SETTING_TOASTS_ENABLED", 1) == 0; }

void SetDoNotDisturb(bool on) {
    // Remember Windows' own value the first time we touch it, so the uninstaller can put it back.
    if (!ReadDword(HKEY_CURRENT_USER, L"Software\\MacClone", L"ToastsChanged", 0)) {
        const DWORD absent = 0xFFFFFFFF;
        WriteDword(HKEY_CURRENT_USER, L"Software\\MacClone", L"ToastsPrev",
                   ReadDword(HKEY_CURRENT_USER, kNotifications, L"NOC_GLOBAL_SETTING_TOASTS_ENABLED", absent));
        WriteDword(HKEY_CURRENT_USER, L"Software\\MacClone", L"ToastsChanged", 1);
    }
    WriteDword(HKEY_CURRENT_USER, kNotifications, L"NOC_GLOBAL_SETTING_TOASTS_ENABLED", on ? 0 : 1);
}

void ScanWifi() {
    OpenWlan();
    if (g_wlan && g_haveIf) WlanScan(g_wlan, &g_wlanIf, nullptr, nullptr, nullptr);
    if (g_notify) PostMessageW(g_notify, WM_MC_NETWORKS, 0, 0); // show the cached list right away
}

std::vector<Network> Networks() {
    std::vector<Network> out;
    OpenWlan();
    if (!g_wlan || !g_haveIf) return out;
    PWLAN_AVAILABLE_NETWORK_LIST list = nullptr;
    if (WlanGetAvailableNetworkList(g_wlan, &g_wlanIf, 0, nullptr, &list) != ERROR_SUCCESS || !list) return out;
    for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
        const WLAN_AVAILABLE_NETWORK& a = list->Network[i];
        Network n;
        n.ssid = SsidText(a.dot11Ssid);
        if (n.ssid.empty()) continue;
        n.profile = a.strProfileName;
        n.bars = BarsFor(a.wlanSignalQuality);
        n.secured = a.bSecurityEnabled != FALSE;
        n.connected = (a.dwFlags & 0x1) != 0;
        bool merged = false;
        for (auto& o : out)
            if (o.ssid == n.ssid) {
                if (o.profile.empty()) o.profile = n.profile;
                o.bars = std::max(o.bars, n.bars);
                o.connected = o.connected || n.connected;
                merged = true;
            }
        if (!merged) out.push_back(n);
    }
    WlanFreeMemory(list);
    std::sort(out.begin(), out.end(), [](const Network& a, const Network& b) {
        if (a.connected != b.connected) return a.connected;
        if (a.profile.empty() != b.profile.empty()) return !a.profile.empty();
        return a.bars > b.bars;
    });
    if (out.size() > 12) out.resize(12);
    return out;
}

bool Connect(const Network& n) {
    if (!g_wlan || !g_haveIf || n.profile.empty()) return false;
    WLAN_CONNECTION_PARAMETERS p = {};
    p.wlanConnectionMode = wlan_connection_mode_profile;
    p.strProfile = n.profile.c_str();
    p.dot11BssType = dot11_BSS_type_any;
    return WlanConnect(g_wlan, &g_wlanIf, &p, nullptr) == ERROR_SUCCESS;
}

void Disconnect() {
    if (g_wlan && g_haveIf) WlanDisconnect(g_wlan, &g_wlanIf, nullptr);
}

bool SetWifiOn(bool on) {
    OpenWlan();
    if (!g_wlan || !g_haveIf) return false;
    WLAN_PHY_RADIO_STATE s = {};
    s.dwPhyIndex = 0;
    s.dot11SoftwareRadioState = on ? dot11_radio_state_on : dot11_radio_state_off;
    return WlanSetInterface(g_wlan, &g_wlanIf, wlan_intf_opcode_radio_state, sizeof(s), &s, nullptr) == ERROR_SUCCESS;
}

void Media(MediaKey k) {
    Key(k == MediaKey::PlayPause ? VK_MEDIA_PLAY_PAUSE : k == MediaKey::Next ? VK_MEDIA_NEXT_TRACK : VK_MEDIA_PREV_TRACK);
}

void Sleep() {
    std::thread([] { SetSuspendState(FALSE, FALSE, FALSE); }).detach();
}

void Restart() {
    EnableShutdownPrivilege();
    ExitWindowsEx(EWX_REBOOT, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED);
}

void ShutDown() {
    EnableShutdownPrivilege();
    ExitWindowsEx(EWX_POWEROFF | EWX_SHUTDOWN, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED);
}

void Lock() { LockWorkStation(); }

void LogOff() { ExitWindowsEx(EWX_LOGOFF, 0); }

void OpenSettingsPage(const wchar_t* uri) {
    AllowSetForegroundWindow(ASFW_ANY);
    ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace sys

// ---------------------------------------------------------------------------------------------
// Sound outputs, Night Light, battery saver, airplane mode

namespace sys {

namespace {

const PROPERTYKEY kOutName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

// Windows' own switch for the default sound device. It has no public header, but its layout has
// been the same since Windows 7, and the Settings app, EarTrumpet and SoundSwitch all use it.
struct IPolicyConfig : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, LONGLONG*, LONGLONG*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, LONGLONG*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};
const IID kPolicyConfigIid = {0xf8679f50, 0x850a, 0x41cf, {0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8}};
const CLSID kPolicyConfigClient = {0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};

// Windows' radio manager, the switch behind Airplane mode in Quick Settings (no public header).
struct IRadioManager : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE IsRMSupported(DWORD*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetUIRadioInstances(IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSystemRadioState(int* enabled, int* unused, int* reason) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSystemRadioState(int enabled) = 0;
    virtual HRESULT STDMETHODCALLTYPE Refresh() = 0;
    virtual HRESULT STDMETHODCALLTYPE OnHardwareSliderChange(int, int) = 0;
};
const IID kRadioManagerIid = {0xdb3afbfb, 0x08e6, 0x46c6, {0xaa, 0x70, 0xbf, 0x9a, 0x34, 0xc3, 0x0a, 0xb7}};
const CLSID kRadioManager = {0x581333f6, 0x28db, 0x41be, {0xbc, 0x7a, 0xff, 0x20, 0x1f, 0x12, 0xf3, 0xf6}};

bool g_testOuts = false;
std::vector<AudioOut> g_testOutList;

const wchar_t kNightLightKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\DefaultAccount\\Current\\"
    L"default$windows.data.bluelightreduction.bluelightreductionstate\\"
    L"windows.data.bluelightreduction.bluelightreductionstate";

bool ReadNightLight(std::vector<unsigned char>& data) {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kNightLightKey, L"Data", RRF_RT_REG_BINARY, nullptr, nullptr, &size) != ERROR_SUCCESS ||
        size == 0 || size > 4096)
        return false;
    data.resize(size);
    if (RegGetValueW(HKEY_CURRENT_USER, kNightLightKey, L"Data", RRF_RT_REG_BINARY, nullptr, data.data(), &size) != ERROR_SUCCESS)
        return false;
    data.resize(size);
    return true;
}

} // namespace

std::vector<AudioOut> AudioOutputs() {
    if (g_testOuts) return g_testOutList;
    std::vector<AudioOut> out;
    ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return out;
    std::wstring defId;
    {
        ComPtr<IMMDevice> def;
        LPWSTR id = nullptr;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, &def)) && SUCCEEDED(def->GetId(&id)) && id) {
            defId = id;
            CoTaskMemFree(id);
        }
    }
    ComPtr<IMMDeviceCollection> all;
    if (FAILED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &all))) return out;
    UINT n = 0;
    all->GetCount(&n);
    for (UINT i = 0; i < n && i < 16; ++i) {
        ComPtr<IMMDevice> d;
        LPWSTR id = nullptr;
        if (FAILED(all->Item(i, &d)) || FAILED(d->GetId(&id)) || !id) continue;
        AudioOut o;
        o.id = id;
        CoTaskMemFree(id);
        ComPtr<IPropertyStore> ps;
        if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps))) {
            PROPVARIANT v;
            PropVariantInit(&v);
            if (SUCCEEDED(ps->GetValue(kOutName, &v)) && v.vt == VT_LPWSTR && v.pwszVal) o.name = v.pwszVal;
            PropVariantClear(&v);
        }
        if (o.name.empty()) o.name = L"Sound output";
        o.isDefault = o.id == defId;
        out.push_back(std::move(o));
    }
    return out;
}

bool SetAudioOutput(const std::wstring& id) {
    if (g_testOuts) {
        bool found = false;
        for (auto& o : g_testOutList) {
            o.isDefault = o.id == id;
            found = found || o.isDefault;
        }
        return found;
    }
    ComPtr<IPolicyConfig> pc;
    if (FAILED(CoCreateInstance(kPolicyConfigClient, nullptr, CLSCTX_ALL, kPolicyConfigIid,
                                reinterpret_cast<void**>(pc.GetAddressOf()))))
        return false;
    bool ok = true;
    for (ERole role : {eConsole, eMultimedia, eCommunications}) ok = SUCCEEDED(pc->SetDefaultEndpoint(id.c_str(), role)) && ok;
    g_volCheckedAt = 0; // the volume slider follows the new output
    if (ok) mc::Log(L"Sound output changed");
    return ok;
}

void SetTestAudioOutputs(const std::vector<AudioOut>* outs) {
    g_testOuts = outs != nullptr;
    g_testOutList = outs ? *outs : std::vector<AudioOut>{};
}

bool FlipNightLightData(std::vector<unsigned char>& d, bool on) {
    // The layout the Settings app writes: byte 18 is 0x15 when on and 0x13 when off, and "on" adds
    // the two bytes 10 00 at offset 23. Bytes 10..14 hold when it last changed.
    if (d.size() < 30) return false;
    const bool isOn = d[18] == 0x15;
    if (!isOn && d[18] != 0x13) return false;
    if (isOn && !(d[23] == 0x10 && d[24] == 0x00)) return false;
    if (isOn == on) return true;
    if (on) {
        d.insert(d.begin() + 23, {0x10, 0x00});
        d[18] = 0x15;
    } else {
        d.erase(d.begin() + 23, d.begin() + 25);
        d[18] = 0x13;
    }
    // Move the change time forward a little, so Windows sees a newer setting and applies it.
    for (int i = 10; i < 15; ++i) {
        if ((d[i] & 0x80) && (d[i] & 0x7f) != 0x7f) {
            ++d[i];
            return true;
        }
    }
    return false;
}

int NightLight() {
    std::vector<unsigned char> d;
    if (!ReadNightLight(d) || d.size() < 30) return -1;
    if (d[18] == 0x15) return 1;
    if (d[18] == 0x13) return 0;
    return -1;
}

bool SetNightLight(bool on) {
    std::vector<unsigned char> d;
    if (ReadNightLight(d) && FlipNightLightData(d, on)) {
        HKEY k = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kNightLightKey, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
            const LONG r = RegSetValueExW(k, L"Data", 0, REG_BINARY, d.data(), static_cast<DWORD>(d.size()));
            RegCloseKey(k);
            if (r == ERROR_SUCCESS) {
                mc::Log(L"Night Light turned %s", on ? L"on" : L"off");
                return true;
            }
        }
    }
    mc::Log(L"Night Light: layout not known here; opening Settings");
    OpenSettingsPage(L"ms-settings:nightlight");
    return false;
}

int BatterySaver() {
    SYSTEM_POWER_STATUS ps = {};
    if (!GetSystemPowerStatus(&ps) || ps.BatteryFlag == 128 || ps.BatteryFlag == 255) return -1;
    return (ps.SystemStatusFlag & 1) ? 1 : 0;
}

int AirplaneMode() {
    ComPtr<IRadioManager> rm;
    if (FAILED(CoCreateInstance(kRadioManager, nullptr, CLSCTX_LOCAL_SERVER, kRadioManagerIid,
                                reinterpret_cast<void**>(rm.GetAddressOf()))))
        return -1;
    int enabled = 0, unused = 0, reason = 0;
    if (FAILED(rm->GetSystemRadioState(&enabled, &unused, &reason))) return -1;
    return enabled ? 0 : 1; // radios enabled = airplane mode off
}

bool SetAirplaneMode(bool on) {
    ComPtr<IRadioManager> rm;
    if (SUCCEEDED(CoCreateInstance(kRadioManager, nullptr, CLSCTX_LOCAL_SERVER, kRadioManagerIid,
                                   reinterpret_cast<void**>(rm.GetAddressOf()))) &&
        SUCCEEDED(rm->SetSystemRadioState(on ? 0 : 1))) {
        mc::Log(L"Airplane mode turned %s", on ? L"on" : L"off");
        return true;
    }
    OpenSettingsPage(L"ms-settings:network-airplanemode");
    return false;
}

// ---- Quick settings, read off the UI thread ------------------------------------------------------

namespace {
std::mutex g_quickMu;
Quick g_quick;
std::atomic<bool> g_quickBusy{false};
std::atomic<int> g_quickSet{-1}; // airplane mode to set: 1 on, 0 off, -1 nothing

void QuickKick();

// One read (and any airplane switch asked for) on a short-lived worker thread.
void QuickWork() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    crash::Where("reading Night Light, battery saver and airplane mode");
    Quick q;
    {
        std::lock_guard<std::mutex> lock(g_quickMu);
        q = g_quick;
    }
    const int set = g_quickSet.exchange(-1);
    if (set >= 0)
        crash::Guard("airplane", L"Airplane Mode switch", [&] {
            if (!SetAirplaneMode(set == 1)) OpenSettingsPage(L"ms-settings:network-airplanemode");
        });
    crash::Guard("nightlight", L"Night Light switch", [&] { q.night = NightLight(); });
    crash::Guard("batterysaver", L"Battery Saver switch", [&] { q.saver = BatterySaver(); });
    crash::Guard("airplane", L"Airplane Mode switch", [&] { q.airplane = AirplaneMode(); });
    if (crash::IsOff("nightlight")) q.night = -1;
    if (crash::IsOff("airplane")) q.airplane = -1;
    q.read = true;
    {
        std::lock_guard<std::mutex> lock(g_quickMu);
        g_quick = q;
    }
    crash::Where(nullptr);
    CoUninitialize();
    g_quickBusy = false;
    if (g_notify) PostMessageW(g_notify, WM_MC_STATUS, 0, 0);
    if (g_quickSet != -1) QuickKick(); // a switch asked for while this read ran
}

void QuickKick() {
    if (g_quickBusy.exchange(true)) return;
    std::thread(QuickWork).detach();
}
} // namespace

Quick QuickState() {
    std::lock_guard<std::mutex> lock(g_quickMu);
    return g_quick;
}

void ReadQuick() { QuickKick(); }

void SetAirplaneModeAsync(bool on) {
    {
        std::lock_guard<std::mutex> lock(g_quickMu);
        g_quick.airplane = on ? 1 : 0; // show it at once; the read that follows corrects it
    }
    g_quickSet = on ? 1 : 0;
    QuickKick();
}

} // namespace sys
