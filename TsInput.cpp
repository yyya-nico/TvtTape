#include "TsInput.h"

#include <algorithm>
#include <cstring>

namespace {

constexpr LONGLONG PREROLL_BYTES = 32 * 1024 * 1024;  // ファイルで、録画開始前に繰り返し送る範囲
constexpr size_t MAX_LIVE_BYTES = 512 * 1024 * 1024;
constexpr size_t LIVE_READ_BYTES = 64 * 1024;  // ここまでたまるのを待って読み出す

} // namespace

CFileTsInput::CFileTsInput()
    : m_hFile(INVALID_HANDLE_VALUE)
    , m_FileSize(0)
    , m_ReadBytes(0)
    , m_Keep(false)
{
}

CFileTsInput::~CFileTsInput()
{
    if (m_hFile != INVALID_HANDLE_VALUE)
        ::CloseHandle(m_hFile);
}

bool CFileTsInput::Open(const wchar_t *path)
{
    m_hFile = ::CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (m_hFile == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size = {};
    ::GetFileSizeEx(m_hFile, &size);
    m_FileSize = size.QuadPart;
    return true;
}

bool CFileTsInput::Read(uint8_t *pBuffer, DWORD size, DWORD *pRead)
{
    *pRead = 0;
    if (!::ReadFile(m_hFile, pBuffer, size, pRead, nullptr))
        return false;
    if (!m_Keep)
        m_ReadBytes += *pRead;
    return true;
}

void CFileTsInput::Skip(size_t size)
{
    LARGE_INTEGER distance;
    distance.QuadPart = static_cast<LONGLONG>(size);
    ::SetFilePointerEx(m_hFile, distance, nullptr, FILE_CURRENT);
    if (!m_Keep)
        m_ReadBytes += size;
}

void CFileTsInput::Rewind(bool keep)
{
    LARGE_INTEGER top = {};
    ::SetFilePointerEx(m_hFile, top, nullptr, FILE_BEGIN);
    m_Keep = keep;
    m_ReadBytes = 0;
}

LONGLONG CFileTsInput::GetPrerollLimit() const
{
    return (std::min)(PREROLL_BYTES, m_FileSize);
}

double CFileTsInput::GetProgress() const
{
    return m_FileSize > 0 ? static_cast<double>(m_ReadBytes.load()) / m_FileSize : 0.0;
}

CLiveTsInput::CLiveTsInput()
    : m_Block(0)
    , m_Offset(0)
    , m_Unread(0)
    , m_Total(0)
    , m_Keep(true)
    , m_Finished(false)
    , m_Abort(false)
    , m_ReadCount(0)
{
}

bool CLiveTsInput::Push(const uint8_t *pData, size_t size)
{
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Total + size > MAX_LIVE_BYTES)
            return false;
        m_Blocks.emplace_back(pData, pData + size);
        m_Unread += size;
        m_Total += size;
    }
    m_Cond.notify_one();
    return true;
}

void CLiveTsInput::Finish()
{
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Finished = true;
    }
    m_Cond.notify_one();
}

void CLiveTsInput::Abort()
{
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Abort = true;
    }
    m_Cond.notify_one();
}

bool CLiveTsInput::Read(uint8_t *pBuffer, DWORD size, DWORD *pRead)
{
    std::unique_lock<std::mutex> lock(m_Mutex);
    m_Cond.wait(lock, [this] { return m_Abort || m_Finished || m_Unread >= LIVE_READ_BYTES; });
    *pRead = 0;
    if (m_Abort)
        return false;
    const size_t length = (std::min)(static_cast<size_t>(size), m_Unread);
    Consume(pBuffer, length);
    *pRead = static_cast<DWORD>(length);
    return true;
}

void CLiveTsInput::Skip(size_t size)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    Consume(nullptr, (std::min)(size, m_Unread));
}

void CLiveTsInput::Consume(uint8_t *pBuffer, size_t size)
{
    m_Unread -= size;
    m_ReadCount += size;
    while (size > 0) {
        const std::vector<uint8_t> &block = m_Blocks[m_Block];
        const size_t length = (std::min)(size, block.size() - m_Offset);
        if (pBuffer) {
            std::memcpy(pBuffer, block.data() + m_Offset, length);
            pBuffer += length;
        }
        size -= length;
        m_Offset += length;
        if (m_Offset == block.size()) {
            m_Offset = 0;
            if (m_Keep) {
                ++m_Block;
            } else {
                m_Total -= block.size();
                m_Blocks.pop_front();
            }
        }
    }
}

void CLiveTsInput::Rewind(bool keep)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Block = 0;
    m_Offset = 0;
    m_Unread = m_Total;
    m_Keep = keep;
}

LONGLONG CLiveTsInput::GetPrerollLimit() const
{
    // 受信中は届いた順に送り続ける。録画開始前に受信が終わった場合は、受け取った分を繰り返す
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_Finished ? static_cast<LONGLONG>(m_Total) : LLONG_MAX;
}
