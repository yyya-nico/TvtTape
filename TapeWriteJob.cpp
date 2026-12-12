#include "TapeWriteJob.h"

#include "TapeWriter.h"
#include "VcrDevice.h"

CTapeWriteJob::CTapeWriteJob()
    : m_hCancel(::CreateEventW(nullptr, TRUE, FALSE, nullptr))
    , m_hReady(::CreateEventW(nullptr, TRUE, FALSE, nullptr))
    , m_Opened(false)
    , m_Done(false)
    , m_Writing(false)
    , m_DeckStopped(false)
    , m_Percent(0)
{
}

CTapeWriteJob::~CTapeWriteJob()
{
    Cancel();
    Finish();
    if (m_hCancel)
        ::CloseHandle(m_hCancel);
    if (m_hReady)
        ::CloseHandle(m_hReady);
}

std::wstring CTapeWriteJob::GetTimeCodeText() const
{
    std::lock_guard<std::mutex> lock(m_TimeCodeMutex);
    return m_TimeCodeText;
}

bool CTapeWriteJob::Begin(int deviceIndex, const std::wstring &path,
    std::function<void(const uint8_t *, size_t)> monitor)
{
    if (IsActive())
        return false;

    m_Input.reset();
    m_Monitor = std::move(monitor);
    return Launch(deviceIndex, path);
}

bool CTapeWriteJob::Begin(int deviceIndex, std::shared_ptr<CTsInput> input)
{
    if (IsActive())
        return false;

    m_Input = std::move(input);
    m_Monitor = {};
    return Launch(deviceIndex, L"");
}

bool CTapeWriteJob::WaitReady()
{
    ::WaitForSingleObject(m_hReady, INFINITE);
    return m_Opened;
}

bool CTapeWriteJob::Launch(int deviceIndex, const std::wstring &path)
{
    if (!m_hCancel || !m_hReady)
        return false;

    ::ResetEvent(m_hCancel);
    ::ResetEvent(m_hReady);
    m_Opened = false;
    m_Done = false;
    m_Writing = false;
    m_DeckStopped = false;
    m_Percent = 0;
    m_Error.clear();
    m_TimeCodeText = L"--:--:--";
    m_Thread = std::thread(&CTapeWriteJob::Run, this, deviceIndex, path);
    return true;
}

void CTapeWriteJob::Cancel()
{
    if (m_hCancel)
        ::SetEvent(m_hCancel);
}

std::wstring CTapeWriteJob::Finish()
{
    if (m_Thread.joinable())
        m_Thread.join();
    return m_Error;
}

bool CTapeWriteJob::IsCanceled() const
{
    return ::WaitForSingleObject(m_hCancel, 0) == WAIT_OBJECT_0;
}

void CTapeWriteJob::Run(int deviceIndex, const std::wstring &path)
{
    {
        // device が COM の初期化を受け持つので、writer より先に作り後で壊す
        CVcrDevice device;
        device.SetPreferredDeviceIndex(deviceIndex);
        IBaseFilter *pSink = device.CreateSourceFilter();
        if (!pSink) {
            m_Error = L"デバイスを開けません";
        } else {
            const auto updateTimeCode = [this, pSink] {
                long hour = 0, minute = 0, second = 0, frame = 0;
                bool isNegative = false;
                wchar_t text[32] = L"--:--:--";
                if (CVcrDevice::ReadTimeCode(pSink, &hour, &minute, &second, &frame, &isNegative))
                    swprintf_s(text, L"%s%02ld:%02ld:%02ld", isNegative ? L"-" : L"", hour, minute, second);
                std::lock_guard<std::mutex> lock(m_TimeCodeMutex);
                m_TimeCodeText = text;
            };
            updateTimeCode();

            CTapeWriter writer;
            bool ready = m_Input ? writer.Open(pSink, std::move(m_Input)) : writer.Open(pSink, path.c_str());
            m_Opened = ready;
            if (!ready)
                m_Error = writer.GetError();
            ::SetEvent(m_hReady);
            if (ready && !IsCanceled()) {
                writer.SetMonitor(m_Monitor);
                ready = writer.Start(m_hCancel, updateTimeCode);
            }
            if (!ready) {
                m_Error = writer.GetError();
            } else if (!IsCanceled()) {
                m_Writing = true;
                for (int i = 1; !writer.IsFinished() && ::WaitForSingleObject(m_hCancel, 200) == WAIT_TIMEOUT; ++i) {
                    m_Percent = static_cast<int>(writer.GetProgress() * 100.0);
                    if (i % 2 == 0)
                        updateTimeCode();
                    if (i % 5 == 0 && writer.PollDeckStopped()) {
                        m_DeckStopped = true;
                        break;
                    }
                }
                if (!IsCanceled() && !m_DeckStopped)
                    m_Error = writer.GetError();
            }
            writer.Close();
            pSink->Release();
        }
    }
    m_Done = true;
    ::SetEvent(m_hReady);  // デバイスを開けなかった場合
}
