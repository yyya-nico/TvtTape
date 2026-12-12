#include "PipeMonitor.h"

#include "PipeControl.h"

namespace {

constexpr size_t MAX_QUEUE_CHUNKS = 64;  // 1個約48KB

}

CPipeMonitor::CPipeMonitor()
    : m_pPipe(nullptr)
    , m_Stop(false)
    , m_hStopped(::CreateEventW(nullptr, TRUE, FALSE, nullptr))
{
}

CPipeMonitor::~CPipeMonitor()
{
    Stop();
    if (m_hStopped)
        ::CloseHandle(m_hStopped);
}

void CPipeMonitor::Start(CPipeControl *pPipe)
{
    Stop();
    m_pPipe = pPipe;
    m_Stop = false;
    ::ResetEvent(m_hStopped);
    m_Thread = std::thread(&CPipeMonitor::Run, this);
}

void CPipeMonitor::Push(const BYTE *pData, size_t size)
{
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Queue.size() >= MAX_QUEUE_CHUNKS)
            m_Queue.pop_front();
        m_Queue.emplace_back(pData, pData + size);
    }
    m_Cond.notify_one();
}

void CPipeMonitor::Stop()
{
    if (!m_Thread.joinable())
        return;

    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Stop = true;
        m_Queue.clear();
    }
    m_Cond.notify_one();
    // 送信で待たされていたら打ち切る
    do {
        ::CancelSynchronousIo(m_Thread.native_handle());
    } while (::WaitForSingleObject(m_hStopped, 100) == WAIT_TIMEOUT);
    m_Thread.join();
}

void CPipeMonitor::Run()
{
    for (;;) {
        std::vector<BYTE> chunk;
        {
            std::unique_lock<std::mutex> lock(m_Mutex);
            m_Cond.wait(lock, [this] { return m_Stop || !m_Queue.empty(); });
            if (m_Stop)
                break;
            chunk = std::move(m_Queue.front());
            m_Queue.pop_front();
        }
        m_pPipe->SendTsData(chunk.data(), chunk.size());  // 受け手がいなければ捨てる
    }
    ::SetEvent(m_hStopped);
}
