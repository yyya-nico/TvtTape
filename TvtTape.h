#pragma once

#include <Windows.h>
#include <string>
#include <vector>

#include "DrawUtil.h"
#include "StatusView.h"
#include "VideoDecoder.h"

#define TVTEST_PLUGIN_VERSION TVTEST_PLUGIN_VERSION_(0,0,14)
#include "TVTestPlugin.h"

#include "PipeControl.h"
#include "PipeMonitor.h"
#include "TapeWriteJob.h"
#include "VcrDevice.h"

class CTvtTape : public TVTest::CTVTestPlugin, public TVTest::CTVTestEventHandler, private CVideoDecoder::CFrameCapture
{
public:
    CTvtTape();
    ~CTvtTape() override;

    bool GetPluginInfo(TVTest::PluginInfo *pInfo) override;
    bool Initialize() override;
    bool Finalize() override;
    bool OnPluginEnable(bool fEnable) override;
    bool OnDriverChange() override;
    bool OnCommand(int ID) override;
    bool OnStatusItemDraw(TVTest::StatusItemDrawInfo *pInfo) override;
    bool OnStatusItemMouseEvent(TVTest::StatusItemMouseEventInfo *pInfo) override;
    bool OnStatusItemNotify(TVTest::StatusItemEventInfo *pInfo) override;

    bool ShowDeviceMenuAt(const POINT &pt, UINT flags, HWND hwnd);
    void ExecuteTransportAction(int action);
    bool ExecuteCommandById(int commandId, const POINT *pt = nullptr, UINT flags = 0);

    TVTest::CTVTestApp *GetApp() const { return m_pApp; }
    const std::wstring &GetStateText() const { return m_StateText; }
    const std::wstring &GetDeviceText() const { return m_DeviceText; }
    const std::wstring &GetTimeCodeText() const { return m_TimeCodeText; }
    bool IsPowered();
    bool IsPlaying() const { return m_VcrDevice.GetTransportState() == CVcrDevice::TransportState::Play; }
    bool IsRecording() const;
    bool IsTransportEnabled(int action) const;
    bool DrawTransportIcon(HDC hdc, const RECT &rect, int iconIndex, COLORREF color) const;

private:
    enum {
        STATUS_ITEM_TRANSPORT_ROW = 1,
    };

    enum {
        MENU_DEVICE_REOPEN = 1,
        MENU_TAPE_WRITE = 2,
        MENU_DEVICE_FIRST = 100,
    };

    static LRESULT CALLBACK EventCallback(UINT Event, LPARAM lParam1, LPARAM lParam2, void *pClientData);
    static void CALLBACK TimerProc(HWND, UINT, UINT_PTR idEvent, DWORD);
    static LRESULT CALLBACK VideoStreamCallback(DWORD Format, const void *pData, SIZE_T Size, void *pClientData);

    void LoadSettings();
    void SaveSettings() const;
    std::wstring GetIniPath() const;
    std::wstring ResolveUiFilePath(const std::wstring &fileName) const;
    void InitializeStatusView();
    void LoadButtonBitmap();
    void AdjustStatusLayout();
    void RegisterCommands();

    void RegisterStatusItems();
    void SetStatusItemsVisible(bool visible);
    void RedrawStatusItems();
    void UpdateStatus();
    void HandlePreviewTransportTransition(CVcrDevice::TransportState previousState, CVcrDevice::TransportState currentState);
    void UpdatePreviewWindow();
    void EnsurePreviewWindow();
    void DestroyPreviewWindow();
    bool EnsurePreviewDecoder();
    bool ShouldShowPreviewWindow() const;
    void UpdatePreviewWindowPosition();
    HWND FindPreviewContainer() const;
    static LRESULT CALLBACK PreviewContainerProc(HWND hwnd, UINT message, WPARAM wParam,
        LPARAM lParam, UINT_PTR subclassId, DWORD_PTR data);
    void HandlePreviewTsData(const BYTE *pData, size_t dataSize);
    void ResetPreviewStreamState();
    void ClearPreviewFrame();
    bool ParsePatPacket(const BYTE *pPayload, size_t payloadSize);
    bool ParsePmtPacket(const BYTE *pPayload, size_t payloadSize);
    void FeedPreviewVideoPacket(const BYTE *pPayload, size_t payloadSize, bool payloadUnitStart);
    void MonitorRecordingBitrate();
    bool ReopenDevice();
    bool OpenDevice();
    void UpdateDriverType();
    bool IsDeckRecording() const;  // Write_Dvhs.dll がデッキを使っている
    void StartTapeWrite();
    void ConfirmCancelTapeWrite();
    void StopTapeWrite();
    void PollTapeWrite();
    void UpdateTapeWriteStatus();
    int GetButtonWidth() const;
    static LRESULT CALLBACK PreviewWindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

    bool OnFrame(const CVideoDecoder::FrameInfo &frame) override;

    CVcrDevice m_VcrDevice;
    CPipeMonitor m_PipeMonitor;  // m_TapeWriteJob より後に壊す
    CTapeWriteJob m_TapeWriteJob;
    bool m_TapeWriteDialog;
    bool m_PipeDriver;  // 現在の BonDriver が BonDriver_Pipe。それ以外ではデッキを開かない
    bool m_DeckBusy;    // デッキが録画中で開けなかった。録画が終わったら開く
    CPipeControl m_PipeControl;
    CStatusView m_StatusView;
    DrawUtil::CBitmap m_ButtonIcons;
    UINT_PTR m_TimerID;
    UINT m_PollIntervalMs;
    int m_ButtonIconSize;
    bool m_StatusViewInitialized;

    int m_SelectedDeviceIndex;
    std::wstring m_IniPath;
    std::vector<std::wstring> m_DeviceNames;

    std::wstring m_StateText;
    std::wstring m_DeviceText;
    std::wstring m_TimeCodeText;
    std::wstring m_ButtonBitmapPath;

    ULONGLONG m_ZeroBitrateStartTick;
    bool m_RecordStopTriggered;
    HWND m_hwndPreview;
    CVideoDecoder m_PreviewDecoder;
    bool m_PreviewDecoderInitialized;
    bool m_PreviewDecoderErrorLogged;
    volatile LONG m_PreviewFrameReady;
    bool m_PreviewHoldUntilMainVideoPlayback;
    CVcrDevice::TransportState m_LastTransportState;
    volatile LONG m_MainVideoStreamArrived;
    WORD m_PreviewPmtPid;
    WORD m_PreviewVideoPid;
    std::vector<BYTE> m_PreviewFrameBuffer;
    int m_PreviewFrameWidth;
    int m_PreviewFrameHeight;
    int m_PreviewFrameAspectX;
    int m_PreviewFrameAspectY;
    int m_PreviewFrameRowBytes;
    CRITICAL_SECTION m_PreviewLock;
};
