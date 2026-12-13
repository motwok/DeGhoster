// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

#include <optional>

using namespace itest;

namespace {

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"DeGhoster";

// Runs `fn` when it goes out of scope, so the cleanup of a test also runs when an
// assertion ends it early (the finally block of the former test).
template <class F> struct ScopeExit {
    F fn;
    ~ScopeExit() { fn(); }
};
template <class F> ScopeExit(F) -> ScopeExit<F>;

// A Run value as it is stored (type and bytes), so a real user entry comes back unchanged.
struct RawValue {
    DWORD type = REG_NONE;
    std::vector<BYTE> data;
};

std::optional<RawValue> SaveRunValue()
{
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_ANY | RRF_NOEXPAND, nullptr, nullptr, &size) !=
        ERROR_SUCCESS)
        return std::nullopt;
    RawValue v;
    v.data.resize(size);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_ANY | RRF_NOEXPAND, &v.type,
                     v.data.empty() ? nullptr : v.data.data(), &size) != ERROR_SUCCESS)
        return std::nullopt;
    v.data.resize(size);
    return v;
}

void RestoreRunValue(const std::optional<RawValue>& saved)
{
    if (!saved) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
        return;
    }
    RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, saved->type, saved->data.data(),
                    static_cast<DWORD>(saved->data.size()));
}

// The Run value as a string (REG_SZ only, trimmed), or none.
std::optional<std::wstring> ReadRunValue()
{
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS)
        return std::nullopt;
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 1, L'\0');
    size = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return std::nullopt;
    std::wstring s = buf.data();
    const size_t first = s.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos)
        return std::wstring();
    const size_t last = s.find_last_not_of(L" \t\r\n");
    return s.substr(first, last - first + 1);
}

} // namespace

TEST(Host, Autostart_registers_and_unregisters_per_user)
{
    const std::wstring deghoster = Bin(L"DeGhoster.exe");
    ASSERT_TRUE(FileExists(deghoster)) << "missing " << Narrow(deghoster);

    const std::optional<RawValue> saved = SaveRunValue(); // preserve any real user entry
    ScopeExit restore{[&] { RestoreRunValue(saved); }};

    const RunResult reg = itest::Run(deghoster, L"--register-autostart", 15000);
    ASSERT_EQ(0, reg.code) << reg.output;
    const std::optional<std::wstring> v = ReadRunValue();
    ASSERT_TRUE(v && !v->empty()) << "autostart value was not written";
    const std::wstring expected = L"\"" + deghoster + L"\" --taskbar";
    ASSERT_EQ(0, _wcsicmp(expected.c_str(), v->c_str())) << "expected " << Narrow(expected) << ", got " << Narrow(*v);

    const RunResult unreg = itest::Run(deghoster, L"--unregister-autostart", 15000);
    ASSERT_EQ(0, unreg.code) << unreg.output;
    ASSERT_FALSE(ReadRunValue().has_value());
}
