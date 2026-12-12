#pragma once

#include <Windows.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

// テープへ送り出すTSの入力。Read/Skip/Rewind は送り出しのスレッドからだけ呼ぶ。
class CTsInput
{
public:
    virtual ~CTsInput() = default;

    // read が 0 なら終端。false は失敗または中断
    virtual bool Read(uint8_t *pBuffer, DWORD size, DWORD *pRead) = 0;
    virtual void Skip(size_t size) = 0;
    // 先頭に戻る。keep が false なら、この後は先頭に戻らない
    virtual void Rewind(bool keep) = 0;
    // 録画開始を待つ間、読み込み位置がここに達したら先頭に戻る
    virtual LONGLONG GetPrerollLimit() const = 0;
    virtual double GetProgress() const = 0;  // 0.0～1.0
    // Read の待ちを解除する(別のスレッドから呼ぶ)
    virtual void Abort() {}
};

class CFileTsInput : public CTsInput
{
public:
    CFileTsInput();
    ~CFileTsInput() override;

    bool Open(const wchar_t *path);

    bool Read(uint8_t *pBuffer, DWORD size, DWORD *pRead) override;
    void Skip(size_t size) override;
    void Rewind(bool keep) override;
    LONGLONG GetPrerollLimit() const override;
    double GetProgress() const override;

private:
    HANDLE m_hFile;
    LONGLONG m_FileSize;
    std::atomic<LONGLONG> m_ReadBytes;
    bool m_Keep;  // 録画開始を待つ間の読み込み(進み具合に数えない)
};

// 放送中のTSを受け取る入力。
// 録画開始を待つ間(Rewind(false) まで)は受け取った全データを残し、先頭から送り直せるようにする。
// その後は、待った時間だけ遅れて送り出すことになる。
class CLiveTsInput : public CTsInput
{
public:
    CLiveTsInput();

    bool Push(const uint8_t *pData, size_t size);  // ためすぎた場合は false
    void Finish();                                 // これ以上は Push しない
    ULONGLONG GetReadCount() const { return m_ReadCount; }  // 読み出しが進んでいるかの確認用

    bool Read(uint8_t *pBuffer, DWORD size, DWORD *pRead) override;
    void Skip(size_t size) override;
    void Rewind(bool keep) override;
    LONGLONG GetPrerollLimit() const override;
    double GetProgress() const override { return 0.0; }
    void Abort() override;

private:
    void Consume(uint8_t *pBuffer, size_t size);  // m_Mutex を確保して呼ぶ

    mutable std::mutex m_Mutex;
    std::condition_variable m_Cond;
    std::deque<std::vector<uint8_t>> m_Blocks;
    size_t m_Block;       // 読み込み中のブロック
    size_t m_Offset;      // その中の位置
    size_t m_Unread;      // 未読のバイト数
    size_t m_Total;       // m_Blocks の合計バイト数
    bool m_Keep;
    bool m_Finished;
    bool m_Abort;
    std::atomic<ULONGLONG> m_ReadCount;
};
