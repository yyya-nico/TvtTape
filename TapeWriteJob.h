#pragma once

#include <Windows.h>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "TsInput.h"

// CTapeWriter を作業スレッドで動かす。COM オブジェクトはすべて作業スレッド内で扱う。
// 呼び出し側は、デバイスを閉じてから Begin すること。
class CTapeWriteJob
{
public:
    CTapeWriteJob();
    ~CTapeWriteJob();

    // monitor はデッキへ送った本編のTSを受け取る(送り出しのスレッドから呼ぶ)
    bool Begin(int deviceIndex, const std::wstring &path,
        std::function<void(const uint8_t *, size_t)> monitor = {});
    bool Begin(int deviceIndex, std::shared_ptr<CTsInput> input);
    // デッキを開いて接続し終えるまで待つ。失敗したら false(内容は Finish で得る)
    bool WaitReady();
    void Cancel();               // 中止を指示する(終了は待たない)
    std::wstring Finish();       // 終了を待つ。戻り値はエラー内容(成功・中止なら空)

    bool IsActive() const { return m_Thread.joinable(); }  // Finish するまで true
    bool IsDone() const { return m_Done; }
    bool IsWriting() const { return m_Writing; }           // 録画開始を待ち終えた
    bool IsCanceled() const;
    bool IsDeckStopped() const { return m_DeckStopped; }  // デッキが先に録画をやめた
    int GetPercent() const { return m_Percent; }
    std::wstring GetTimeCodeText() const;

private:
    bool Launch(int deviceIndex, const std::wstring &path);
    void Run(int deviceIndex, const std::wstring &path);

    std::thread m_Thread;
    HANDLE m_hCancel;
    HANDLE m_hReady;
    std::atomic<bool> m_Opened;
    std::shared_ptr<CTsInput> m_Input;  // 指定がなければファイルを読む
    std::atomic<bool> m_Done;
    std::atomic<bool> m_Writing;
    std::atomic<bool> m_DeckStopped;
    std::atomic<int> m_Percent;
    std::wstring m_Error;        // Finish で join した後に読む
    std::function<void(const uint8_t *, size_t)> m_Monitor;
    mutable std::mutex m_TimeCodeMutex;
    std::wstring m_TimeCodeText;
};
