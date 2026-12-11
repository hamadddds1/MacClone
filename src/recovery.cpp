#include "recovery.h"
#include "notify.h"

#include "taskbar.h"

namespace {
const wchar_t kKey[] = L"Software\\MacClone";

DWORD ReadDword(const wchar_t* name, DWORD def) {
    DWORD v = def, size = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS)
        return def;
    return v;
}

void WriteDword(const wchar_t* name, DWORD v) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return;
    RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
    RegCloseKey(key);
}
} // namespace

namespace recovery {

void DisableWindowsMinMaxAnimation() {
    ANIMATIONINFO ai = {sizeof(ai), 0};
    if (!SystemParametersInfoW(SPI_GETANIMATION, sizeof(ai), &ai, 0)) return;
    if (!ReadDword(L"WinAnimChanged", 0)) {
        WriteDword(L"WinAnimPrev", ai.iMinAnimate ? 1 : 0);
        WriteDword(L"WinAnimChanged", 1);
    }
    if (ai.iMinAnimate) {
        ai.iMinAnimate = 0;
        SystemParametersInfoW(SPI_SETANIMATION, sizeof(ai), &ai, 0); // no SPIF_UPDATEINIFILE: session only
    }
}

void RestoreWindowsMinMaxAnimation() {
    if (!ReadDword(L"WinAnimChanged", 0)) return;
    ANIMATIONINFO ai = {sizeof(ai), static_cast<int>(ReadDword(L"WinAnimPrev", 1))};
    SystemParametersInfoW(SPI_SETANIMATION, sizeof(ai), &ai, 0);
    WriteDword(L"WinAnimChanged", 0);
}

void RestoreNotifications() {
    if (!ReadDword(L"ToastsChanged", 0)) return;
    const DWORD prev = ReadDword(L"ToastsPrev", 0xFFFFFFFF);
    const wchar_t kNotif[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Notifications\\Settings";
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kNotif, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
        if (prev == 0xFFFFFFFF) RegDeleteValueW(key, L"NOC_GLOBAL_SETTING_TOASTS_ENABLED");
        else RegSetValueExW(key, L"NOC_GLOBAL_SETTING_TOASTS_ENABLED", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&prev), sizeof(prev));
        RegCloseKey(key);
    }
    WriteDword(L"ToastsChanged", 0);
}

void RestoreSystem() {
    taskbar::Restore();
    RestoreWindowsMinMaxAnimation();
    notify::RestoreWindowsBanners();
}

} // namespace recovery
