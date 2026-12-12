#pragma once

#include <Windows.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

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
    void Run(int deviceIndex, const std::wstring &path);

    std::thread m_Thread;
    HANDLE m_hCancel;
    std::atomic<bool> m_Done;
    std::atomic<bool> m_Writing;
    std::atomic<bool> m_DeckStopped;
    std::atomic<int> m_Percent;
    std::wstring m_Error;        // Finish で join した後に読む
    std::function<void(const uint8_t *, size_t)> m_Monitor;
    mutable std::mutex m_TimeCodeMutex;
    std::wstring m_TimeCodeText;
};
