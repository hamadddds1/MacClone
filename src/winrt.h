// A few WinRT helpers for calling Windows' newer APIs from MinGW, which has no headers for most of
// them. Objects are called through their vtables, in the order Windows declares the methods, and
// the WinRT functions are loaded from combase.dll at run time, so a PC without them (old Windows,
// Wine) just gets "not available" instead of a missing-DLL error.
//
// Slots: 0-2 are IUnknown (QueryInterface, AddRef, Release), 3-5 IInspectable, and an interface's
// own methods start at 6.
#pragma once
#include "common.h"

namespace rt {

using HSTR = void*;

struct Api {
    HMODULE combase = nullptr;
    HRESULT(WINAPI* RoInitialize)(int) = nullptr;
    HRESULT(WINAPI* RoGetActivationFactory)(HSTR, REFIID, void**) = nullptr;
    HRESULT(WINAPI* CreateString)(const wchar_t*, UINT32, HSTR*) = nullptr;
    HRESULT(WINAPI* DeleteString)(HSTR) = nullptr;
    const wchar_t*(WINAPI* RawBuffer)(HSTR, UINT32*) = nullptr;
};
// Loads combase's WinRT functions once. False when this Windows has no WinRT.
bool Load();
const Api& Get();

// Calls vtable slot `slot` of a COM/WinRT object.
template <typename R, typename... A> R Call(void* obj, int slot, A... a) {
    using F = R(STDMETHODCALLTYPE*)(void*, A...);
    return (*reinterpret_cast<F**>(obj))[slot](obj, a...);
}
inline void Release(void*& p) {
    if (p) Call<ULONG>(p, 2);
    p = nullptr;
}

// An owning pointer to a WinRT object.
struct Obj {
    void* p = nullptr;
    Obj() = default;
    explicit Obj(void* q) : p(q) {}
    Obj(const Obj&) = delete;
    Obj& operator=(const Obj&) = delete;
    Obj(Obj&& o) noexcept : p(o.p) { o.p = nullptr; }
    Obj& operator=(Obj&& o) noexcept {
        if (this != &o) {
            Release(p);
            p = o.p;
            o.p = nullptr;
        }
        return *this;
    }
    ~Obj() { Release(p); }
    explicit operator bool() const { return p != nullptr; }
    void** Out() {
        Release(p);
        return &p;
    }
    // QueryInterface into another owning pointer (empty when the object doesn't have it).
    Obj As(const IID& iid) const {
        Obj r;
        if (p) Call<HRESULT>(p, 0, &iid, r.Out());
        return r;
    }
};

// A WinRT string made from a C++ one, freed when it goes out of scope.
class Str {
public:
    explicit Str(const std::wstring& s);
    ~Str();
    Str(const Str&) = delete;
    Str& operator=(const Str&) = delete;
    HSTR h() const { return h_; }

private:
    HSTR h_ = nullptr;
};
// Calls a getter that returns an HSTRING and gives back its text.
std::wstring GetString(void* obj, int slot);

// The activation factory (or statics) of a runtime class, as the interface `iid`.
Obj Factory(const wchar_t* runtimeClass, const IID& iid);

// Waits for an IAsyncOperation / IAsyncAction to finish. False on error, cancel or timeout.
bool Await(void* op, int timeoutMs = 4000);
// Runs an async operation that gives back an object, and returns it.
Obj AwaitObj(Obj op, int timeoutMs = 4000);

} // namespace rt
