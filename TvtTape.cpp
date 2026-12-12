#define TVTEST_PLUGIN_CLASS_IMPLEMENT
#include "TvtTape.h"
#include "resource.h"
#include "DeckLock.h"

#include <algorithm>
#include <cstring>
#include <numeric>
#include <commctrl.h>
#include <commdlg.h>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")

TVTest::CTVTestPlugin *CreatePluginClass();

namespace {

constexpr wchar_t kPluginName[] = L"TvtTape";
constexpr wchar_t kPluginDescription[] = L"VCR 制御プラグイン BonDriver_Pipe 対応";
constexpr wchar_t kDefaultIconBitmap[] = L"TvtTapeButtons.bmp";
constexpr int kBitmapIconCount = 8;
constexpr int kStateWidth = 96;
constexpr int kTimeCodeWidth = 60;
constexpr int kButtonWidthFallback = 20;
constexpr COLORREF kPowerOnColor = RGB(0x00, 0xAA, 0x00);
constexpr wchar_t kPreviewWindowClassName[] = L"TvtTapePreviewWindow";
constexpr UINT WM_TVTTAPE_PREVIEW_FRAME_READY = WM_APP + 1;
constexpr WORD kInvalidPid = 0xFFFF;

enum UiItemId {
    UI_ITEM_DEVICE = 1,
    UI_ITEM_POWER,
    UI_ITEM_REW,
    UI_ITEM_PLAY_PAUSE,
    UI_ITEM_STOP,
    UI_ITEM_FF,
    UI_ITEM_RECORD,
    UI_ITEM_STATE,
    UI_ITEM_TIMECODE,
};

enum TransportAction {
    TRANSPORT_POWER = 0,
    TRANSPORT_REW,
    TRANSPORT_PLAY_PAUSE,
    TRANSPORT_STOP,
    TRANSPORT_FF,
    TRANSPORT_RECORD,
};

enum TransportIconIndex {
    ICON_VCR = 0,
    ICON_POWER,
    ICON_REW,
    ICON_PLAY,
    ICON_PAUSE,
    ICON_STOP,
    ICON_FF,
    ICON_RECORD,
};

enum CommandId {
    COMMAND_DEVICE_MENU = 1,
    COMMAND_DEVICE_REOPEN,
    COMMAND_POWER,
    COMMAND_REW,
    COMMAND_PLAY_PAUSE,
    COMMAND_STOP,
    COMMAND_FF,
    COMMAND_RECORD,
    COMMAND_TAPE_WRITE,
};

constexpr TVTest::CommandInfo kCommandList[] = {
    { COMMAND_DEVICE_MENU, L"TvtTapeDeviceMenu", L"デバイスメニュー表示" },
    { COMMAND_DEVICE_REOPEN, L"TvtTapeReopenDevice", L"デバイスを開き直す" },
    { COMMAND_POWER, L"TvtTapePower", L"電源オン/オフ" },
    { COMMAND_REW, L"TvtTapeRewind", L"巻き戻し" },
    { COMMAND_PLAY_PAUSE, L"TvtTapePlayPause", L"再生/一時停止" },
    { COMMAND_STOP, L"TvtTapeStop", L"停止" },
    { COMMAND_FF, L"TvtTapeFastForward", L"早送り" },
    { COMMAND_RECORD, L"TvtTapeRecord", L"録画開始/停止" },
    { COMMAND_TAPE_WRITE, L"TvtTapeWriteFile", L"ファイルをテープに書き込む/中止" },
};

CTvtTape *g_TimerOwner = nullptr;

const wchar_t *GetCommandTextById(int commandId)
{
    for (const auto &command : kCommandList) {
        if (command.ID == commandId)
            return command.pszText;
    }

    return nullptr;
}

int GetCommandIdForTransportAction(int action)
{
    switch (action) {
    case TRANSPORT_POWER:
        return COMMAND_POWER;
    case TRANSPORT_REW:
        return COMMAND_REW;
    case TRANSPORT_PLAY_PAUSE:
        return COMMAND_PLAY_PAUSE;
    case TRANSPORT_STOP:
        return COMMAND_STOP;
    case TRANSPORT_FF:
        return COMMAND_FF;
    case TRANSPORT_RECORD:
        return COMMAND_RECORD;
    default:
        return 0;
    }
}

bool IsAbsolutePath(const std::wstring &path)
{
    return path.size() >= 2 && path[1] == L':' || (path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\');
}

const wchar_t *GetFallbackLabel(int action, bool showPause)
{
    switch (action) {
    case TRANSPORT_POWER:
        return showPause ? L"電源オン" : L"電源オフ";
    case TRANSPORT_REW:
        return L"巻き戻し";
    case TRANSPORT_PLAY_PAUSE:
        return showPause ? L"一時停止" : L"再生";
    case TRANSPORT_STOP:
        return L"停止";
    case TRANSPORT_FF:
        return L"早送り";
    case TRANSPORT_RECORD:
        return showPause ? L"録画停止" : L"録画";
    default:
        return L"";
    }
}

bool IsPreviewTransportState(CVcrDevice::TransportState state)
{
    switch (state) {
    case CVcrDevice::TransportState::PlayFastestReverse:
    case CVcrDevice::TransportState::PlayFastestForward:
        return true;
    default:
        return false;
    }
}

class CDeviceStatusItem : public CStatusItem
{
public:
    CDeviceStatusItem(CStatusView *pStatus, CTvtTape *pOwner, int width)
        : CStatusItem(pStatus, UI_ITEM_DEVICE, width)
        , m_pOwner(pOwner)
    {
        m_MinWidth = width;
    }

    void Draw(HDC hdc, const RECT *pRect) override
    {
        if (!m_pOwner->DrawTransportIcon(hdc, *pRect, ICON_VCR, ::GetTextColor(hdc))) {
            RECT rc = *pRect;
            ::DrawTextW(hdc, L"VCR", -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }

    void OnLButtonDown(int, int) override
    {
        POINT pt = {};
        UINT flags = 0;
        if (GetMenuPos(&pt, &flags))
            m_pOwner->ExecuteCommandById(COMMAND_DEVICE_MENU, &pt, flags | TPM_RIGHTBUTTON);
    }

private:
    CTvtTape *m_pOwner;
};

class CTransportButtonItem : public CStatusItem
{
public:
    CTransportButtonItem(CStatusView *pStatus, CTvtTape *pOwner, int id, int action, int width)
        : CStatusItem(pStatus, id, width)
        , m_pOwner(pOwner)
        , m_Action(action)
    {
        m_MinWidth = width;
    }

    bool IsEnabled() const override { return m_pOwner->IsTransportEnabled(m_Action); }

    void Draw(HDC hdc, const RECT *pRect) override
    {
        int iconIndex = ICON_PLAY;
        COLORREF iconColor = ::GetTextColor(hdc);
        switch (m_Action) {
        case TRANSPORT_POWER:
            iconIndex = ICON_POWER;
            if (m_pOwner->IsPowered())
                iconColor = kPowerOnColor;
            break;
        case TRANSPORT_REW:
            iconIndex = ICON_REW;
            break;
        case TRANSPORT_PLAY_PAUSE:
            iconIndex = m_pOwner->IsPlaying() ? ICON_PAUSE : ICON_PLAY;
            break;
        case TRANSPORT_STOP:
            iconIndex = ICON_STOP;
            break;
        case TRANSPORT_FF:
            iconIndex = ICON_FF;
            break;
        case TRANSPORT_RECORD:
            iconIndex = m_pOwner->IsRecording() ? ICON_STOP : ICON_RECORD;
            iconColor = m_pOwner->GetApp()->GetColor(L"StatusRecordingCircle");
            break;
        }
        if (!IsEnabled())
            iconColor = ::GetTextColor(hdc);

        if (!m_pOwner->DrawTransportIcon(hdc, *pRect, iconIndex, iconColor)) {
            RECT rc = *pRect;
            const bool state = m_Action == TRANSPORT_PLAY_PAUSE ? m_pOwner->IsPlaying() :
                m_Action == TRANSPORT_POWER ? m_pOwner->IsPowered() :
                m_Action == TRANSPORT_RECORD ? m_pOwner->IsRecording() : false;
            ::DrawTextW(hdc, GetFallbackLabel(m_Action, state), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }

    void OnLButtonDown(int, int) override
    {
        m_pOwner->ExecuteCommandById(GetCommandIdForTransportAction(m_Action));
    }

private:
    CTvtTape *m_pOwner;
    int m_Action;
};

class CTimeCodeStatusItem : public CStatusItem
{
public:
    CTimeCodeStatusItem(CStatusView *pStatus, CTvtTape *pOwner, int width)
        : CStatusItem(pStatus, UI_ITEM_TIMECODE, width)
        , m_pOwner(pOwner)
    {
        m_MinWidth = 40;
    }

    void Draw(HDC hdc, const RECT *pRect) override
    {
        RECT rc = *pRect;
        ::DrawTextW(hdc, m_pOwner->GetTimeCodeText().c_str(), -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

private:
    CTvtTape *m_pOwner;
};

class CTransportStateItem : public CStatusItem
{
public:
    CTransportStateItem(CStatusView *pStatus, CTvtTape *pOwner, int width)
        : CStatusItem(pStatus, UI_ITEM_STATE, width)
        , m_pOwner(pOwner)
    {
        m_MinWidth = 72;
    }

    void Draw(HDC hdc, const RECT *pRect) override
    {
        RECT rc = *pRect;
        ::DrawTextW(hdc, m_pOwner->GetStateText().c_str(), -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

private:
    CTvtTape *m_pOwner;
};

} // namespace

CTvtTape::CTvtTape()
    : m_TimerID(0)
    , m_PollIntervalMs(500)
    , m_ButtonIconSize(0)
    , m_StatusViewInitialized(false)
    , m_TapeWriteDialog(false)
    , m_PipeDriver(false)
    , m_DeckBusy(false)
    , m_SelectedDeviceIndex(-1)
    , m_StateText(L"初期化中...")
    , m_TimeCodeText(L"--:--:--")
    , m_ZeroBitrateStartTick(0)
    , m_RecordStopTriggered(false)
    , m_hwndPreview(nullptr)
    , m_PreviewDecoderInitialized(false)
    , m_PreviewDecoderErrorLogged(false)
    , m_PreviewFrameReady(0)
    , m_PreviewHoldUntilMainVideoPlayback(false)
    , m_LastTransportState(CVcrDevice::TransportState::Unknown)
    , m_MainVideoStreamArrived(0)
    , m_PreviewPmtPid(kInvalidPid)
    , m_PreviewVideoPid(kInvalidPid)
    , m_PreviewFrameWidth(0)
    , m_PreviewFrameHeight(0)
    , m_PreviewFrameAspectX(1)
    , m_PreviewFrameAspectY(1)
    , m_PreviewFrameRowBytes(0)
{
    ::InitializeCriticalSection(&m_PreviewLock);
    m_PreviewDecoder.SetFrameCapture(this);
}

CTvtTape::~CTvtTape()
{
    ::DeleteCriticalSection(&m_PreviewLock);
}

bool CTvtTape::GetPluginInfo(TVTest::PluginInfo *pInfo)
{
    if (!pInfo)
        return false;

    pInfo->Type = TVTest::PLUGIN_TYPE_NORMAL;
    pInfo->Flags = TVTest::PLUGIN_FLAG_NONE;
    pInfo->pszPluginName = kPluginName;
    pInfo->pszCopyright = L"2026 yyya_nico";
    pInfo->pszDescription = kPluginDescription;
    return true;
}

bool CTvtTape::Initialize()
{
    if (!m_pApp->SetEventCallback(EventCallback, this))
        return false;

    RegisterCommands();

    m_VcrDevice.SetTsDataCallback([this](const BYTE *pData, size_t size) {
        if (!m_PipeControl.SendTsData(pData, size)) {
            static bool logged = false;
            if (!logged) {
                m_pApp->AddLog(L"failed to send TS to BonDriver_Pipe data pipe", TVTest::LOG_TYPE_WARNING);
                logged = true;
            }
        }
        HandlePreviewTsData(pData, size);
    });

    if (!m_pApp->SetVideoStreamCallback(VideoStreamCallback, this)) {
        m_pApp->AddLog(L"映像ストリームコールバックの登録に失敗しました", TVTest::LOG_TYPE_WARNING);
    }

    LoadSettings();
    InitializeStatusView();
    LoadButtonBitmap();
    RegisterStatusItems();
    SetStatusItemsVisible(m_pApp->IsPluginEnabled());
    UpdateDriverType();

    if (m_pApp->IsPluginEnabled()) {
        if (m_PipeDriver && !OpenDevice()) {
            m_StateText = L"デバイスのオープンに失敗しました";
            m_pApp->AddLog(L"デバイスのオープンに失敗しました", TVTest::LOG_TYPE_WARNING);
        }
        g_TimerOwner = this;
        m_TimerID = ::SetTimer(nullptr, 0, m_PollIntervalMs, TimerProc);
        if (!m_TimerID)
            m_pApp->AddLog(L"ステータス監視タイマーの開始に失敗しました", TVTest::LOG_TYPE_WARNING);
    } else {
        m_StateText = L"無効";
        m_TimeCodeText = L"--:--:--";
    }

    UpdateStatus();
    return true;
}

bool CTvtTape::Finalize()
{
    if (m_TimerID) {
        ::KillTimer(nullptr, m_TimerID);
        m_TimerID = 0;
    }
    if (g_TimerOwner == this)
        g_TimerOwner = nullptr;

    m_pApp->SetVideoStreamCallback(nullptr, nullptr);

    DestroyPreviewWindow();
    m_PreviewDecoder.Finalize();
    StopTapeWrite();
    m_VcrDevice.Close();
    SaveSettings();
    return true;
}

bool CTvtTape::OnPluginEnable(bool fEnable)
{
    SetStatusItemsVisible(fEnable);

    if (fEnable) {
        m_pApp->SetVideoStreamCallback(VideoStreamCallback, this);
        LoadButtonBitmap();
        UpdateDriverType();
        if (m_PipeDriver && !OpenDevice()) {
            m_StateText = L"デバイスのオープンに失敗しました";
            m_pApp->AddLog(L"デバイスのオープンに失敗しました", TVTest::LOG_TYPE_WARNING);
        }
        if (!m_TimerID) {
            g_TimerOwner = this;
            m_TimerID = ::SetTimer(nullptr, 0, m_PollIntervalMs, TimerProc);
            if (!m_TimerID)
                m_pApp->AddLog(L"ステータス監視タイマーの開始に失敗しました", TVTest::LOG_TYPE_WARNING);
        }
    } else {
        m_pApp->SetVideoStreamCallback(nullptr, nullptr);
        if (m_TimerID) {
            ::KillTimer(nullptr, m_TimerID);
            m_TimerID = 0;
        }
        if (g_TimerOwner == this)
            g_TimerOwner = nullptr;
        DestroyPreviewWindow();
        m_PreviewDecoder.Close();
        ResetPreviewStreamState();
        m_PreviewHoldUntilMainVideoPlayback = false;
        m_LastTransportState = CVcrDevice::TransportState::Unknown;
        ::InterlockedExchange(&m_MainVideoStreamArrived, 0);
        StopTapeWrite();
        m_VcrDevice.Close();
        m_StateText = L"無効";
        m_TimeCodeText = L"--:--:--";
    }

    UpdateStatus();
    return true;
}

bool CTvtTape::OnStatusItemDraw(TVTest::StatusItemDrawInfo *pInfo)
{
    if (!pInfo || pInfo->ID != STATUS_ITEM_TRANSPORT_ROW)
        return false;

    if (pInfo->Flags & TVTest::STATUS_ITEM_DRAW_FLAG_PREVIEW) {
        m_pApp->ThemeDrawText(pInfo->pszStyle, pInfo->hdc, L"TvtTapeステータスバー", pInfo->DrawRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE, pInfo->Color);
        return true;
    }

    AdjustStatusLayout();
    m_pApp->ThemeDrawBackground(L"status-bar.item", pInfo->hdc, pInfo->ItemRect);

    RECT hotRect = {};
    if (m_StatusView.GetHotRect(pInfo->ItemRect, &hotRect)) {
        m_pApp->ThemeDrawBackground(L"status-bar.item.hot", pInfo->hdc, hotRect);
    }

    LOGFONTW logFont = {};
    if (m_pApp->GetFont(L"StatusBarFont", &logFont)) {
        m_StatusView.Draw(
            pInfo->hdc,
            pInfo->ItemRect,
            logFont,
            m_pApp->GetColor(L"StatusText"),
            m_pApp->GetColor(L"StatusBack"),
            m_pApp->GetColor(L"StatusHighlightText"),
            m_pApp->GetColor(L"StatusHighlightBack"));
    }
    return true;
}

bool CTvtTape::OnStatusItemMouseEvent(TVTest::StatusItemMouseEventInfo *pInfo)
{
    if (!pInfo || pInfo->ID != STATUS_ITEM_TRANSPORT_ROW)
        return false;

    AdjustStatusLayout();

    CStatusView::MOUSE_ACTION action = CStatusView::MOUSE_ACTION_NONE;
    switch (pInfo->Action) {
    case TVTest::STATUS_ITEM_MOUSE_ACTION_LDOWN:
        action = CStatusView::MOUSE_ACTION_LDOWN;
        break;
    case TVTest::STATUS_ITEM_MOUSE_ACTION_LUP:
        action = CStatusView::MOUSE_ACTION_LUP;
        break;
    case TVTest::STATUS_ITEM_MOUSE_ACTION_LDOUBLECLICK:
        action = CStatusView::MOUSE_ACTION_LDOUBLECLICK;
        break;
    case TVTest::STATUS_ITEM_MOUSE_ACTION_RDOWN:
        action = CStatusView::MOUSE_ACTION_RDOWN;
        break;
    case TVTest::STATUS_ITEM_MOUSE_ACTION_MOVE:
        action = CStatusView::MOUSE_ACTION_MOVE;
        break;
    default:
        break;
    }

    if (action == CStatusView::MOUSE_ACTION_NONE)
        return false;

    if (m_StatusView.OnMouseAction(action, pInfo->hwnd, pInfo->CursorPos, pInfo->ItemRect)) {
        RedrawStatusItems();
    }
    return true;
}

bool CTvtTape::OnStatusItemNotify(TVTest::StatusItemEventInfo *pInfo)
{
    if (!pInfo || pInfo->ID != STATUS_ITEM_TRANSPORT_ROW)
        return false;

    switch (pInfo->Event) {
    case TVTest::STATUS_ITEM_EVENT_ENTER:
        if (m_StatusView.OnViewEvent(CStatusView::VIEW_EVENT_ENTER))
            RedrawStatusItems();
        return true;

    case TVTest::STATUS_ITEM_EVENT_LEAVE:
        if (m_StatusView.OnViewEvent(CStatusView::VIEW_EVENT_LEAVE))
            RedrawStatusItems();
        return true;

    case TVTest::STATUS_ITEM_EVENT_CREATED:
    case TVTest::STATUS_ITEM_EVENT_SIZECHANGED:
    case TVTest::STATUS_ITEM_EVENT_STYLECHANGED:
    case TVTest::STATUS_ITEM_EVENT_FONTCHANGED:
        RedrawStatusItems();
        return true;

    case TVTest::STATUS_ITEM_EVENT_UPDATETIMER:
        return true;
    }

    return false;
}

LRESULT CALLBACK CTvtTape::EventCallback(UINT Event, LPARAM lParam1, LPARAM lParam2, void *pClientData)
{
    auto *pThis = static_cast<CTvtTape*>(pClientData);
    return pThis ? pThis->HandleEvent(Event, lParam1, lParam2, pClientData) : 0;
}

void CALLBACK CTvtTape::TimerProc(HWND, UINT, UINT_PTR idEvent, DWORD)
{
    auto *pThis = g_TimerOwner;
    if (pThis && pThis->m_TimerID == idEvent) {
        pThis->MonitorRecordingBitrate();
        if (pThis->m_TapeWriteJob.IsActive())
            pThis->PollTapeWrite();
        else if (pThis->m_VcrDevice.IsOpen())
            pThis->UpdateStatus();
        else if (pThis->m_DeckBusy && !pThis->IsDeckRecording()) {
            pThis->m_DeckBusy = false;
            if (!pThis->OpenDevice() && pThis->m_PipeDriver)
                pThis->m_pApp->AddLog(L"デバイスのオープンに失敗しました", TVTest::LOG_TYPE_WARNING);
            pThis->UpdateStatus();
        }
    }
}

LRESULT CALLBACK CTvtTape::VideoStreamCallback(DWORD, const void *pData, SIZE_T Size, void *pClientData)
{
    auto *pThis = static_cast<CTvtTape *>(pClientData);
    if (!pThis || !pData || Size == 0)
        return 0;

    if (pThis->m_VcrDevice.GetTransportState() == CVcrDevice::TransportState::Play)
        ::InterlockedExchange(&pThis->m_MainVideoStreamArrived, 1);

    return 0;
}

void CTvtTape::LoadSettings()
{
    m_IniPath = GetIniPath();
    m_SelectedDeviceIndex = ::GetPrivateProfileIntW(L"Device", L"SelectedDeviceIndex", -1, m_IniPath.c_str());
    int interval = ::GetPrivateProfileIntW(L"Status", L"PollIntervalMs", 500, m_IniPath.c_str());
    interval = std::clamp(interval, 100, 5000);
    m_PollIntervalMs = static_cast<UINT>(interval);

    const int channel = ::GetPrivateProfileIntW(L"Pipe", L"Channel", 0, m_IniPath.c_str());
    m_PipeControl.SetChannel(channel);

    wchar_t iconPath[MAX_PATH] = {};
    ::GetPrivateProfileStringW(L"UI", L"IconBitmapPath", kDefaultIconBitmap, iconPath, MAX_PATH, m_IniPath.c_str());
    m_ButtonBitmapPath = iconPath;
}

void CTvtTape::SaveSettings() const
{
    wchar_t value[64] = {};

    swprintf_s(value, L"%d", m_SelectedDeviceIndex);
    ::WritePrivateProfileStringW(L"Device", L"SelectedDeviceIndex", value, m_IniPath.c_str());

    swprintf_s(value, L"%u", m_PollIntervalMs);
    ::WritePrivateProfileStringW(L"Status", L"PollIntervalMs", value, m_IniPath.c_str());

    swprintf_s(value, L"%d", m_PipeControl.GetChannel());
    ::WritePrivateProfileStringW(L"Pipe", L"Channel", value, m_IniPath.c_str());

    ::WritePrivateProfileStringW(L"UI", L"IconBitmapPath", m_ButtonBitmapPath.c_str(), m_IniPath.c_str());
}

std::wstring CTvtTape::GetIniPath() const
{
    HMODULE hModule = nullptr;
    wchar_t modulePath[MAX_PATH] = {};
    if (!::GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&CreatePluginClass),
            &hModule)) {
        return L"TvtTape.ini";
    }

    const DWORD length = ::GetModuleFileNameW(hModule, modulePath, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return L"TvtTape.ini";

    std::wstring path(modulePath);
    const size_t extPos = path.find_last_of(L'.');
    const size_t sepPos = path.find_last_of(L"\\/");
    if (extPos != std::wstring::npos && (sepPos == std::wstring::npos || extPos > sepPos))
        path.erase(extPos);
    path += L".ini";
    return path;
}

std::wstring CTvtTape::ResolveUiFilePath(const std::wstring &fileName) const
{
    if (fileName.empty())
        return L"";
    if (IsAbsolutePath(fileName))
        return fileName;

    std::wstring basePath = m_IniPath.empty() ? GetIniPath() : m_IniPath;
    const size_t sepPos = basePath.find_last_of(L"\\/");
    if (sepPos == std::wstring::npos)
        return fileName;
    basePath.erase(sepPos + 1);
    return basePath + fileName;
}

void CTvtTape::InitializeStatusView()
{
    if (m_StatusViewInitialized)
        return;

    RECT margin = {4, 3, 4, 3};
    m_StatusView.SetItemMargin(margin);

    new CDeviceStatusItem(&m_StatusView, this, kButtonWidthFallback);
    new CTransportButtonItem(&m_StatusView, this, UI_ITEM_POWER, TRANSPORT_POWER, kButtonWidthFallback);
    new CTransportButtonItem(&m_StatusView, this, UI_ITEM_REW, TRANSPORT_REW, kButtonWidthFallback);
    new CTransportButtonItem(&m_StatusView, this, UI_ITEM_PLAY_PAUSE, TRANSPORT_PLAY_PAUSE, kButtonWidthFallback);
    new CTransportButtonItem(&m_StatusView, this, UI_ITEM_STOP, TRANSPORT_STOP, kButtonWidthFallback);
    new CTransportButtonItem(&m_StatusView, this, UI_ITEM_FF, TRANSPORT_FF, kButtonWidthFallback);
    new CTransportButtonItem(&m_StatusView, this, UI_ITEM_RECORD, TRANSPORT_RECORD, kButtonWidthFallback);
    new CTransportStateItem(&m_StatusView, this, kStateWidth);
    new CTimeCodeStatusItem(&m_StatusView, this, kTimeCodeWidth);

    m_StatusViewInitialized = true;
}

void CTvtTape::LoadButtonBitmap()
{
    m_ButtonIcons.Destroy();
    m_ButtonIconSize = 0;

    HMODULE hModule = nullptr;
    ::GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&CreatePluginClass),
        &hModule);

    if (hModule)
        m_ButtonIcons.Load(hModule, IDB_TVTAPE_BUTTONS, LR_CREATEDIBSECTION);

    if (!m_ButtonIcons.IsCreated()) {
        const std::wstring path = ResolveUiFilePath(m_ButtonBitmapPath.empty() ? std::wstring(kDefaultIconBitmap) : m_ButtonBitmapPath);
        if (path.empty())
            return;
        if (!m_ButtonIcons.Load(nullptr, path.c_str(), LR_CREATEDIBSECTION | LR_LOADFROMFILE))
            return;
    }

    const int iconHeight = m_ButtonIcons.GetHeight();
    const int iconWidth = m_ButtonIcons.GetWidth();
    if (iconHeight <= 0 || iconWidth < iconHeight * kBitmapIconCount) {
        m_ButtonIcons.Destroy();
        return;
    }

    m_ButtonIconSize = iconHeight;
}

void CTvtTape::AdjustStatusLayout()
{
    CStatusItem *pDevice = m_StatusView.GetItemByID(UI_ITEM_DEVICE);
    CStatusItem *pPower = m_StatusView.GetItemByID(UI_ITEM_POWER);
    CStatusItem *pRew = m_StatusView.GetItemByID(UI_ITEM_REW);
    CStatusItem *pPlayPause = m_StatusView.GetItemByID(UI_ITEM_PLAY_PAUSE);
    CStatusItem *pStop = m_StatusView.GetItemByID(UI_ITEM_STOP);
    CStatusItem *pFf = m_StatusView.GetItemByID(UI_ITEM_FF);
    CStatusItem *pRecord = m_StatusView.GetItemByID(UI_ITEM_RECORD);
    CStatusItem *pState = m_StatusView.GetItemByID(UI_ITEM_STATE);
    CStatusItem *pTimeCode = m_StatusView.GetItemByID(UI_ITEM_TIMECODE);
    if (!pDevice || !pPower || !pRew || !pPlayPause || !pStop || !pFf || !pRecord || !pState || !pTimeCode)
        return;

    const int buttonWidth = GetButtonWidth();

    pDevice->SetWidth(buttonWidth);
    pPower->SetWidth(buttonWidth);
    pRew->SetWidth(buttonWidth);
    pPlayPause->SetWidth(buttonWidth);
    pStop->SetWidth(buttonWidth);
    pFf->SetWidth(buttonWidth);
    pRecord->SetWidth(buttonWidth);
    pState->SetWidth(kStateWidth);
    pTimeCode->SetWidth(kTimeCodeWidth);
}

void CTvtTape::RegisterCommands()
{
    m_pApp->RegisterCommand(kCommandList, _countof(kCommandList));
}

bool CTvtTape::OnCommand(int ID)
{
    return ExecuteCommandById(ID);
}

bool CTvtTape::ExecuteCommandById(int commandId, const POINT *pt, UINT flags)
{
    if (commandId == COMMAND_TAPE_WRITE) {
        if (m_TapeWriteJob.IsActive())
            ConfirmCancelTapeWrite();
        else
            StartTapeWrite();
        return true;
    }
    if (commandId == COMMAND_DEVICE_REOPEN && m_TapeWriteJob.IsActive())
        return true;

    switch (commandId) {
    case COMMAND_DEVICE_MENU:
        {
            POINT menuPt;
            UINT menuFlags;
            HWND menuHwnd = m_pApp->GetAppWindow();
            
            if (pt && flags) {
                menuPt = *pt;
                menuFlags = flags;
            
                TVTest::StatusItemGetInfo info;
                info.Mask = TVTest::STATUS_ITEM_GET_INFO_MASK_HWND;
                info.ID = 1;
                if (m_pApp->GetStatusItemInfo(&info)) {
                    menuHwnd = info.hwnd;
                }
            } else {
                // フォールバック：アプリウィンドウの左上端を使用
                menuPt.x = 0;
                menuPt.y = 0;
                menuFlags = TPM_RIGHTBUTTON;
                ::ClientToScreen(menuHwnd, &menuPt);
            }
            ShowDeviceMenuAt(menuPt, menuFlags, menuHwnd);
        }
        return true;

    case COMMAND_DEVICE_REOPEN:
        if (!ReopenDevice()) {
            m_pApp->AddLog(L"デバイスのオープンに失敗しました", TVTest::LOG_TYPE_WARNING);
        }
        return true;

    case COMMAND_POWER:
        ExecuteTransportAction(TRANSPORT_POWER);
        return true;

    case COMMAND_REW:
        ExecuteTransportAction(TRANSPORT_REW);
        return true;

    case COMMAND_PLAY_PAUSE:
        ExecuteTransportAction(TRANSPORT_PLAY_PAUSE);
        return true;

    case COMMAND_STOP:
        ExecuteTransportAction(TRANSPORT_STOP);
        return true;

    case COMMAND_FF:
        ExecuteTransportAction(TRANSPORT_FF);
        return true;

    case COMMAND_RECORD:
        ExecuteTransportAction(TRANSPORT_RECORD);
        return true;

    default:
        return false;
    }
}

void CTvtTape::RegisterStatusItems()
{
    TVTest::StatusItemInfo info = {};
    info.Size = sizeof(info);
    info.Flags = TVTest::STATUS_ITEM_FLAG_TIMERUPDATE;
    info.Style = TVTest::STATUS_ITEM_STYLE_FORCEFULLROW;
    info.ID = STATUS_ITEM_TRANSPORT_ROW;
    info.pszIDText = L"TvtTape.TransportRow";
    info.pszName = L"TvtTapeステータスバー";
    info.MinWidth = 0;
    info.MaxWidth = -1;
    info.DefaultWidth = TVTest::StatusItemWidthByFontSize(18);
    info.MinHeight = 0;
    m_pApp->RegisterStatusItem(&info);

    TVTest::StatusItemSetInfo setInfo = {};
    setInfo.Size = sizeof(setInfo);
    setInfo.Mask = TVTest::STATUS_ITEM_SET_INFO_MASK_STATE;
    setInfo.StateMask = TVTest::STATUS_ITEM_STATE_VISIBLE;
    setInfo.State = TVTest::STATUS_ITEM_STATE_VISIBLE;
    setInfo.ID = STATUS_ITEM_TRANSPORT_ROW;
    m_pApp->SetStatusItem(&setInfo);
}

void CTvtTape::SetStatusItemsVisible(bool visible)
{
    TVTest::StatusItemSetInfo setInfo = {};
    setInfo.Size = sizeof(setInfo);
    setInfo.Mask = TVTest::STATUS_ITEM_SET_INFO_MASK_STATE;
    setInfo.StateMask = TVTest::STATUS_ITEM_STATE_VISIBLE;
    setInfo.State = visible ? TVTest::STATUS_ITEM_STATE_VISIBLE : TVTest::STATUS_ITEM_STATE_NONE;
    setInfo.ID = STATUS_ITEM_TRANSPORT_ROW;
    m_pApp->SetStatusItem(&setInfo);
}

void CTvtTape::RedrawStatusItems()
{
    m_pApp->StatusItemNotify(STATUS_ITEM_TRANSPORT_ROW, TVTest::STATUS_ITEM_NOTIFY_REDRAW);
}

void CTvtTape::UpdateStatus()
{
    // 書き込み中はデバイスを作業スレッドが使っているので、触らない
    if (m_TapeWriteJob.IsActive()) {
        UpdateTapeWriteStatus();
        return;
    }

    if (!m_VcrDevice.IsOpen()) {
        m_DeviceNames.clear();
        if (!m_PipeDriver) {
            m_StateText = L"BonDriver_Pipe未選択";
        } else if (m_VcrDevice.EnumDevices(&m_DeviceNames) && !m_DeviceNames.empty()) {
            m_StateText = L"デバイスが検出されました";
        } else {
            m_StateText = L"接続されていません";
        }

        m_TimeCodeText = L"--:--:--";
        m_PreviewHoldUntilMainVideoPlayback = false;
        m_LastTransportState = CVcrDevice::TransportState::Unknown;
        ::InterlockedExchange(&m_MainVideoStreamArrived, 0);
        UpdatePreviewWindow();
        RedrawStatusItems();
        return;
    }

    const CVcrDevice::TransportState previousState = m_LastTransportState;
    m_VcrDevice.UpdateTransportState();
    const CVcrDevice::TransportState currentState = m_VcrDevice.GetTransportState();
    HandlePreviewTransportTransition(previousState, currentState);
    m_LastTransportState = currentState;
    m_StateText = m_VcrDevice.GetTransportStateText();

    long hour = 0;
    long minute = 0;
    long second = 0;
    long frame = 0;
    bool isNegative = false;
    if (m_VcrDevice.GetTimeCode(&hour, &minute, &second, &frame, &isNegative)) {
        wchar_t timeCode[32] = {};
        if (isNegative)
            swprintf_s(timeCode, L"-%02ld:%02ld:%02ld", hour, minute, second);
        else
            swprintf_s(timeCode, L"%02ld:%02ld:%02ld", hour, minute, second);
        m_TimeCodeText = timeCode;
    } else {
        m_TimeCodeText = L"--:--:--";
    }

    UpdatePreviewWindow();
    RedrawStatusItems();
}

void CTvtTape::HandlePreviewTransportTransition(
    CVcrDevice::TransportState previousState,
    CVcrDevice::TransportState currentState)
{
    if (IsPreviewTransportState(currentState)) {
        m_PreviewHoldUntilMainVideoPlayback = false;
        ::InterlockedExchange(&m_MainVideoStreamArrived, 0);
        return;
    }

    if (IsPreviewTransportState(previousState)
            && currentState == CVcrDevice::TransportState::Play
            && ::InterlockedCompareExchange(&m_PreviewFrameReady, 0, 0) != 0) {
        m_PreviewHoldUntilMainVideoPlayback = true;
        ::InterlockedExchange(&m_MainVideoStreamArrived, 0);
        return;
    }

    if (currentState != CVcrDevice::TransportState::Play)
        m_PreviewHoldUntilMainVideoPlayback = false;
}

void CTvtTape::UpdatePreviewWindow()
{
    const CVcrDevice::TransportState currentState = m_VcrDevice.GetTransportState();
    const bool previewTransport = m_VcrDevice.IsOpen() && IsPreviewTransportState(currentState);

    if (m_PreviewHoldUntilMainVideoPlayback
            && currentState == CVcrDevice::TransportState::Play
            && ::InterlockedCompareExchange(&m_MainVideoStreamArrived, 0, 1) == 1) {
        m_PreviewHoldUntilMainVideoPlayback = false;
    }

    const bool keepVisible = m_PreviewHoldUntilMainVideoPlayback;
    const bool hasPreviewFrame = ::InterlockedCompareExchange(&m_PreviewFrameReady, 0, 0) != 0;
    const bool shouldDisplayPreview = previewTransport ? hasPreviewFrame : keepVisible;

    if (!previewTransport && !keepVisible) {
        if (m_hwndPreview)
            ::ShowWindow(m_hwndPreview, SW_HIDE);
        m_PreviewDecoder.Close();
        ResetPreviewStreamState();
        ClearPreviewFrame();
        return;
    }

    if (!shouldDisplayPreview) {
        if (m_hwndPreview)
            ::ShowWindow(m_hwndPreview, SW_HIDE);
        return;
    }

    EnsurePreviewWindow();
    EnsurePreviewDecoder();
    if (!m_hwndPreview)
        return;

    UpdatePreviewWindowPosition();
    ::InvalidateRect(m_hwndPreview, nullptr, FALSE);
}

void CTvtTape::EnsurePreviewWindow()
{
    if (m_hwndPreview)
        return;

    HMODULE hModule = nullptr;
    if (!::GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&CreatePluginClass),
            &hModule)) {
        return;
    }

    static bool classRegistered = false;
    if (!classRegistered) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = PreviewWindowProc;
        wc.hInstance = hModule;
        wc.lpszClassName = kPreviewWindowClassName;
        wc.hCursor = ::LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        if (!::RegisterClassW(&wc) && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return;
        classRegistered = true;
    }

    HWND hwndParent = FindPreviewContainer();
    if (!hwndParent)
        return;
    m_hwndPreview = ::CreateWindowExW(
        WS_EX_NOACTIVATE | WS_EX_LAYERED,
        kPreviewWindowClassName,
        L"TvtTape Preview",
        WS_CHILD,
        0, 0, 0, 0,
        hwndParent,
        nullptr,
        hModule,
        this);
    if (m_hwndPreview) {
        ::SetLayeredWindowAttributes(m_hwndPreview, 0, 255, LWA_ALPHA);
        ::SetWindowSubclass(hwndParent, PreviewContainerProc,
            reinterpret_cast<UINT_PTR>(this), reinterpret_cast<DWORD_PTR>(this));
    }
}

void CTvtTape::DestroyPreviewWindow()
{
    if (m_hwndPreview) {
        ::RemoveWindowSubclass(::GetParent(m_hwndPreview), PreviewContainerProc,
            reinterpret_cast<UINT_PTR>(this));
        ::DestroyWindow(m_hwndPreview);
        m_hwndPreview = nullptr;
    }
}

bool CTvtTape::ShouldShowPreviewWindow() const
{
    return m_VcrDevice.IsOpen() && IsPreviewTransportState(m_VcrDevice.GetTransportState());
}

bool CTvtTape::EnsurePreviewDecoder()
{
    if (m_PreviewDecoderInitialized)
        return true;

    if (!m_PreviewDecoder.Initialize()) {
        if (!m_PreviewDecoderErrorLogged && m_pApp) {
            m_pApp->AddLog(L"TVTestVideoDecoder.ax の初期化に失敗しました", TVTest::LOG_TYPE_WARNING);
            m_PreviewDecoderErrorLogged = true;
        }
        return false;
    }

    if (!m_PreviewDecoder.Open(MAKEFOURCC('m', 'p', '2', 'v'))) {
        if (!m_PreviewDecoderErrorLogged && m_pApp) {
            m_pApp->AddLog(L"MPEG-2 プレビュー デコーダのオープンに失敗しました", TVTest::LOG_TYPE_WARNING);
            m_PreviewDecoderErrorLogged = true;
        }
        return false;
    }

    m_PreviewDecoderInitialized = true;
    return true;
}

HWND CTvtTape::FindPreviewContainer() const
{
    if (!m_pApp)
        return nullptr;
    TVTest::HostInfo info{};
    std::wstring appName = L"TVTest";
    if (m_pApp->GetHostInfo(&info) && info.pszAppName)
        appName = info.pszAppName;
    struct Search {
        std::wstring className;
        HWND found = nullptr;
    } search{ appName + L" Video Container" };
    // Fullscreen uses a separate top-level window on the host UI thread.
    ::EnumThreadWindows(::GetWindowThreadProcessId(m_pApp->GetAppWindow(), nullptr),
        [](HWND root, LPARAM param) -> BOOL {
            auto *search = reinterpret_cast<Search *>(param);
            if (::IsWindowVisible(root)) {
                ::EnumChildWindows(root, [](HWND child, LPARAM param) -> BOOL {
                    auto *search = reinterpret_cast<Search *>(param);
                    wchar_t name[256]{};
                    ::GetClassNameW(child, name, _countof(name));
                    if (search->className == name && ::IsWindowVisible(child)) {
                        search->found = child;
                        return FALSE;
                    }
                    return TRUE;
                }, param);
            }
            return search->found ? FALSE : TRUE;
        }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

LRESULT CALLBACK CTvtTape::PreviewContainerProc(HWND hwnd, UINT message, WPARAM wParam,
    LPARAM lParam, UINT_PTR subclassId, DWORD_PTR data)
{
    auto *self = reinterpret_cast<CTvtTape *>(data);
    const LRESULT result = ::DefSubclassProc(hwnd, message, wParam, lParam);
    if (message == WM_NCDESTROY) {
        ::RemoveWindowSubclass(hwnd, PreviewContainerProc, subclassId);
    } else if (message == WM_SIZE || message == WM_WINDOWPOSCHANGED) {
        if (self->m_hwndPreview && ::GetParent(self->m_hwndPreview) == hwnd) {
            RECT rect{};
            ::GetClientRect(hwnd, &rect);
            ::SetWindowPos(self->m_hwndPreview, HWND_TOP, 0, 0,
                rect.right, rect.bottom, SWP_NOACTIVATE);
            ::InvalidateRect(self->m_hwndPreview, nullptr, FALSE);
        }
    }
    return result;
}

void CTvtTape::UpdatePreviewWindowPosition()
{
    if (!m_hwndPreview)
        return;
    HWND parent = FindPreviewContainer();
    if (!parent) {
        ::ShowWindow(m_hwndPreview, SW_HIDE);
        return;
    }
    HWND oldParent = ::GetParent(m_hwndPreview);
    if (oldParent != parent) {
        ::SetLastError(ERROR_SUCCESS);
        if (!::SetParent(m_hwndPreview, parent) && ::GetLastError() != ERROR_SUCCESS) {
            ::ShowWindow(m_hwndPreview, SW_HIDE);
            return;
        }
        ::RemoveWindowSubclass(oldParent, PreviewContainerProc, reinterpret_cast<UINT_PTR>(this));
        ::SetWindowSubclass(parent, PreviewContainerProc,
            reinterpret_cast<UINT_PTR>(this), reinterpret_cast<DWORD_PTR>(this));
    }
    RECT rect{};
    ::GetClientRect(parent, &rect);
    ::SetWindowPos(m_hwndPreview, HWND_TOP, 0, 0, rect.right, rect.bottom,
        SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void CTvtTape::HandlePreviewTsData(const BYTE *pData, size_t dataSize)
{
    if (!ShouldShowPreviewWindow() || !EnsurePreviewDecoder() || !pData || dataSize < 188)
        return;

    for (size_t offset = 0; offset + 188 <= dataSize; offset += 188) {
        const BYTE *pPacket = pData + offset;
        if (pPacket[0] != 0x47)
            continue;

        const WORD pid = static_cast<WORD>(((pPacket[1] & 0x1F) << 8) | pPacket[2]);
        const bool payloadUnitStart = (pPacket[1] & 0x40) != 0;
        const BYTE adaptationFieldControl = (pPacket[3] >> 4) & 0x03;
        size_t payloadOffset = 4;
        if ((adaptationFieldControl & 0x02) != 0) {
            payloadOffset += 1 + pPacket[4];
        }
        if ((adaptationFieldControl & 0x01) == 0 || payloadOffset >= 188)
            continue;

        const BYTE *pPayload = pPacket + payloadOffset;
        const size_t payloadSize = 188 - payloadOffset;

        if (pid == 0x0000) {
            ParsePatPacket(pPayload, payloadSize);
        } else if (m_PreviewPmtPid != kInvalidPid && pid == m_PreviewPmtPid) {
            ParsePmtPacket(pPayload, payloadSize);
        } else if (m_PreviewVideoPid != kInvalidPid && pid == m_PreviewVideoPid) {
            FeedPreviewVideoPacket(pPayload, payloadSize, payloadUnitStart);
        }
    }
}

void CTvtTape::ResetPreviewStreamState()
{
    m_PreviewPmtPid = kInvalidPid;
    m_PreviewVideoPid = kInvalidPid;
    m_PreviewDecoderInitialized = false;
    ::InterlockedExchange(&m_PreviewFrameReady, 0);
}

void CTvtTape::ClearPreviewFrame()
{
    ::EnterCriticalSection(&m_PreviewLock);
    m_PreviewFrameBuffer.clear();
    m_PreviewFrameWidth = 0;
    m_PreviewFrameHeight = 0;
    m_PreviewFrameAspectX = 1;
    m_PreviewFrameAspectY = 1;
    m_PreviewFrameRowBytes = 0;
    ::LeaveCriticalSection(&m_PreviewLock);
    if (m_hwndPreview)
        ::InvalidateRect(m_hwndPreview, nullptr, FALSE);
}

bool CTvtTape::ParsePatPacket(const BYTE *pPayload, size_t payloadSize)
{
    if (!pPayload || payloadSize < 8)
        return false;

    const size_t pointerField = pPayload[0];
    if (1 + pointerField + 8 > payloadSize)
        return false;

    const BYTE *pSection = pPayload + 1 + pointerField;
    if (pSection[0] != 0x00)
        return false;

    const size_t sectionLength = static_cast<size_t>(((pSection[1] & 0x0F) << 8) | pSection[2]);
    if (3 + sectionLength > payloadSize - 1 - pointerField || sectionLength < 9)
        return false;

    const BYTE *pProgram = pSection + 8;
    const BYTE *pEnd = pSection + 3 + sectionLength - 4;
    for (; pProgram + 4 <= pEnd; pProgram += 4) {
        const WORD programNumber = static_cast<WORD>((pProgram[0] << 8) | pProgram[1]);
        if (programNumber != 0) {
            m_PreviewPmtPid = static_cast<WORD>(((pProgram[2] & 0x1F) << 8) | pProgram[3]);
            return true;
        }
    }

    return false;
}

bool CTvtTape::ParsePmtPacket(const BYTE *pPayload, size_t payloadSize)
{
    if (!pPayload || payloadSize < 12)
        return false;

    const size_t pointerField = pPayload[0];
    if (1 + pointerField + 12 > payloadSize)
        return false;

    const BYTE *pSection = pPayload + 1 + pointerField;
    if (pSection[0] != 0x02)
        return false;

    const size_t sectionLength = static_cast<size_t>(((pSection[1] & 0x0F) << 8) | pSection[2]);
    if (sectionLength < 13 || 3 + sectionLength > payloadSize - 1 - pointerField)
        return false;

    const size_t programInfoLength = static_cast<size_t>(((pSection[10] & 0x0F) << 8) | pSection[11]);
    const BYTE *pStream = pSection + 12 + programInfoLength;
    const BYTE *pEnd = pSection + 3 + sectionLength - 4;
    for (; pStream + 5 <= pEnd; pStream += 5 + (((pStream[3] & 0x0F) << 8) | pStream[4])) {
        const BYTE streamType = pStream[0];
        if (streamType == 0x02) {
            m_PreviewVideoPid = static_cast<WORD>(((pStream[1] & 0x1F) << 8) | pStream[2]);
            return true;
        }
    }

    return false;
}

void CTvtTape::FeedPreviewVideoPacket(const BYTE *pPayload, size_t payloadSize, bool payloadUnitStart)
{
    if (!pPayload || payloadSize == 0)
        return;

    size_t esOffset = 0;
    if (payloadUnitStart) {
        if (payloadSize < 9 || pPayload[0] != 0x00 || pPayload[1] != 0x00 || pPayload[2] != 0x01)
            return;
        esOffset = 9 + pPayload[8];
        if (esOffset >= payloadSize)
            return;
    }

    m_PreviewDecoder.InputStream(pPayload + esOffset, payloadSize - esOffset);
}

bool CTvtTape::OnFrame(const CVideoDecoder::FrameInfo &frame)
{
    const int rowBytes = (frame.Width * frame.BitsPerPixel + 7) / 8;
    if (frame.Width <= 0 || frame.Height <= 0 || rowBytes <= 0)
        return false;

    ::EnterCriticalSection(&m_PreviewLock);
    m_PreviewFrameBuffer.resize(static_cast<size_t>(rowBytes) * static_cast<size_t>(frame.Height));
    m_PreviewFrameWidth = frame.Width;
    m_PreviewFrameHeight = frame.Height;
    m_PreviewFrameAspectX = frame.AspectRatioX > 0 ? frame.AspectRatioX : 1;
    m_PreviewFrameAspectY = frame.AspectRatioY > 0 ? frame.AspectRatioY : 1;
    m_PreviewFrameRowBytes = rowBytes;
    for (int y = 0; y < frame.Height; ++y) {
        std::memcpy(
            m_PreviewFrameBuffer.data() + static_cast<size_t>(y) * rowBytes,
            frame.Buffer + static_cast<size_t>(y) * frame.Pitch,
            rowBytes);
    }
    ::LeaveCriticalSection(&m_PreviewLock);

    ::InterlockedExchange(&m_PreviewFrameReady, 1);

    if (m_hwndPreview)
        ::PostMessageW(m_hwndPreview, WM_TVTTAPE_PREVIEW_FRAME_READY, 0, 0);
    return true;
}

LRESULT CALLBACK CTvtTape::PreviewWindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    auto *pThis = reinterpret_cast<CTvtTape *>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (uMsg) {
    case WM_NCCREATE:
        {
            const auto *pCreate = reinterpret_cast<CREATESTRUCTW *>(lParam);
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pCreate->lpCreateParams));
        }
        return TRUE;

    case WM_NCHITTEST:
        // Keep TVTest mouse commands (context menu, double-click, wheel) accessible.
        return HTTRANSPARENT;

    case WM_SIZE:
        ::InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_CLOSE:
        ::ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_TVTTAPE_PREVIEW_FRAME_READY:
        ::InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_ERASEBKGND:
        // Prevent default erase to avoid black flash between frame updates.
        return 1;

    case WM_DESTROY:
        if (pThis && pThis->m_hwndPreview == hwnd) {
            ::RemoveWindowSubclass(::GetParent(hwnd), PreviewContainerProc,
                reinterpret_cast<UINT_PTR>(pThis));
            pThis->m_hwndPreview = nullptr;
        }
        return 0;

    case WM_PAINT:
        {
            PAINTSTRUCT ps{};
            HDC hdc = ::BeginPaint(hwnd, &ps);

            RECT rc{};
            ::GetClientRect(hwnd, &rc);
            HBRUSH hbr = ::CreateSolidBrush(RGB(0, 0, 0));

            if (pThis) {
                ::EnterCriticalSection(&pThis->m_PreviewLock);
                if (!pThis->m_PreviewFrameBuffer.empty()
                        && pThis->m_PreviewFrameWidth > 0
                        && pThis->m_PreviewFrameHeight > 0
                        && pThis->m_PreviewFrameRowBytes > 0) {
                    BITMAPINFO bmi = {};
                    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bmi.bmiHeader.biWidth = pThis->m_PreviewFrameWidth;
                    bmi.bmiHeader.biHeight = -pThis->m_PreviewFrameHeight;
                    bmi.bmiHeader.biPlanes = 1;
                    bmi.bmiHeader.biBitCount = 24;
                    bmi.bmiHeader.biCompression = BI_RGB;

                    const int destWidth = rc.right - rc.left;
                    const int destHeight = rc.bottom - rc.top;
                    const int srcWidth = pThis->m_PreviewFrameWidth;
                    const int srcHeight = pThis->m_PreviewFrameHeight;
                    int aspectX = pThis->m_PreviewFrameAspectX;
                    int aspectY = pThis->m_PreviewFrameAspectY;
                    if (aspectX <= 0)
                        aspectX = 1;
                    if (aspectY <= 0)
                        aspectY = 1;

                    const int gcdAspect = std::gcd(aspectX, aspectY);
                    if (gcdAspect > 1) {
                        aspectX /= gcdAspect;
                        aspectY /= gcdAspect;
                    }

                    // Treat decoder aspect as DAR (display aspect ratio), not PAR.
                    const long long displayWidth = static_cast<long long>(aspectX);
                    const long long displayHeight = static_cast<long long>(aspectY);
                    int drawWidth = destWidth;
                    int drawHeight = destHeight;
                    if (displayWidth > 0 && displayHeight > 0) {
                        if (static_cast<long long>(destWidth) * displayHeight > static_cast<long long>(destHeight) * displayWidth) {
                            drawWidth = static_cast<int>(static_cast<long long>(destHeight) * displayWidth / displayHeight);
                        } else {
                            drawHeight = static_cast<int>(static_cast<long long>(destWidth) * displayHeight / displayWidth);
                        }
                    }
                    const int drawLeft = rc.left + (destWidth - drawWidth) / 2;
                    const int drawTop = rc.top + (destHeight - drawHeight) / 2;
                    const int drawRight = drawLeft + drawWidth;
                    const int drawBottom = drawTop + drawHeight;

                    ::SetStretchBltMode(hdc, HALFTONE);
                    ::StretchDIBits(
                        hdc,
                        drawLeft,
                        drawTop,
                        drawWidth,
                        drawHeight,
                        0,
                        0,
                        srcWidth,
                        srcHeight,
                        pThis->m_PreviewFrameBuffer.data(),
                        &bmi,
                        DIB_RGB_COLORS,
                        SRCCOPY);

                    // Fill only letterbox areas to avoid full-screen black flash each frame.
                    if (drawTop > rc.top) {
                        RECT bar = { rc.left, rc.top, rc.right, drawTop };
                        ::FillRect(hdc, &bar, hbr);
                    }
                    if (drawBottom < rc.bottom) {
                        RECT bar = { rc.left, drawBottom, rc.right, rc.bottom };
                        ::FillRect(hdc, &bar, hbr);
                    }
                    if (drawLeft > rc.left) {
                        RECT bar = { rc.left, drawTop, drawLeft, drawBottom };
                        ::FillRect(hdc, &bar, hbr);
                    }
                    if (drawRight < rc.right) {
                        RECT bar = { drawRight, drawTop, rc.right, drawBottom };
                        ::FillRect(hdc, &bar, hbr);
                    }
                } else {
                    ::FillRect(hdc, &rc, hbr);
                }
                ::LeaveCriticalSection(&pThis->m_PreviewLock);
            } else {
                ::FillRect(hdc, &rc, hbr);
            }

            ::DeleteObject(hbr);

            ::EndPaint(hwnd, &ps);
        }
        return 0;
    }

    return ::DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

void CTvtTape::MonitorRecordingBitrate()
{
    // デッキからの取り込みを録画している場合だけ
    if (!m_PipeDriver) {
        m_ZeroBitrateStartTick = 0;
        return;
    }

    TVTest::RecordStatusInfo recordStatus = {};
    if (!m_pApp->GetRecordStatus(&recordStatus)) {
        m_ZeroBitrateStartTick = 0;
        m_RecordStopTriggered = false;
        return;
    }

    if (recordStatus.Status != TVTest::RECORD_STATUS_RECORDING) {
        m_ZeroBitrateStartTick = 0;
        m_RecordStopTriggered = false;
        return;
    }

    TVTest::StatusInfo status = {};
    if (!m_pApp->GetStatus(&status)) {
        m_ZeroBitrateStartTick = 0;
        return;
    }

    if (status.BitRate > 0) {
        m_ZeroBitrateStartTick = 0;
        m_RecordStopTriggered = false;
        return;
    }

    const ULONGLONG now = ::GetTickCount64();
    if (m_ZeroBitrateStartTick == 0) {
        m_ZeroBitrateStartTick = now;
        return;
    }

    if (!m_RecordStopTriggered && (now - m_ZeroBitrateStartTick) >= 5000ULL) {
        m_VcrDevice.Stop();
        m_PipeControl.Purge();
        if (m_pApp->StopRecord()) {
            m_pApp->AddLog(L"録画停止 (ビットレート0Mbpsが5秒経過)", TVTest::LOG_TYPE_WARNING);
        } else {
            m_pApp->AddLog(L"録画停止に失敗しました (ビットレート0Mbpsが5秒経過時)", TVTest::LOG_TYPE_WARNING);
        }
        m_RecordStopTriggered = true;
    }
}

bool CTvtTape::ShowDeviceMenuAt(const POINT &pt, UINT flags, HWND hwnd)
{
    if (hwnd == nullptr)
        return false;

    const bool writing = m_TapeWriteJob.IsActive();
    if (!writing) {
        m_DeviceNames.clear();
        m_VcrDevice.EnumDevices(&m_DeviceNames);
        RedrawStatusItems();  // 見つかったかどうかでボタンの有効・無効が変わる
    }

    HMENU hMenu = ::CreatePopupMenu();
    if (!hMenu)
        return false;

    const bool hasDevices = !m_DeviceNames.empty();

    if (!hasDevices) {
        ::AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, L"<<デバイスが見つかりません>>");
    } else {
        for (size_t i = 0; i < m_DeviceNames.size(); ++i) {
            UINT menuFlags = MF_STRING | (writing ? MF_GRAYED : 0);
            if (m_SelectedDeviceIndex == static_cast<int>(i) || (m_SelectedDeviceIndex < 0 && i == 0))
                menuFlags |= MF_CHECKED;
            ::AppendMenuW(hMenu, menuFlags, MENU_DEVICE_FIRST + static_cast<UINT>(i), m_DeviceNames[i].c_str());
        }
    }
    ::AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(hMenu, MF_STRING | (hasDevices && !writing ? 0 : MF_GRAYED), MENU_DEVICE_REOPEN, L"デバイスを開き直す");
    ::AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    ::AppendMenuW(hMenu, MF_STRING | (writing || hasDevices ? 0 : MF_GRAYED), MENU_TAPE_WRITE,
        writing ? L"テープへの書き込みを中止..." : L"ファイルをテープに書き込む...");

    const UINT command = ::TrackPopupMenu(hMenu, TPM_NONOTIFY | TPM_RETURNCMD | flags, pt.x, pt.y, 0, hwnd, nullptr);
    ::DestroyMenu(hMenu);

    if (command == MENU_TAPE_WRITE) {
        return ExecuteCommandById(COMMAND_TAPE_WRITE);
    }

    if (command == MENU_DEVICE_REOPEN) {
        return ExecuteCommandById(COMMAND_DEVICE_REOPEN);
    }

    int selected = m_SelectedDeviceIndex;
    if (command >= MENU_DEVICE_FIRST) {
        selected = static_cast<int>(command - MENU_DEVICE_FIRST);
    }

    if (selected == m_SelectedDeviceIndex)
        return true;

    m_SelectedDeviceIndex = selected;
    SaveSettings();
    if (!ReopenDevice()) {
        m_pApp->AddLog(L"デバイスのオープンに失敗しました", TVTest::LOG_TYPE_WARNING);
        return false;
    }

    UpdateStatus();
    return true;
}

void CTvtTape::ExecuteTransportAction(int action)
{
    // 書き込み中は停止(中止)だけを受け付ける
    if (m_TapeWriteJob.IsActive()) {
        if (action == TRANSPORT_STOP)
            ConfirmCancelTapeWrite();
        return;
    }

    if (!m_PipeDriver || IsDeckRecording())
        return;

    switch (action) {
    case TRANSPORT_POWER:
        if (!m_VcrDevice.IsOpen()) {
            m_VcrDevice.SetPreferredDeviceIndex(m_SelectedDeviceIndex);
            if (!m_VcrDevice.Open()) {
                m_pApp->AddLog(L"デバイスのオープンに失敗しました（電源制御用）", TVTest::LOG_TYPE_WARNING);
                break;
            }
        }

        if (m_VcrDevice.IsDevicePowerOn()) {
            TVTest::RecordStatusInfo recordStatus = {};
            if (m_pApp->GetRecordStatus(&recordStatus) && recordStatus.Status == TVTest::RECORD_STATUS_RECORDING) {
                if (!m_pApp->StopRecord()) {
                    m_pApp->AddLog(L"電源オフ前の録画停止に失敗しました", TVTest::LOG_TYPE_WARNING);
                }
            }
            m_VcrDevice.Stop();
            m_PipeControl.Purge();
            if (!m_VcrDevice.SetDevicePower(false)) {
                m_pApp->AddLog(L"デバイスの電源オフに失敗しました", TVTest::LOG_TYPE_WARNING);
            }
        } else {
            if (!m_VcrDevice.SetDevicePower(true)) {
                m_pApp->AddLog(L"デバイスの電源オンに失敗しました", TVTest::LOG_TYPE_WARNING);
            }
        }
        break;

    case TRANSPORT_REW:
        if (m_VcrDevice.GetTransportState() == CVcrDevice::TransportState::Rewind)
            m_VcrDevice.Play();
        else if (m_VcrDevice.GetTransportState() == CVcrDevice::TransportState::Stop)
            m_VcrDevice.Rewind();
        else
            m_VcrDevice.PlayFastestReverse();
        break;

    case TRANSPORT_PLAY_PAUSE:
        if (m_VcrDevice.GetTransportState() == CVcrDevice::TransportState::Play) {
            m_VcrDevice.Pause();
            m_PipeControl.SetPaused(true);
        } else {
            m_VcrDevice.Play();
            m_PipeControl.SetPaused(false);
        }
        break;

    case TRANSPORT_STOP:
        m_VcrDevice.Stop();
        m_PipeControl.Purge();
        break;

    case TRANSPORT_FF:
        if (m_VcrDevice.GetTransportState() == CVcrDevice::TransportState::FastForward)
            m_VcrDevice.Play();
        else if (m_VcrDevice.GetTransportState() == CVcrDevice::TransportState::Stop)
            m_VcrDevice.FastForward();
        else
            m_VcrDevice.PlayFastestForward();
        break;

    case TRANSPORT_RECORD:
        {
            TVTest::RecordStatusInfo recordStatus = {};
            if (!m_pApp->GetRecordStatus(&recordStatus))
                break;

            if (recordStatus.Status == TVTest::RECORD_STATUS_RECORDING) {
                m_VcrDevice.Stop();
                m_PipeControl.Purge();
                if (!m_pApp->StopRecord()) {
                    m_pApp->AddLog(L"録画停止に失敗しました", TVTest::LOG_TYPE_WARNING);
                }
            } else {
                if (!m_VcrDevice.IsOpen()) {
                    m_VcrDevice.SetPreferredDeviceIndex(m_SelectedDeviceIndex);
                    if (!m_VcrDevice.Open()) {
                        m_pApp->AddLog(L"録画用の VCR デバイスのオープンに失敗しました", TVTest::LOG_TYPE_WARNING);
                        break;
                    }
                }
                if (!m_VcrDevice.IsDevicePowerOn() && !m_VcrDevice.SetDevicePower(true)) {
                    m_pApp->AddLog(L"録画用の VCR デバイスの電源オンに失敗しました", TVTest::LOG_TYPE_WARNING);
                    break;
                }
                m_VcrDevice.Play();
                m_PipeControl.SetPaused(false);
                if (!m_pApp->StartRecord()) {
                    m_pApp->AddLog(L"録画開始に失敗しました", TVTest::LOG_TYPE_WARNING);
                }
            }
        }
        break;
    }

    UpdateStatus();
}

bool CTvtTape::IsRecording() const
{
    TVTest::RecordStatusInfo recordStatus = {};
    return m_pApp->GetRecordStatus(&recordStatus) && recordStatus.Status == TVTest::RECORD_STATUS_RECORDING;
}

bool CTvtTape::IsTransportEnabled(int action) const
{
    // 書き込み中は停止(中止)だけ
    if (m_TapeWriteJob.IsActive())
        return action == TRANSPORT_STOP && !m_TapeWriteJob.IsCanceled();

    if (!m_PipeDriver)
        return false;

    // 電源と録画は、デバイスを開いていなくても見つかっていれば使える
    if (action == TRANSPORT_POWER || action == TRANSPORT_RECORD)
        return m_VcrDevice.IsOpen() || !m_DeviceNames.empty();

    return m_VcrDevice.IsOpen() && m_VcrDevice.IsDevicePowerOn();
}

bool CTvtTape::IsPowered()
{
    if (m_TapeWriteJob.IsActive())
        return true;

    if (m_VcrDevice.IsOpen())
        m_VcrDevice.UpdateDevicePowerState();

    return m_VcrDevice.IsDevicePowerOn();
}

void CTvtTape::StartTapeWrite()
{
    if (m_TapeWriteDialog || m_TapeWriteJob.IsActive() || !m_pApp->IsPluginEnabled())
        return;

    const HWND hwndOwner = m_pApp->GetAppWindow();
    if (IsRecording() || IsDeckRecording()) {
        ::MessageBoxW(hwndOwner, L"録画を停止してから実行してください。", kPluginName, MB_OK | MB_ICONINFORMATION);
        return;
    }

    m_TapeWriteDialog = true;

    wchar_t path[1024] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwndOwner;
    ofn.lpstrFilter = L"MPEG-2 TS (*.ts;*.m2ts;*.mts)\0*.ts;*.m2ts;*.mts\0すべてのファイル\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = _countof(path);
    ofn.lpstrTitle = L"テープに書き込むファイル";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_EXPLORER;

    bool accepted = ::GetOpenFileNameW(&ofn) != FALSE;
    if (accepted) {
        const std::wstring message = std::wstring(L"テープの現在位置から上書き録画します。よろしいですか?\n\n") + path;
        accepted = ::MessageBoxW(hwndOwner, message.c_str(), kPluginName,
            MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) == IDOK;
    }

    m_TapeWriteDialog = false;
    // ダイアログを出している間に状態が変わっていないか確かめる
    if (!accepted || !m_pApp->IsPluginEnabled() || IsRecording() || IsDeckRecording())
        return;

    // デッキのフィルタを取り込み用のグラフから外す
    m_VcrDevice.Close();
    m_PipeControl.Purge();
    m_PipeControl.SetPaused(false);
    UpdatePreviewWindow();

    // 書き込む内容を TVTest でも再生する
    m_PipeMonitor.Start(&m_PipeControl);
    const auto monitor = [this](const uint8_t *pData, size_t size) { m_PipeMonitor.Push(pData, size); };
    if (!m_TapeWriteJob.Begin(m_SelectedDeviceIndex, path, monitor)) {
        m_PipeMonitor.Stop();
        m_pApp->AddLog(L"テープへの書き込みを開始できません", TVTest::LOG_TYPE_ERROR);
        OpenDevice();
    } else {
        m_pApp->AddLog((std::wstring(L"テープへの書き込みを開始します: ") + path).c_str());
    }
    UpdateStatus();
}

void CTvtTape::ConfirmCancelTapeWrite()
{
    if (m_TapeWriteDialog)
        return;

    m_TapeWriteDialog = true;
    const bool cancel = ::MessageBoxW(m_pApp->GetAppWindow(), L"テープへの書き込みを中止しますか?", kPluginName,
        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
    m_TapeWriteDialog = false;

    // ダイアログを出している間に終わっていれば何もしない
    if (cancel && m_TapeWriteJob.IsActive()) {
        m_TapeWriteJob.Cancel();
        UpdateStatus();
    }
}

void CTvtTape::StopTapeWrite()
{
    if (!m_TapeWriteJob.IsActive())
        return;

    m_TapeWriteJob.Cancel();
    m_TapeWriteJob.Finish();
    m_PipeMonitor.Stop();
    m_PipeControl.Purge();
    m_pApp->AddLog(L"テープへの書き込みを中止しました", TVTest::LOG_TYPE_WARNING);
}

void CTvtTape::PollTapeWrite()
{
    if (!m_TapeWriteJob.IsDone()) {
        UpdateTapeWriteStatus();
        return;
    }

    const bool canceled = m_TapeWriteJob.IsCanceled();
    const std::wstring error = m_TapeWriteJob.Finish();
    m_PipeMonitor.Stop();
    m_PipeControl.Purge();

    if (m_PipeDriver && !OpenDevice())
        m_pApp->AddLog(L"デバイスのオープンに失敗しました", TVTest::LOG_TYPE_WARNING);
    UpdateStatus();

    if (!error.empty()) {
        const std::wstring message = L"テープへの書き込みに失敗しました: " + error;
        m_pApp->AddLog(message.c_str(), TVTest::LOG_TYPE_ERROR);
        ::MessageBoxW(m_pApp->GetAppWindow(), message.c_str(), kPluginName, MB_OK | MB_ICONERROR);
    } else if (m_TapeWriteJob.IsDeckStopped()) {
        wchar_t message[160] = {};
        swprintf_s(message, L"デッキが録画を停止したため、書き込みを %d%% で終了しました(テープの終端など)。",
            m_TapeWriteJob.GetPercent());
        m_pApp->AddLog(message, TVTest::LOG_TYPE_WARNING);
        ::MessageBoxW(m_pApp->GetAppWindow(), message, kPluginName, MB_OK | MB_ICONWARNING);
    } else if (canceled) {
        m_pApp->AddLog(L"テープへの書き込みを中止しました", TVTest::LOG_TYPE_WARNING);
    } else {
        m_pApp->AddLog(L"テープへの書き込みが終わりました");
    }
}

void CTvtTape::UpdateTapeWriteStatus()
{
    if (m_TapeWriteJob.IsCanceled()) {
        m_StateText = L"中止中...";
    } else if (!m_TapeWriteJob.IsWriting()) {
        m_StateText = L"書込準備中...";
    } else {
        wchar_t text[32] = {};
        swprintf_s(text, L"書込中 %d%%", m_TapeWriteJob.GetPercent());
        m_StateText = text;
    }
    m_TimeCodeText = m_TapeWriteJob.GetTimeCodeText();
    RedrawStatusItems();
}

bool CTvtTape::OpenDevice()
{
    if (!m_PipeDriver)
        return false;

    // 録画中のデッキは、終わってからタイマーで開く
    m_DeckBusy = IsDeckRecording();
    if (m_DeckBusy)
        return true;

    m_VcrDevice.SetPreferredDeviceIndex(m_SelectedDeviceIndex);
    return m_VcrDevice.Open();
}

void CTvtTape::UpdateDriverType()
{
    wchar_t path[MAX_PATH] = {};
    m_pApp->GetDriverName(path, MAX_PATH);
    const wchar_t *pName = wcsrchr(path, L'\\');
    m_PipeDriver = _wcsicmp(pName ? pName + 1 : path, L"BonDriver_Pipe.dll") == 0;
}

bool CTvtTape::IsDeckRecording() const
{
    const HANDLE hMutex = ::OpenMutexW(SYNCHRONIZE, FALSE, DECK_RECORDING_MUTEX_NAME);
    if (!hMutex)
        return false;
    ::CloseHandle(hMutex);
    return true;
}

bool CTvtTape::OnDriverChange()
{
    UpdateDriverType();
    if (!m_pApp->IsPluginEnabled())
        return true;

    // 書き込み中はデバイスを作業スレッドが使っている。終了時に開くかどうかを判断する
    if (!m_TapeWriteJob.IsActive()) {
        if (m_PipeDriver) {
            if (!OpenDevice())
                m_pApp->AddLog(L"デバイスのオープンに失敗しました", TVTest::LOG_TYPE_WARNING);
        } else {
            m_VcrDevice.Close();
        }
    }
    UpdateStatus();
    return true;
}

bool CTvtTape::ReopenDevice()
{
    m_VcrDevice.Close();
    // BonDriver_Pipe 以外ではデッキを開かない(開くのは BonDriver を切り替えたとき)
    if (!m_PipeDriver) {
        UpdateStatus();
        return true;
    }
    if (!OpenDevice())
        return false;

    UpdateStatus();
    return true;
}

bool CTvtTape::DrawTransportIcon(HDC hdc, const RECT &rect, int iconIndex, COLORREF color) const
{
    if (!m_ButtonIcons.IsCreated() || m_ButtonIconSize <= 0 || iconIndex < 0 || iconIndex >= kBitmapIconCount)
        return false;

    return DrawUtil::DrawMonoColorDIB(
        hdc,
        rect.left + 2,
        rect.top + ((rect.bottom - rect.top) - m_ButtonIconSize) / 2,
        m_ButtonIcons.GetHandle(),
        iconIndex * m_ButtonIconSize,
        0,
        m_ButtonIconSize,
        m_ButtonIconSize,
        color);
}

int CTvtTape::GetButtonWidth() const
{
    return m_ButtonIconSize > 0 ? m_ButtonIconSize + 2 : kButtonWidthFallback;
}

TVTest::CTVTestPlugin *CreatePluginClass()
{
    return new CTvtTape();
}
