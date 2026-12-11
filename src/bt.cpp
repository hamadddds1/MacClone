// Bluetooth devices. See bt.h.
//
// The paired list comes from Windows' classic Bluetooth API. Headphones and speakers are also matched
// to their Windows sound devices: a sound device that is "active" means the headset is connected,
// and the Bluetooth audio driver accepts two one-shot requests (connect again, disconnect) through
// the driver's KS property set, the same switch Windows' own Bluetooth settings use.
#include "bt.h"
#include "crash.h"

#include <bluetoothapis.h>
#include <devicetopology.h>
#include <mmdeviceapi.h>
#include <setupapi.h>
#include <devpropdef.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cwctype>
#include <map>
#include <mutex>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace bt {
namespace {

// The Bluetooth audio driver's property set and its two requests.
const GUID kBtAudioSet = {0x7fa06c40, 0xb8f6, 0x4c7e, {0x85, 0x56, 0xe8, 0xc3, 0x3a, 0x12, 0xe5, 0x4d}};
const ULONG kReconnect = 0, kDisconnect = 1;
const ULONG kPropGet = 0x00000001; // KSPROPERTY_TYPE_GET

struct KsProp {
    GUID Set;
    ULONG Id;
    ULONG Flags;
};

// IKsControl, declared here to keep ks.h and ksproxy.h (which disagree with each other) out.
const IID kIidKsControl = {0x28f54685, 0x06fd, 0x11d2, {0xb2, 0x7a, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96}};
struct IKsControlMc : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE KsProperty(KsProp* p, ULONG pLen, void* data, ULONG dLen, ULONG* ret) = 0;
    virtual HRESULT STDMETHODCALLTYPE KsMethod(void* m, ULONG mLen, void* data, ULONG dLen, ULONG* ret) = 0;
    virtual HRESULT STDMETHODCALLTYPE KsEvent(void* e, ULONG eLen, void* data, ULONG dLen, ULONG* ret) = 0;
};

// The sound device's name ("Headphones (AirPods Pro)").
const PROPERTYKEY kFriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

// Battery level that Windows reads from hands-free headsets.
const DEVPROPKEY kBatteryKey = {{0x104ea319, 0x6ee2, 0x4701, {0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5}}, 2};

struct Entry {
    Device dev;
    std::vector<std::wstring> ks; // the driver devices to send connect/disconnect to
};

std::mutex g_mu;
std::condition_variable g_cv;
std::thread g_thread;
std::atomic<bool> g_stop{false};
bool g_wake = false;
HWND g_notify = nullptr;
std::vector<Entry> g_list;
std::vector<Change> g_changes;
std::map<unsigned long long, bool> g_seen; // last known connection per address
bool g_baseline = false;
bool g_outBt = false;
std::wstring g_outName;
bool g_test = false;
std::map<unsigned long long, double> g_busyUntil;

std::wstring Hex12(unsigned long long a) {
    wchar_t b[16];
    swprintf(b, 16, L"%012llx", a & 0xffffffffffffULL);
    return b;
}

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

Kind KindOf(ULONG cod) {
    const ULONG major = (cod >> 8) & 0x1f, minor = (cod >> 2) & 0x3f;
    switch (major) {
    case 1: return Kind::Computer;
    case 2: return Kind::Phone;
    case 4: return (minor == 1 || minor == 2 || minor == 6) ? Kind::Headphones : Kind::Speaker;
    case 5: {
        const ULONG kind = (minor >> 4) & 3, sub = minor & 0xf;
        if (sub == 1 || sub == 2) return Kind::Gamepad;
        if (kind == 2) return Kind::Mouse;
        if (kind == 1 || kind == 3) return Kind::Keyboard;
        return Kind::Other;
    }
    default: return Kind::Other;
    }
}

// The driver device behind a sound device ("{2}.\\?\bthenum#..." for Bluetooth).
std::wstring DriverIdOf(IMMDevice* ep) {
    ComPtr<IDeviceTopology> topo;
    if (FAILED(ep->Activate(__uuidof(IDeviceTopology), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(topo.GetAddressOf()))))
        return L"";
    ComPtr<IConnector> c, other;
    if (FAILED(topo->GetConnector(0, &c)) || FAILED(c->GetConnectedTo(&other))) return L"";
    ComPtr<IPart> part;
    if (FAILED(other.As(&part))) return L"";
    ComPtr<IDeviceTopology> t2;
    if (FAILED(part->GetTopologyObjects(&t2) /* MinGW spells IPart::GetTopologyObject this way */)) return L"";
    LPWSTR id = nullptr;
    if (FAILED(t2->GetDeviceId(&id)) || !id) return L"";
    std::wstring s = id;
    CoTaskMemFree(id);
    return s;
}

bool IsBtDriver(const std::wstring& lowerId) {
    return lowerId.find(L"bthenum") != std::wstring::npos || lowerId.find(L"bthhfenum") != std::wstring::npos;
}

std::wstring FriendlyName(IMMDevice* d, const PROPERTYKEY& key) {
    ComPtr<IPropertyStore> ps;
    if (FAILED(d->OpenPropertyStore(STGM_READ, &ps))) return L"";
    PROPVARIANT v;
    PropVariantInit(&v);
    std::wstring s;
    if (SUCCEEDED(ps->GetValue(key, &v)) && v.vt == VT_LPWSTR && v.pwszVal) s = v.pwszVal;
    PropVariantClear(&v);
    return s;
}

// Battery levels by address, from the Bluetooth driver nodes.
std::map<unsigned long long, int> ReadBatteries(const std::vector<unsigned long long>& addrs) {
    std::map<unsigned long long, int> out;
    if (addrs.empty()) return out;
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"BTHENUM", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return out;
    SP_DEVINFO_DATA d = {sizeof(d)};
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &d); ++i) {
        wchar_t inst[512] = {};
        if (!SetupDiGetDeviceInstanceIdW(set, &d, inst, 512, nullptr)) continue;
        const std::wstring id = Lower(inst);
        for (auto a : addrs) {
            if (id.find(Hex12(a)) == std::wstring::npos) continue;
            DEVPROPTYPE type = 0;
            BYTE level = 0;
            if (SetupDiGetDevicePropertyW(set, &d, &kBatteryKey, &type, &level, sizeof(level), nullptr, 0) &&
                type == DEVPROP_TYPE_BYTE && level <= 100)
                out[a] = level;
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return out;
}

void ReadAll() {
    std::vector<Entry> list;
    // 1. The paired devices.
    BLUETOOTH_DEVICE_SEARCH_PARAMS p = {sizeof(p)};
    p.fReturnAuthenticated = TRUE;
    p.fReturnRemembered = TRUE;
    p.fReturnConnected = TRUE;
    p.fReturnUnknown = FALSE;
    p.fIssueInquiry = FALSE;
    BLUETOOTH_DEVICE_INFO info = {sizeof(info)};
    if (HBLUETOOTH_DEVICE_FIND f = BluetoothFindFirstDevice(&p, &info)) {
        do {
            Entry e;
            e.dev.name = info.szName[0] ? info.szName : L"Bluetooth device";
            e.dev.addr = info.Address.ullLong;
            e.dev.kind = KindOf(info.ulClassofDevice);
            e.dev.connected = info.fConnected != FALSE;
            if (std::none_of(list.begin(), list.end(), [&](const Entry& x) { return x.dev.addr == e.dev.addr; }))
                list.push_back(e);
            info.dwSize = sizeof(info);
        } while (BluetoothFindNextDevice(f, &info));
        BluetoothFindDeviceClose(f);
    }

    // 2. Their sound devices.
    bool outBt = false;
    std::wstring outName;
    ComPtr<IMMDeviceEnumerator> en;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) {
        ComPtr<IMMDeviceCollection> all;
        if (!list.empty() && SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE | DEVICE_STATE_UNPLUGGED, &all))) {
            UINT n = 0;
            all->GetCount(&n);
            for (UINT i = 0; i < n; ++i) {
                ComPtr<IMMDevice> ep;
                if (FAILED(all->Item(i, &ep))) continue;
                const std::wstring drv = DriverIdOf(ep.Get());
                const std::wstring low = Lower(drv);
                if (!IsBtDriver(low)) continue;
                DWORD state = 0;
                ep->GetState(&state);
                for (auto& e : list) {
                    if (low.find(Hex12(e.dev.addr)) == std::wstring::npos) continue;
                    e.dev.audio = true;
                    if (state == DEVICE_STATE_ACTIVE) e.dev.connected = true;
                    if (std::find(e.ks.begin(), e.ks.end(), drv) == e.ks.end()) e.ks.push_back(drv);
                }
            }
        }
        ComPtr<IMMDevice> def;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, &def))) {
            outBt = IsBtDriver(Lower(DriverIdOf(def.Get())));
            outName = FriendlyName(def.Get(), kFriendlyName);
        }
    }

    // 3. Battery, where the headset reports it.
    std::vector<unsigned long long> addrs;
    for (const auto& e : list)
        if (e.dev.connected) addrs.push_back(e.dev.addr);
    const auto bat = ReadBatteries(addrs);
    for (auto& e : list) {
        auto it = bat.find(e.dev.addr);
        if (it != bat.end()) e.dev.battery = it->second;
    }

    // Connected first, then by name.
    std::stable_sort(list.begin(), list.end(), [](const Entry& a, const Entry& b) {
        if (a.dev.connected != b.dev.connected) return a.dev.connected;
        return _wcsicmp(a.dev.name.c_str(), b.dev.name.c_str()) < 0;
    });

    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_test) return;
        const double now = mc::Now();
        for (auto& e : list) {
            auto b = g_busyUntil.find(e.dev.addr);
            if (b != g_busyUntil.end() && now < b->second) e.dev.busy = true;
            auto s = g_seen.find(e.dev.addr);
            if (g_baseline && s != g_seen.end() && s->second != e.dev.connected) {
                g_changes.push_back(Change{e.dev, e.dev.connected});
                g_busyUntil.erase(e.dev.addr);
                e.dev.busy = false;
            }
            if (g_baseline && s == g_seen.end() && e.dev.connected) g_changes.push_back(Change{e.dev, true}); // newly paired
            g_seen[e.dev.addr] = e.dev.connected;
        }
        changed = list.size() != g_list.size() || outBt != g_outBt || outName != g_outName || !g_changes.empty();
        for (size_t i = 0; !changed && i < list.size(); ++i) {
            const Device &a = list[i].dev, &b = g_list[i].dev;
            changed = a.addr != b.addr || a.connected != b.connected || a.battery != b.battery || a.busy != b.busy ||
                      a.name != b.name || a.audio != b.audio;
        }
        g_list = std::move(list);
        g_outBt = outBt;
        g_outName = outName;
        g_baseline = true;
    }
    if (changed && g_notify) PostMessageW(g_notify, WM_MC_BT, 0, 0);
}

// Wakes the reader when sound devices come and go (a headset connecting is one).
class SoundWatch final : public IMMNotificationClient {
public:
    virtual ~SoundWatch() = default;

public:
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&ref_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = InterlockedDecrement(&ref_);
        if (!r) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** p) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *p = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *p = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { Refresh(); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { Refresh(); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { Refresh(); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eMultimedia) Refresh();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
    LONG ref_ = 1;
};

void Worker() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IMMDeviceEnumerator> en;
    SoundWatch* watch = new SoundWatch();
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))))
        en->RegisterEndpointNotificationCallback(watch);
    while (!g_stop) {
        {
            std::unique_lock<std::mutex> lock(g_mu);
            g_cv.wait(lock, [] { return g_wake || g_stop; });
            g_wake = false;
        }
        if (g_stop) break;
        // Several changes arrive together when a headset connects: read once they settle.
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        {
            std::lock_guard<std::mutex> lock(g_mu);
            g_wake = false;
        }
        if (!g_stop) crash::Guard("bluetooth", L"Bluetooth and sound output list", ReadAll);
    }
    if (en) en->UnregisterEndpointNotificationCallback(watch);
    watch->Release();
    en.Reset();
    CoUninitialize();
}

} // namespace

void Start(HWND notify) {
    if (g_thread.joinable()) return;
    g_notify = notify;
    g_stop = false;
    g_wake = true; // first read: the baseline
    g_thread = std::thread(Worker);
}

void Stop() {
    if (!g_thread.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_stop = true;
    }
    g_cv.notify_all();
    g_thread.join();
    g_notify = nullptr;
}

void Refresh() {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_test) return;
        g_wake = true;
    }
    g_cv.notify_all();
}

std::vector<Device> Devices() {
    std::lock_guard<std::mutex> lock(g_mu);
    std::vector<Device> out;
    for (const auto& e : g_list) out.push_back(e.dev);
    return out;
}

std::vector<Change> TakeChanges() {
    std::lock_guard<std::mutex> lock(g_mu);
    std::vector<Change> c;
    c.swap(g_changes);
    return c;
}

bool Toggle(const Device& d) {
    std::vector<std::wstring> ks;
    bool connected = d.connected;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (g_test) {
            for (auto& e : g_list)
                if (e.dev.addr == d.addr) {
                    e.dev.connected = !e.dev.connected;
                    g_changes.push_back(Change{e.dev, e.dev.connected});
                }
            if (g_notify) PostMessageW(g_notify, WM_MC_BT, 0, 0);
            return true;
        }
        for (auto& e : g_list)
            if (e.dev.addr == d.addr) {
                ks = e.ks;
                connected = e.dev.connected;
                e.dev.busy = true;
            }
        if (ks.empty()) return false;
        g_busyUntil[d.addr] = mc::Now() + 12.0;
    }
    if (g_notify) PostMessageW(g_notify, WM_MC_BT, 0, 0);
    std::thread([ks, connected] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ComPtr<IMMDeviceEnumerator> en;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) {
            for (const auto& id : ks) {
                ComPtr<IMMDevice> dev;
                if (FAILED(en->GetDevice(id.c_str(), &dev))) continue;
                ComPtr<IKsControlMc> k;
                if (FAILED(dev->Activate(kIidKsControl, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(k.GetAddressOf()))) || !k)
                    continue;
                KsProp prop = {kBtAudioSet, connected ? kDisconnect : kReconnect, kPropGet};
                ULONG ret = 0;
                const HRESULT hr = k->KsProperty(&prop, sizeof(prop), nullptr, 0, &ret);
                mc::Log(L"Bluetooth: %ls request 0x%08lx", connected ? L"disconnect" : L"connect", static_cast<unsigned long>(hr));
            }
        }
        en.Reset();
        CoUninitialize();
        Refresh();
    }).detach();
    return true;
}

bool OutputIsBluetooth() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_outBt;
}

std::wstring OutputName() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_outName;
}

void SetTestDevices(const std::vector<Device>& devs) {
    std::lock_guard<std::mutex> lock(g_mu);
    g_test = true;
    g_list.clear();
    for (const auto& d : devs) g_list.push_back(Entry{d, {}});
    g_outBt = std::any_of(devs.begin(), devs.end(), [](const Device& d) { return d.connected && d.kind == Kind::Headphones; });
}

void PushTestChange(const Change& c) {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_changes.push_back(c);
    }
    if (g_notify) PostMessageW(g_notify, WM_MC_BT, 0, 0);
}

Kind KindFromClass(unsigned long cod) { return KindOf(cod); }

const wchar_t* KindName(Kind k) {
    switch (k) {
    case Kind::Headphones: return mc::T(L"Headphone", L"Headphones");
    case Kind::Speaker: return mc::T(L"Speaker", L"Speaker");
    case Kind::Keyboard: return mc::T(L"Keyboard", L"Keyboard");
    case Kind::Mouse: return mc::T(L"Mouse", L"Mouse");
    case Kind::Gamepad: return mc::T(L"Kontroler", L"Controller");
    case Kind::Phone: return mc::T(L"Ponsel", L"Phone");
    case Kind::Computer: return mc::T(L"Komputer", L"Computer");
    default: return L"Bluetooth";
    }
}

} // namespace bt
