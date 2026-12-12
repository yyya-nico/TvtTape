#pragma once

#include <Windows.h>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

class CPipeControl;

// 書き込み中の映像を BonDriver_Pipe へ流す。
// パイプへの送信は相手が詰まると待たされるので、別スレッドにして、間に合わない分は捨てる。
class CPipeMonitor
{
public:
    CPipeMonitor();
    ~CPipeMonitor();

    void Start(CPipeControl *pPipe);
    void Push(const BYTE *pData, size_t size);  // 待たされない
    void Stop();

private:
    void Run();

    CPipeControl *m_pPipe;
    std::thread m_Thread;
    std::mutex m_Mutex;
    std::condition_variable m_Cond;
    std::deque<std::vector<BYTE>> m_Queue;
    bool m_Stop;
    HANDLE m_hStopped;  // スレッドが終わったらシグナル状態
};
