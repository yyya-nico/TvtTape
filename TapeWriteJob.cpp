#include "TapeWriteJob.h"

#include "TapeWriter.h"
#include "VcrDevice.h"

CTapeWriteJob::CTapeWriteJob()
    : m_hCancel(::CreateEventW(nullptr, TRUE, FALSE, nullptr))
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
}

bool CTapeWriteJob::Begin(int deviceIndex, const std::wstring &path)
{
    if (IsActive() || !m_hCancel)
        return false;

    ::ResetEvent(m_hCancel);
    m_Done = false;
    m_Writing = false;
    m_DeckStopped = false;
    m_Percent = 0;
    m_Error.clear();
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
            CTapeWriter writer;
            if (!writer.Open(pSink, path.c_str()) || (!IsCanceled() && !writer.Start(m_hCancel))) {
                m_Error = writer.GetError();
            } else if (!IsCanceled()) {
                m_Writing = true;
                for (int i = 1; !writer.IsFinished() && ::WaitForSingleObject(m_hCancel, 200) == WAIT_TIMEOUT; ++i) {
                    m_Percent = static_cast<int>(writer.GetProgress() * 100.0);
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
}
