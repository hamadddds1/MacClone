#include "winrt.h"

namespace rt {
namespace {
Api g_api;
bool g_tried = false, g_ok = false;
const IID kIAsyncInfo = {0x00000036, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

template <typename T> void Bind(T& fn, const char* name) {
    fn = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(g_api.combase, name)));
}
} // namespace

bool Load() {
    if (g_tried) return g_ok;
    g_tried = true;
    g_api.combase = LoadLibraryW(L"combase.dll");
    if (!g_api.combase) return false;
    Bind(g_api.RoInitialize, "RoInitialize");
    Bind(g_api.RoGetActivationFactory, "RoGetActivationFactory");
    Bind(g_api.CreateString, "WindowsCreateString");
    Bind(g_api.DeleteString, "WindowsDeleteString");
    Bind(g_api.RawBuffer, "WindowsGetStringRawBuffer");
    g_ok = g_api.RoInitialize && g_api.RoGetActivationFactory && g_api.CreateString && g_api.DeleteString && g_api.RawBuffer;
    return g_ok;
}

const Api& Get() { return g_api; }

Str::Str(const std::wstring& s) {
    if (Load()) g_api.CreateString(s.c_str(), static_cast<UINT32>(s.size()), &h_);
}
Str::~Str() {
    if (h_) g_api.DeleteString(h_);
}

std::wstring GetString(void* obj, int slot) {
    HSTR h = nullptr;
    if (!obj || !Load() || FAILED(Call<HRESULT>(obj, slot, &h)) || !h) return L"";
    UINT32 n = 0;
    const wchar_t* s = g_api.RawBuffer(h, &n);
    std::wstring r = s ? std::wstring(s, n) : L"";
    g_api.DeleteString(h);
    return r;
}

Obj Factory(const wchar_t* runtimeClass, const IID& iid) {
    Obj f;
    if (!Load()) return f;
    Str name(runtimeClass);
    if (!name.h() || FAILED(g_api.RoGetActivationFactory(name.h(), iid, f.Out()))) f = Obj();
    return f;
}

bool Await(void* op, int timeoutMs) {
    if (!op) return false;
    Obj info;
    if (FAILED(Call<HRESULT>(op, 0, &kIAsyncInfo, info.Out())) || !info) return false;
    const double end = mc::Now() + timeoutMs / 1000.0;
    for (;;) {
        int status = 0;
        if (FAILED(Call<HRESULT>(info.p, 7, &status))) return false;
        if (status == 1) return true;  // Completed
        if (status != 0) return false; // Canceled or Error
        if (mc::Now() > end) {
            Call<HRESULT>(info.p, 9); // Cancel
            return false;
        }
        Sleep(4);
    }
}

Obj AwaitObj(Obj op, int timeoutMs) {
    Obj r;
    if (op && Await(op.p, timeoutMs)) Call<HRESULT>(op.p, 8, r.Out()); // IAsyncOperation::GetResults
    return r;
}

} // namespace rt
