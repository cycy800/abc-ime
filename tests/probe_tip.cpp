// probe_tip.cpp — 只读诊断：通过 TSF API 判断系统是否识别智能ABC TIP
// 用法：probe_tip.exe   （不需参数，不需管理员）
#include <windows.h>
#include <msctf.h>
#include <cstdio>
#include <cwchar>

// 与 abc_tip.cpp 中完全一致的 GUID
static const CLSID CLSID_AbcIme =
    { 0x6c1f3a20, 0x9e4b, 0x4d71, { 0x8a,0x55,0x2b,0x7d,0x0e,0x1c,0x4f,0x90 } };
static const GUID GUID_AbcProfile =
    { 0xa2e75c10, 0x3b6f, 0x4a28, { 0x9d,0x41,0x7c,0x0e,0x5b,0x8f,0x1d,0x62 } };

static void pws(const wchar_t* label, const wchar_t* val)
{
    char a[512] = {};
    WideCharToMultiByte(CP_UTF8, 0, val ? val : L"(null)", -1, a, sizeof(a), nullptr, nullptr);
    printf("%s%s\n", label, a);
}

int main()
{
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    printf("CoInitialize hr=0x%08lX\n", (unsigned long)hr);

    // 1) 能否实例化 TIP COM 对象（验证 CLSID 注册 + DllGetClassObject）
    IUnknown* obj = nullptr;
    hr = CoCreateInstance(CLSID_AbcIme, nullptr, CLSCTX_INPROC_SERVER,
                          IID_IUnknown, (void**)&obj);
    printf("[1] CoCreateInstance(CLSID_AbcIme) hr=0x%08lX %s\n",
           (unsigned long)hr, SUCCEEDED(hr) ? "OK - COM registered" : "FAIL");
    if (obj) obj->Release();

    // 2) TSF 是否识别：用 CoCreateInstance 替代 TF_CreateInputProcessorProfiles
    ITfInputProcessorProfiles* p = nullptr;
    hr = CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
                          CLSCTX_INPROC_SERVER, IID_ITfInputProcessorProfiles,
                          (void**)&p);
    printf("[2] CoCreateInstance(TF_InputProcessorProfiles) hr=0x%08lX\n",
           (unsigned long)hr);
    if (SUCCEEDED(hr) && p) {
        BOOL enabled = FALSE;
        hr = p->IsEnabledLanguageProfile(CLSID_AbcIme, 0x0804, GUID_AbcProfile, &enabled);
        printf("[3] IsEnabledLanguageProfile(0x0804) hr=0x%08lX enabled=%d\n",
               (unsigned long)hr, enabled);

        BSTR desc = nullptr;
        hr = p->GetLanguageProfileDescription(CLSID_AbcIme, 0x0804,
                                              GUID_AbcProfile, &desc);
        printf("[4] GetLanguageProfileDescription hr=0x%08lX desc=", (unsigned long)hr);
        if (desc && *desc) {
            char a[256] = {};
            WideCharToMultiByte(CP_UTF8, 0, desc, -1, a, sizeof(a), nullptr, nullptr);
            printf("%s", a);
        } else printf("(empty)");
        printf("\n");
        if (desc) SysFreeString(desc);

        // 3) 枚举中文(0x0804)下所有 profile，找本 CLSID+Profile 是否出现
        IEnumTfLanguageProfiles* e = nullptr;
        hr = p->EnumLanguageProfiles(0x0804, &e);
        printf("[5] EnumLanguageProfiles(0x0804) hr=0x%08lX\n", (unsigned long)hr);
        if (SUCCEEDED(hr) && e) {
            TF_LANGUAGEPROFILE prof = {};
            ULONG got = 0;
            int found = 0, total = 0;
            while (SUCCEEDED(e->Next(1, &prof, &got)) && got == 1) {
                ++total;
                if (IsEqualCLSID(prof.clsid, CLSID_AbcIme) &&
                    IsEqualGUID(prof.guidProfile, GUID_AbcProfile)) {
                    ++found;
                    printf("    >>> FOUND in 0x0804 profile list: fActive=%d\n",
                           prof.fActive);
                }
            }
            printf("[6] enumerated %d zh-CN profiles, AbcIme found %d time(s)\n",
                   total, found);
            e->Release();
        }
        p->Release();
    }

    CoUninitialize();
    return 0;
}
