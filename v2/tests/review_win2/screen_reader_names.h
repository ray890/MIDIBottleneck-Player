// The name of a window's control as screen readers get it (tests).
#pragma once
#include <windows.h>
#include <ole2.h>
#include <oleacc.h>
#include <uiautomation.h>
#include <string>

inline std::wstring msaa_name(HWND w)   // what older screen readers ask
{
    IAccessible* a = nullptr;
    if (FAILED(AccessibleObjectFromWindow(w, static_cast<DWORD>(OBJID_CLIENT), IID_IAccessible, reinterpret_cast<void**>(&a))) || !a) return L"(no object)";
    VARIANT self = {};
    self.vt = VT_I4;
    BSTR n = nullptr;
    std::wstring r;
    if (a->get_accName(self, &n) == S_OK && n) r = n;
    SysFreeString(n);
    a->Release();
    return r;
}
inline std::wstring uia_name(HWND w)   // what Narrator asks
{
    IUIAutomation* u = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation), reinterpret_cast<void**>(&u)))) return L"(no UI Automation)";
    IUIAutomationElement* e = nullptr;
    std::wstring r;
    BSTR n = nullptr;
    if (SUCCEEDED(u->ElementFromHandle(w, &e)) && e && SUCCEEDED(e->get_CurrentName(&n)) && n) r = n;
    SysFreeString(n);
    if (e) e->Release();
    u->Release();
    return r;
}
