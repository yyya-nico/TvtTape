#pragma once

#include <Windows.h>
#include <dshow.h>
#include <functional>
#include <memory>
#include <string>

#include "TsInput.h"

class CTsFileSourceFilter;

// TSファイルや放送中のTSをD-VHSのテープへ書き込む。
// 「入力の読み込み+192バイト化」のソースフィルタをデッキの入力ピンにつなぎ、流し始めてからデッキに録画を指示する。
// 呼び出し側は、デッキのフィルタを他のグラフから外してから Open すること。
class CTapeWriter
{
public:
    CTapeWriter();
    ~CTapeWriter();

    // グラフを組んで接続する。テープは動かさない。
    // pSink が IAMExtTransport を持たない場合、Start/Stop はデッキ操作をしない。
    bool Open(IBaseFilter *pSink, const wchar_t *path);
    bool Open(IBaseFilter *pSink, std::shared_ptr<CTsInput> input);

    // Open で決まったバッファの条件(調査用)
    std::wstring DescribeConnection() const;

    // 送り出しを始めてからデッキに録画を指示する。録画開始を待つので13秒ほどかかる。
    // hCancel がシグナル状態になると待つのをやめて false を返す(エラーは設定しない)。
    // onWait は録画開始を待つ間、繰り返し呼ぶ。
    bool Start(HANDLE hCancel = nullptr, const std::function<void()> &onWait = {});

    // デッキへ送った本編を188バイトのTSで受け取る。Open の後、Start の前に設定する。
    // 送り出しのスレッドから呼ぶので、待たせないこと。
    void SetMonitor(std::function<void(const uint8_t *, size_t)> monitor);

    // 録画中のデッキが、テープの終端や本体の操作で録画をやめたら true。1秒ほどの間隔で呼ぶこと。
    // true の後の Close は、デッキを操作しない(終端での自動巻き戻しを止めないため)。
    bool PollDeckStopped();

    // 送り出しとデッキを止めて、グラフを破棄する。
    void Close();

    bool IsFinished() const;  // 全データを渡し終えた(失敗した場合も true)
    double GetProgress() const;  // 0.0～1.0
    std::wstring GetError() const;

private:
    bool Fail(const wchar_t *message, HRESULT hr);
    bool SetTransportMode(long mode);
    void PowerOn();

    IGraphBuilder *m_pGraphBuilder;
    IMediaControl *m_pMediaControl;
    IAMExtTransport *m_pTransport;
    IBaseFilter *m_pSink;
    CTsFileSourceFilter *m_pSource;
    bool m_Recording;
    int m_NotRecordingCount;
    std::wstring m_Error;
};
