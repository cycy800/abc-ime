// 只读诊断：通过当前注册表加载 TIP（CLSID_AbcIme），模拟真实 Activate，
// 验证注册指向的 DLL 能否读到词库。判定依据=ime.log 中本 PID 是否出现 engine load 失败。
#include <windows.h>
#include <msctf.h>
#include <cstdio>

static const CLSID CLSID_AbcIme = {0x6C1F3A20,0x9E4B,0x4D71,{0x8A,0x55,0x2B,0x7D,0x0E,0x1C,0x4F,0x90}};
// 用系统头文件 msctf.h 的标准 IID（此前手写值错误导致 E_NOINTERFACE）
static const IID IID_ITfTextInputProcessor_ = {0xaa80e7f7,0x2021,0x11d2,{0x93,0xe0,0x00,0x60,0xb0,0x67,0xb8,0x6e}};
static const IID IID_ITfThreadMgr_ = {0xaa80e801,0x2021,0x11d2,{0x93,0xe0,0x00,0x60,0xb0,0x67,0xb8,0x6e}};

int main()
{
    printf("PID=%lu\n", (unsigned long)GetCurrentProcessId());
    fflush(stdout);
    CoInitialize(nullptr);

    ITfThreadMgr* tm = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_ITfThreadMgr_, reinterpret_cast<void**>(&tm));
    printf("ThreadMgr CoCreateInstance hr=0x%08lX\n", (unsigned long)hr);
    fflush(stdout);

    ITfTextInputProcessor* tip = nullptr;
    hr = CoCreateInstance(CLSID_AbcIme, nullptr, CLSCTX_INPROC_SERVER,
                          IID_ITfTextInputProcessor_, reinterpret_cast<void**>(&tip));
    printf("TIP CoCreateInstance hr=0x%08lX tip=%p\n", (unsigned long)hr, (void*)tip);
    fflush(stdout);

    if (SUCCEEDED(hr) && tip) {
        // 打印注册表实际指向的 DLL 路径（64 位视图）
        HKEY hk = nullptr;
        if (RegOpenKeyExW(HKEY_CLASSES_ROOT,
                          L"CLSID\\{6C1F3A20-9E4B-4D71-8A55-2B7D0E1C4F90}\\InprocServer32",
                          0, KEY_READ, &hk) == ERROR_SUCCESS) {
            wchar_t buf[1024] = {}; DWORD n = sizeof(buf);
            if (RegQueryValueExW(hk, nullptr, nullptr, nullptr, (LPBYTE)buf, &n) == ERROR_SUCCESS) {
                printf("InprocServer32 (wide->utf8 below)\n");
                char ab[1024] = {};
                WideCharToMultiByte(CP_UTF8, 0, buf, -1, ab, sizeof(ab), nullptr, nullptr);
                printf("DLL path = %s\n", ab);
                fflush(stdout);
            }
            RegCloseKey(hk);
        }
        hr = tip->Activate(tm, 0x0804);
        printf("Activate hr=0x%08lX\n", (unsigned long)hr);
        fflush(stdout);
        // Activate 内部调用 EnsureEngine，词库能否读到以 ime.log 本 PID 为准
        Sleep(300);
        tip->Deactivate();
        tip->Release();
    }
    if (tm) tm->Release();
    CoUninitialize();
    printf("DONE\n");
    return 0;
}
