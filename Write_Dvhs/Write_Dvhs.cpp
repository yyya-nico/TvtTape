// TVTest の保存プラグイン(EDCB 互換の Write_*.dll)。録画するTSをファイルではなくD-VHSのテープへ書き込む。
// BonDriver_Pipe(テープの映像)の録画は、テープに上書きしないよう、通常どおりファイルに保存する。
#include <Windows.h>
#include <commctrl.h>

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "DeckLock.h"
#include "TapeWriteJob.h"
#include "TsInput.h"
#include "VcrDevice.h"
#include "resource.h"

#pragma comment(lib, "comctl32.lib")

namespace {

// 停止後、送り出しがこの時間進まなければ打ち切る(残りの送り出しの完了待ちより長くする)
constexpr ULONGLONG STALL_TIMEOUT_MS = 45000;

HINSTANCE g_hInstance;

// DLLと同じ場所にある、拡張子を変えたファイル
std::wstring GetModuleSiblingPath(const wchar_t *extension)
{
    wchar_t path[MAX_PATH] = {};
    ::GetModuleFileNameW(g_hInstance, path, MAX_PATH);
    std::wstring result = path;
    const size_t dot = result.find_last_of(L'.');
    if (dot != std::wstring::npos)
        result.erase(dot);
    return result + extension;
}

// TVTest には失敗の理由を渡せないので、ini で有効にした場合はログファイルに残す
void Log(const std::wstring &message)
{
    if (::GetPrivateProfileIntW(L"Log", L"Enable", 0, GetModuleSiblingPath(L".ini").c_str()) == 0)
        return;

    SYSTEMTIME time;
    ::GetLocalTime(&time);
    wchar_t stamp[32];
    swprintf_s(stamp, L"%04d/%02d/%02d %02d:%02d:%02d ",
               time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
    const std::wstring line = stamp + message + L"\r\n";

    const int length = ::WideCharToMultiByte(CP_UTF8, 0, line.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1)
        return;
    std::string utf8(length, '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, line.c_str(), -1, &utf8[0], length, nullptr, nullptr);

    const HANDLE hFile = ::CreateFileW(GetModuleSiblingPath(L".log").c_str(), FILE_APPEND_DATA,
                                       FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    ::WriteFile(hFile, utf8.data(), length - 1, &written, nullptr);
    ::CloseHandle(hFile);
}

// TVTest は理由を示さないので、開始できない理由をここで表示する
void ShowStartError(const std::wstring &reason)
{
    Log(reason);
    ::MessageBoxW(::GetActiveWindow(), (L"テープへの録画を開始できません。\n\n" + reason).c_str(),
                  L"Write_Dvhs", MB_OK | MB_ICONERROR);
}

int LoadDeviceIndex()
{
    return static_cast<int>(::GetPrivateProfileIntW(L"Device", L"SelectedDeviceIndex", -1,
                                                    GetModuleSiblingPath(L".ini").c_str()));
}

// 指定の名前でファイルを作る。上書きしない場合に同じ名前があれば、番号を付ける
HANDLE CreateSaveFile(const std::wstring &name, bool overwrite, std::wstring *pPath)
{
    const size_t dot = name.find_last_of(L'.');
    const size_t separator = name.find_last_of(L"\\/");
    const bool hasExtension = dot != std::wstring::npos && (separator == std::wstring::npos || dot > separator);
    const std::wstring stem = hasExtension ? name.substr(0, dot) : name;
    const std::wstring extension = hasExtension ? name.substr(dot) : L"";

    for (int i = 0; i < 1000; ++i) {
        *pPath = i == 0 ? name : stem + L"-" + std::to_wstring(i) + extension;
        const HANDLE hFile = ::CreateFileW(pPath->c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                           overwrite ? CREATE_ALWAYS : CREATE_NEW,
                                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (hFile != INVALID_HANDLE_VALUE || ::GetLastError() != ERROR_FILE_EXISTS)
            return hFile;
    }
    return INVALID_HANDLE_VALUE;
}

// 停止後に裏で残りを送り出している録画の数
std::mutex g_DrainMutex;
std::condition_variable g_DrainCond;
int g_DrainCount = 0;
bool g_Closing = false;  // TVTest が終了中(UIスレッドだけで使う)

void WaitForDrains()
{
    std::unique_lock<std::mutex> lock(g_DrainMutex);
    g_DrainCond.wait(lock, [] { return g_DrainCount == 0; });
}

// TVTest の終了で送り出しが打ち切られると、デッキが録画したまま残るので、終わりを待たせる
LRESULT CALLBACK MainWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                UINT_PTR subclassId, DWORD_PTR)
{
    if (message == WM_DESTROY) {
        g_Closing = true;
        WaitForDrains();
    } else if (message == WM_NCDESTROY) {
        ::RemoveWindowSubclass(hwnd, MainWindowProc, subclassId);
    }
    return ::DefSubclassProc(hwnd, message, wParam, lParam);
}

BOOL CALLBACK HookMainWindow(HWND hwnd, LPARAM lParam)
{
    wchar_t className[64] = {};
    ::GetClassNameW(hwnd, className, static_cast<int>(_countof(className)));
    if (::lstrcmpiW(className, L"TVTest Window") != 0)
        return TRUE;
    *reinterpret_cast<bool *>(lParam) = ::SetWindowSubclass(hwnd, MainWindowProc, 1, 0) != FALSE;
    return FALSE;
}

// TVTest は停止の直後に DLL を解放するので、裏で動かす間は残るようにする
bool PinModule()
{
    HMODULE hModule = nullptr;
    return ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                reinterpret_cast<LPCWSTR>(&g_DrainCount), &hModule) != FALSE;
}

// 1回の録画。StartSave から StopSave まで
class CSession : public std::enable_shared_from_this<CSession>
{
public:
    CSession() : m_hMutex(nullptr), m_hFile(INVALID_HANDLE_VALUE), m_Failed(false), m_Stopping(false),
        m_CanDetach(false) {}
    // 破棄の中では shared_from_this を使えないので、裏に回さない
    ~CSession() { Stop(false); }

    bool Start(const wchar_t *fileName, bool overwrite)
    {
        // 録画ファイルの切り替えでは同じインスタンスで開始し直すので、前の分を送り終えるのを待つ
        if (m_Stopping) {
            WaitForDrains();
            m_Stopping = false;
        }
        if (m_hMutex || m_hFile != INVALID_HANDLE_VALUE)
            return false;

        // テープの映像の録画は取り込みなので、ファイルに保存する
        if (::GetModuleHandleW(L"BonDriver_Pipe.dll")) {
            m_hFile = CreateSaveFile(fileName ? fileName : L"", overwrite, &m_FileName);
            if (m_hFile == INVALID_HANDLE_VALUE) {
                Log(L"ファイルを作成できません: " + m_FileName);
                return false;
            }
            return true;
        }

        m_hMutex = ::CreateMutexW(nullptr, FALSE, DECK_RECORDING_MUTEX_NAME);
        if (!m_hMutex || ::GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseMutex();
            ShowStartError(L"別の録画がデッキを使っています(停止直後は、残りを送り終わるまで開始できません)。");
            return false;
        }

        m_FileName = fileName ? fileName : L"";
        m_Failed = false;
        m_Input = std::make_shared<CLiveTsInput>();
        if (!m_Job.Begin(LoadDeviceIndex(), m_Input) || !m_Job.WaitReady()) {
            const std::wstring error = m_Job.Finish();
            m_Input.reset();
            CloseMutex();
            ShowStartError((error.empty() ? std::wstring(L"デッキに接続できません") : error) +
                           L"\n\nほかのアプリ(別の TVTest の TvtTape など)がデッキを使っていないか確認してください。");
            return false;
        }
        // TVTest の終了を捕まえられない場合は、停止で送り終わるまで戻らない。
        // 開始に失敗すると TVTest は DLL を解放するので、ウィンドウを捕まえるのは DLL を固定してから
        m_CanDetach = false;
        if (PinModule())
            ::EnumThreadWindows(::GetCurrentThreadId(), HookMainWindow, reinterpret_cast<LPARAM>(&m_CanDetach));
        Log(L"テープへの録画を開始します");
        return true;
    }

    bool Add(const BYTE *pData, DWORD size)
    {
        if (m_hFile != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            return ::WriteFile(m_hFile, pData, size, &written, nullptr) && written == size;
        }
        if (m_Stopping || !m_Input || m_Failed)
            return false;
        // テープの終端などで作業スレッドが終わっていれば、失敗を返して TVTest に知らせる
        if (m_Job.IsDone() || !m_Input->Push(pData, size)) {
            m_Failed = true;
            Log(m_Job.IsDeckStopped() ? L"デッキの録画が止まりました" : L"テープに書き込めません");
            return false;
        }
        return true;
    }

    // 遅れているぶんの送り出し(1秒ほど)は裏で続けて、すぐに戻る
    void Stop(bool canDetach = true)
    {
        if (m_Stopping)
            return;

        if (m_hFile != INVALID_HANDLE_VALUE) {
            ::CloseHandle(m_hFile);
            m_hFile = INVALID_HANDLE_VALUE;
        }
        if (!m_Input)
            return;

        m_Stopping = true;
        m_Input->Finish();
        if (canDetach && m_CanDetach && !g_Closing) {
            {
                std::lock_guard<std::mutex> lock(g_DrainMutex);
                ++g_DrainCount;
            }
            std::thread([self = shared_from_this()] {
                self->Drain();
                {
                    std::lock_guard<std::mutex> lock(g_DrainMutex);
                    --g_DrainCount;
                }
                g_DrainCond.notify_all();
            }).detach();
        } else {
            Drain();
        }
    }

    const std::wstring &GetFileName() const { return m_FileName; }

private:
    // 残りを送り切ってデッキを止める
    void Drain()
    {
        ULONGLONG count = m_Input->GetReadCount();
        ULONGLONG lastProgress = ::GetTickCount64();
        while (!m_Job.IsDone()) {
            ::Sleep(100);
            const ULONGLONG newCount = m_Input->GetReadCount();
            if (newCount != count) {
                count = newCount;
                lastProgress = ::GetTickCount64();
            } else if (::GetTickCount64() - lastProgress > STALL_TIMEOUT_MS) {
                Log(L"送り出しが進まないため中止します");
                m_Job.Cancel();
                break;
            }
        }
        const std::wstring error = m_Job.Finish();
        if (!error.empty())
            Log(error);
        Log(L"テープへの録画を終了しました");

        m_Input.reset();
        CloseMutex();
    }

    void CloseMutex()
    {
        if (m_hMutex) {
            ::CloseHandle(m_hMutex);
            m_hMutex = nullptr;
        }
    }

    HANDLE m_hMutex;
    std::shared_ptr<CLiveTsInput> m_Input;
    CTapeWriteJob m_Job;
    HANDLE m_hFile;           // ファイルに保存する場合
    std::wstring m_FileName;  // 保存先。テープへの録画ではファイルを作らない
    bool m_Failed;
    bool m_Stopping;   // 停止を指示した
    bool m_CanDetach;  // 裏で送り出しを続けられる
};

std::mutex g_SessionMutex;
std::map<DWORD, std::shared_ptr<CSession>> g_Sessions;
DWORD g_NextID = 1;

std::shared_ptr<CSession> FindSession(DWORD id)
{
    std::lock_guard<std::mutex> lock(g_SessionMutex);
    const auto it = g_Sessions.find(id);
    return it != g_Sessions.end() ? it->second : nullptr;
}

INT_PTR CALLBACK SettingDialogProc(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_INITDIALOG:
        {
            const auto &names = *reinterpret_cast<const std::vector<std::wstring> *>(lParam);
            const HWND hCombo = ::GetDlgItem(hDlg, IDC_DEVICE);
            for (const std::wstring &name : names)
                ::SendMessageW(hCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
            if (names.empty()) {
                ::EnableWindow(hCombo, FALSE);
                ::EnableWindow(::GetDlgItem(hDlg, IDOK), FALSE);
            } else {
                const int index = LoadDeviceIndex();
                ::SendMessageW(hCombo, CB_SETCURSEL,
                               index >= 0 && index < static_cast<int>(names.size()) ? index : 0, 0);
            }
        }
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDOK:
            {
                const LRESULT index = ::SendDlgItemMessageW(hDlg, IDC_DEVICE, CB_GETCURSEL, 0, 0);
                if (index != CB_ERR) {
                    ::WritePrivateProfileStringW(L"Device", L"SelectedDeviceIndex",
                                                 std::to_wstring(index).c_str(),
                                                 GetModuleSiblingPath(L".ini").c_str());
                }
            }
            [[fallthrough]];
        case IDCANCEL:
            ::EndDialog(hDlg, LOWORD(wParam));
            return TRUE;
        }
        break;
    }
    return FALSE;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        g_hInstance = hInstance;
    return TRUE;
}

extern "C" {

BOOL WINAPI CreateCtrl(DWORD *id)
{
    if (!id)
        return FALSE;
    std::lock_guard<std::mutex> lock(g_SessionMutex);
    *id = g_NextID++;
    g_Sessions[*id] = std::make_shared<CSession>();
    return TRUE;
}

BOOL WINAPI DeleteCtrl(DWORD id)
{
    std::shared_ptr<CSession> session = FindSession(id);
    if (!session)
        return FALSE;
    std::lock_guard<std::mutex> lock(g_SessionMutex);
    g_Sessions.erase(id);
    return TRUE;
}

BOOL WINAPI StartSave(DWORD id, LPCWSTR fileName, BOOL overWriteFlag, ULONGLONG)
{
    const std::shared_ptr<CSession> session = FindSession(id);
    return session && session->Start(fileName, overWriteFlag != FALSE);
}

BOOL WINAPI StopSave(DWORD id)
{
    const std::shared_ptr<CSession> session = FindSession(id);
    if (!session)
        return FALSE;
    session->Stop();
    return TRUE;
}

BOOL WINAPI GetSaveFilePath(DWORD id, WCHAR *filePath, DWORD *filePathSize)
{
    const std::shared_ptr<CSession> session = FindSession(id);
    if (!session || !filePathSize)
        return FALSE;
    const std::wstring &name = session->GetFileName();
    const DWORD size = static_cast<DWORD>(name.size()) + 1;
    if (filePath) {
        if (*filePathSize < size)
            return FALSE;
        wcscpy_s(filePath, *filePathSize, name.c_str());
    }
    *filePathSize = size;
    return TRUE;
}

BOOL WINAPI AddTSBuff(DWORD id, BYTE *data, DWORD size, DWORD *writeSize)
{
    const std::shared_ptr<CSession> session = FindSession(id);
    const bool added = session && data && session->Add(data, size);
    if (writeSize)
        *writeSize = added ? size : 0;
    return added;
}

void WINAPI Setting(HWND parentWnd)
{
    // 呼び出し元の COM の状態に触れないよう、デバイスの列挙は別スレッドで行う
    std::vector<std::wstring> names;
    std::thread([&names] {
        CVcrDevice device;
        device.EnumDevices(&names);
    }).join();

    ::DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_SETTING), parentWnd, SettingDialogProc,
                      reinterpret_cast<LPARAM>(&names));
}

} // extern "C"
