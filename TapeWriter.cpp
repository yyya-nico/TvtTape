#include "TapeWriter.h"
#include "SourcePacketizer.h"

#include <xprtdefs.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <thread>
#include <vector>

#pragma comment(lib, "strmiids.lib")

namespace {

// MEDIASUBTYPE_MPEG2_TRANSPORT_STRIDE
const GUID SUBTYPE_TRANSPORT_STRIDE =
    {0x138AA9A4, 0x1EE2, 0x4C5B, {0x98, 0x8E, 0x19, 0xAB, 0xFD, 0xBC, 0x8A, 0x11}};
// ストライド情報のフォーマット型(デッキの入力ピンが示すもの)
const GUID FORMAT_TRANSPORT_STRIDE =
    {0x97E218B1, 0x1E5A, 0x498E, {0xA9, 0x54, 0xF9, 0x62, 0xCF, 0xD9, 0x8C, 0xDE}};

constexpr long PACKETS_PER_SAMPLE = 256;
constexpr long SAMPLE_SIZE = PACKETS_PER_SAMPLE * CSourcePacketizer::SOURCE_PACKET_SIZE;
constexpr long SAMPLE_COUNT = 32;
constexpr DWORD READ_SIZE = 188 * 4096;
// デッキは映像が届いている状態で録画を指示しないと、別の入力(アナログなど)を録ることがある
constexpr DWORD SIGNAL_WAIT_MS = 3000;  // 送り出しを始めてから録画を指示するまで
constexpr DWORD RECORD_WAIT_MS = 10000;  // 録画を指示してから、ファイルを先頭から送り直すまで
constexpr LONGLONG PREROLL_BYTES = 32 * 1024 * 1024;  // 録画開始前に繰り返し送る範囲
constexpr DWORD DRAIN_TIMEOUT_MS = 30000;
constexpr wchar_t OUTPUT_PIN_NAME[] = L"Output";

void FreeMediaTypeData(AM_MEDIA_TYPE &mt)
{
    CoTaskMemFree(mt.pbFormat);
    mt.pbFormat = nullptr;
    mt.cbFormat = 0;
    if (mt.pUnk) {
        mt.pUnk->Release();
        mt.pUnk = nullptr;
    }
}

bool CopyMediaTypeData(AM_MEDIA_TYPE &dest, const AM_MEDIA_TYPE &src)
{
    dest = src;
    dest.pbFormat = nullptr;
    if (src.cbFormat) {
        dest.pbFormat = static_cast<BYTE *>(CoTaskMemAlloc(src.cbFormat));
        if (!dest.pbFormat)
            return false;
        std::memcpy(dest.pbFormat, src.pbFormat, src.cbFormat);
    }
    if (dest.pUnk)
        dest.pUnk->AddRef();
    return true;
}

// 出力先がストライド形式を列挙しない場合に使う形式
bool MakeStrideMediaType(AM_MEDIA_TYPE &mt)
{
    const DWORD format[4] = {4, 188, 192, 0};  // オフセット、パケット長、ストライド

    mt = {};
    mt.majortype = MEDIATYPE_Stream;
    mt.subtype = SUBTYPE_TRANSPORT_STRIDE;
    mt.bFixedSizeSamples = TRUE;
    mt.lSampleSize = SAMPLE_SIZE;
    mt.formattype = FORMAT_TRANSPORT_STRIDE;
    mt.pbFormat = static_cast<BYTE *>(CoTaskMemAlloc(sizeof(format)));
    if (!mt.pbFormat)
        return false;
    mt.cbFormat = sizeof(format);
    std::memcpy(mt.pbFormat, format, sizeof(format));
    return true;
}

IPin *FindPin(IBaseFilter *pFilter, PIN_DIRECTION direction)
{
    IEnumPins *pEnum = nullptr;
    if (FAILED(pFilter->EnumPins(&pEnum)))
        return nullptr;

    IPin *pPin = nullptr;
    while (pEnum->Next(1, &pPin, nullptr) == S_OK) {
        PIN_DIRECTION dir;
        if (SUCCEEDED(pPin->QueryDirection(&dir)) && dir == direction)
            break;
        pPin->Release();
        pPin = nullptr;
    }
    pEnum->Release();
    return pPin;
}

class CEnumOneMediaType : public IEnumMediaTypes
{
public:
    CEnumOneMediaType(const AM_MEDIA_TYPE &mt, ULONG position) : m_RefCount(1), m_Position(position)
    {
        CopyMediaTypeData(m_MediaType, mt);
    }
    ~CEnumOneMediaType() { FreeMediaTypeData(m_MediaType); }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (riid != IID_IUnknown && riid != IID_IEnumMediaTypes) {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        *ppv = this;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++m_RefCount; }
    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG count = --m_RefCount;
        if (count == 0)
            delete this;
        return count;
    }
    STDMETHODIMP Next(ULONG count, AM_MEDIA_TYPE **ppTypes, ULONG *pFetched) override
    {
        ULONG fetched = 0;
        if (count > 0 && m_Position == 0) {
            AM_MEDIA_TYPE *pType = static_cast<AM_MEDIA_TYPE *>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
            if (!pType || !CopyMediaTypeData(*pType, m_MediaType)) {
                CoTaskMemFree(pType);
                return E_OUTOFMEMORY;
            }
            ppTypes[0] = pType;
            fetched = 1;
            m_Position = 1;
        }
        if (pFetched)
            *pFetched = fetched;
        return fetched == count ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG count) override
    {
        if (count > 1 - m_Position) {
            m_Position = 1;
            return S_FALSE;
        }
        m_Position += count;
        return S_OK;
    }
    STDMETHODIMP Reset() override { m_Position = 0; return S_OK; }
    STDMETHODIMP Clone(IEnumMediaTypes **ppEnum) override
    {
        *ppEnum = new CEnumOneMediaType(m_MediaType, m_Position);
        return S_OK;
    }

private:
    std::atomic<ULONG> m_RefCount;
    ULONG m_Position;
    AM_MEDIA_TYPE m_MediaType;
};

class CEnumOnePin : public IEnumPins
{
public:
    CEnumOnePin(IPin *pPin, ULONG position) : m_RefCount(1), m_pPin(pPin), m_Position(position) { m_pPin->AddRef(); }
    ~CEnumOnePin() { m_pPin->Release(); }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (riid != IID_IUnknown && riid != IID_IEnumPins) {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        *ppv = this;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++m_RefCount; }
    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG count = --m_RefCount;
        if (count == 0)
            delete this;
        return count;
    }
    STDMETHODIMP Next(ULONG count, IPin **ppPins, ULONG *pFetched) override
    {
        ULONG fetched = 0;
        if (count > 0 && m_Position == 0) {
            ppPins[0] = m_pPin;
            m_pPin->AddRef();
            fetched = 1;
            m_Position = 1;
        }
        if (pFetched)
            *pFetched = fetched;
        return fetched == count ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG count) override
    {
        if (count > 1 - m_Position) {
            m_Position = 1;
            return S_FALSE;
        }
        m_Position += count;
        return S_OK;
    }
    STDMETHODIMP Reset() override { m_Position = 0; return S_OK; }
    STDMETHODIMP Clone(IEnumPins **ppEnum) override
    {
        *ppEnum = new CEnumOnePin(m_pPin, m_Position);
        return S_OK;
    }

private:
    std::atomic<ULONG> m_RefCount;
    IPin *m_pPin;
    ULONG m_Position;
};

} // namespace

// 出力ピンを1つだけ持つソースフィルタ。ピンはフィルタと寿命を共有する。
class CTsFileSourceFilter : public IBaseFilter, public IPin
{
public:
    CTsFileSourceFilter()
        : m_RefCount(1)
        , m_State(State_Stopped)
        , m_pGraph(nullptr)
        , m_pClock(nullptr)
        , m_pPeer(nullptr)
        , m_pInput(nullptr)
        , m_pAllocator(nullptr)
        , m_MediaType()
        , m_Properties()
        , m_Requirements()
        , m_RequirementsResult(E_NOTIMPL)
        , m_UsesPinAllocator(false)
        , m_hFile(INVALID_HANDLE_VALUE)
        , m_FileSize(0)
        , m_ReadBytes(0)
        , m_Preroll(false)
        , m_Finished(false)
        , m_Result(S_OK)
    {
    }

    bool OpenFile(const wchar_t *path)
    {
        m_hFile = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (m_hFile == INVALID_HANDLE_VALUE)
            return false;
        LARGE_INTEGER size = {};
        GetFileSizeEx(m_hFile, &size);
        m_FileSize = size.QuadPart;
        return true;
    }

    // 接続時に出力先が示した条件と、実際に使うバッファ
    std::wstring DescribeConnection() const
    {
        if (!m_pPeer)
            return L"";
        wchar_t text[512];
        swprintf_s(text,
            L"メディアタイプのサンプルサイズ: %lu\n"
            L"出力先の要求 (0x%08X): バッファ数=%ld サイズ=%ld 整列=%ld 前置=%ld\n"
            L"使うアロケータ: %s バッファ数=%ld サイズ=%ld 整列=%ld 前置=%ld",
            m_MediaType.lSampleSize,
            static_cast<unsigned>(m_RequirementsResult), m_Requirements.cBuffers, m_Requirements.cbBuffer,
            m_Requirements.cbAlign, m_Requirements.cbPrefix,
            m_UsesPinAllocator ? L"出力先" : L"標準",
            m_Properties.cBuffers, m_Properties.cbBuffer, m_Properties.cbAlign, m_Properties.cbPrefix);
        return text;
    }

    // true の間はファイルの先頭部分を繰り返し送り、false にすると先頭から全体を送る
    void SetPreroll(bool preroll) { m_Preroll = preroll; }
    // スレッドを開始する前に設定する
    void SetMonitor(std::function<void(const uint8_t *, size_t)> monitor) { m_Monitor = std::move(monitor); }
    bool IsFinished() const { return m_Finished; }
    HRESULT GetResult() const { return m_Result; }
    double GetProgress() const
    {
        return m_FileSize > 0 ? static_cast<double>(m_ReadBytes.load()) / m_FileSize : 0.0;
    }

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (riid == IID_IUnknown || riid == IID_IPersist || riid == IID_IMediaFilter || riid == IID_IBaseFilter)
            *ppv = static_cast<IBaseFilter *>(this);
        else if (riid == IID_IPin)
            *ppv = static_cast<IPin *>(this);
        else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++m_RefCount; }
    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG count = --m_RefCount;
        if (count == 0)
            delete this;
        return count;
    }

    // IPersist / IMediaFilter / IBaseFilter
    STDMETHODIMP GetClassID(CLSID *pClassID) override { *pClassID = GUID_NULL; return S_OK; }
    STDMETHODIMP Stop() override
    {
        if (m_State != State_Stopped) {
            // 先にDecommitして、GetBufferで待っているスレッドを抜けさせる
            if (m_pAllocator)
                m_pAllocator->Decommit();
            if (m_Thread.joinable())
                m_Thread.join();
            m_State = State_Stopped;
        }
        return S_OK;
    }
    STDMETHODIMP Pause() override
    {
        if (m_State == State_Stopped && m_pInput) {
            const HRESULT hr = m_pAllocator->Commit();
            if (FAILED(hr))
                return hr;
            m_Thread = std::thread(&CTsFileSourceFilter::StreamProc, this);
        }
        m_State = State_Paused;
        return S_OK;
    }
    STDMETHODIMP Run(REFERENCE_TIME) override
    {
        if (m_State == State_Stopped) {
            const HRESULT hr = Pause();
            if (FAILED(hr))
                return hr;
        }
        m_State = State_Running;
        return S_OK;
    }
    STDMETHODIMP GetState(DWORD, FILTER_STATE *pState) override { *pState = m_State; return S_OK; }
    STDMETHODIMP SetSyncSource(IReferenceClock *pClock) override
    {
        if (pClock)
            pClock->AddRef();
        if (m_pClock)
            m_pClock->Release();
        m_pClock = pClock;
        return S_OK;
    }
    STDMETHODIMP GetSyncSource(IReferenceClock **ppClock) override
    {
        if (m_pClock)
            m_pClock->AddRef();
        *ppClock = m_pClock;
        return S_OK;
    }
    STDMETHODIMP EnumPins(IEnumPins **ppEnum) override { *ppEnum = new CEnumOnePin(this, 0); return S_OK; }
    STDMETHODIMP FindPin(LPCWSTR id, IPin **ppPin) override
    {
        if (wcscmp(id, OUTPUT_PIN_NAME) != 0) {
            *ppPin = nullptr;
            return VFW_E_NOT_FOUND;
        }
        *ppPin = this;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP QueryFilterInfo(FILTER_INFO *pInfo) override
    {
        wcscpy_s(pInfo->achName, L"TS File Source");
        pInfo->pGraph = m_pGraph;
        if (m_pGraph)
            m_pGraph->AddRef();
        return S_OK;
    }
    // グラフはフィルタより長く生きるので参照を持たない(循環参照を避ける)
    STDMETHODIMP JoinFilterGraph(IFilterGraph *pGraph, LPCWSTR) override { m_pGraph = pGraph; return S_OK; }
    STDMETHODIMP QueryVendorInfo(LPWSTR *) override { return E_NOTIMPL; }

    // IPin
    STDMETHODIMP Connect(IPin *pReceivePin, const AM_MEDIA_TYPE *pmt) override
    {
        if (m_pPeer)
            return VFW_E_ALREADY_CONNECTED;
        if (m_State != State_Stopped)
            return VFW_E_NOT_STOPPED;

        AM_MEDIA_TYPE mt = {};
        if (!FindStrideMediaType(pReceivePin, mt))
            return E_OUTOFMEMORY;
        if (pmt && ((pmt->majortype != GUID_NULL && pmt->majortype != mt.majortype) ||
                    (pmt->subtype != GUID_NULL && pmt->subtype != mt.subtype))) {
            FreeMediaTypeData(mt);
            return VFW_E_TYPE_NOT_ACCEPTED;
        }

        HRESULT hr = pReceivePin->ReceiveConnection(this, &mt);
        if (SUCCEEDED(hr)) {
            hr = pReceivePin->QueryInterface(IID_IMemInputPin, reinterpret_cast<void **>(&m_pInput));
            if (SUCCEEDED(hr))
                hr = DecideAllocator();
            if (FAILED(hr)) {
                ReleaseConnection();
                pReceivePin->Disconnect();
            }
        }
        if (FAILED(hr)) {
            FreeMediaTypeData(mt);
            return hr;
        }
        m_MediaType = mt;
        m_pPeer = pReceivePin;
        m_pPeer->AddRef();
        return S_OK;
    }
    STDMETHODIMP ReceiveConnection(IPin *, const AM_MEDIA_TYPE *) override { return E_UNEXPECTED; }
    STDMETHODIMP Disconnect() override
    {
        if (m_State != State_Stopped)
            return VFW_E_NOT_STOPPED;
        if (!m_pPeer)
            return S_FALSE;
        ReleaseConnection();
        return S_OK;
    }
    STDMETHODIMP ConnectedTo(IPin **ppPin) override
    {
        *ppPin = m_pPeer;
        if (!m_pPeer)
            return VFW_E_NOT_CONNECTED;
        m_pPeer->AddRef();
        return S_OK;
    }
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE *pmt) override
    {
        if (!m_pPeer) {
            *pmt = {};
            return VFW_E_NOT_CONNECTED;
        }
        return CopyMediaTypeData(*pmt, m_MediaType) ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP QueryPinInfo(PIN_INFO *pInfo) override
    {
        pInfo->pFilter = this;
        AddRef();
        pInfo->dir = PINDIR_OUTPUT;
        wcscpy_s(pInfo->achName, OUTPUT_PIN_NAME);
        return S_OK;
    }
    STDMETHODIMP QueryDirection(PIN_DIRECTION *pDirection) override { *pDirection = PINDIR_OUTPUT; return S_OK; }
    STDMETHODIMP QueryId(LPWSTR *pId) override
    {
        *pId = static_cast<LPWSTR>(CoTaskMemAlloc(sizeof(OUTPUT_PIN_NAME)));
        if (!*pId)
            return E_OUTOFMEMORY;
        std::memcpy(*pId, OUTPUT_PIN_NAME, sizeof(OUTPUT_PIN_NAME));
        return S_OK;
    }
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE *pmt) override
    {
        return pmt->majortype == MEDIATYPE_Stream && pmt->subtype == SUBTYPE_TRANSPORT_STRIDE ? S_OK : S_FALSE;
    }
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes **ppEnum) override
    {
        AM_MEDIA_TYPE mt = {};
        if (!MakeStrideMediaType(mt))
            return E_OUTOFMEMORY;
        *ppEnum = new CEnumOneMediaType(mt, 0);
        FreeMediaTypeData(mt);
        return S_OK;
    }
    STDMETHODIMP QueryInternalConnections(IPin **, ULONG *) override { return E_NOTIMPL; }
    STDMETHODIMP EndOfStream() override { return E_UNEXPECTED; }
    STDMETHODIMP BeginFlush() override { return E_UNEXPECTED; }
    STDMETHODIMP EndFlush() override { return E_UNEXPECTED; }
    STDMETHODIMP NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return S_OK; }

private:
    ~CTsFileSourceFilter()
    {
        Stop();
        ReleaseConnection();
        if (m_pClock)
            m_pClock->Release();
        if (m_hFile != INVALID_HANDLE_VALUE)
            CloseHandle(m_hFile);
    }

    // 出力先のピンが示すストライド形式を優先して使う
    static bool FindStrideMediaType(IPin *pPin, AM_MEDIA_TYPE &result)
    {
        IEnumMediaTypes *pEnum = nullptr;
        if (SUCCEEDED(pPin->EnumMediaTypes(&pEnum))) {
            AM_MEDIA_TYPE *pType = nullptr;
            bool found = false;
            while (!found && pEnum->Next(1, &pType, nullptr) == S_OK) {
                if (pType->subtype == SUBTYPE_TRANSPORT_STRIDE)
                    found = CopyMediaTypeData(result, *pType);
                FreeMediaTypeData(*pType);
                CoTaskMemFree(pType);
            }
            pEnum->Release();
            if (found)
                return true;
        }
        return MakeStrideMediaType(result);
    }

    HRESULT DecideAllocator()
    {
        m_Requirements = {};
        m_RequirementsResult = m_pInput->GetAllocatorRequirements(&m_Requirements);  // 未実装の場合は0のまま
        ALLOCATOR_PROPERTIES request = m_Requirements;
        request.cBuffers = (std::max)(request.cBuffers, SAMPLE_COUNT);
        request.cbBuffer = (std::max)(request.cbBuffer, SAMPLE_SIZE);
        request.cbAlign = (std::max)(request.cbAlign, 1L);

        // 出力先のアロケータを優先し、使えなければ標準のものを使う
        HRESULT hr = m_pInput->GetAllocator(&m_pAllocator);
        if (SUCCEEDED(hr))
            hr = TryAllocator(request);
        m_UsesPinAllocator = SUCCEEDED(hr);
        if (FAILED(hr)) {
            if (m_pAllocator) {
                m_pAllocator->Release();
                m_pAllocator = nullptr;
            }
            hr = CoCreateInstance(CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IMemAllocator, reinterpret_cast<void **>(&m_pAllocator));
            if (SUCCEEDED(hr))
                hr = TryAllocator(request);
        }
        return hr;
    }

    HRESULT TryAllocator(ALLOCATOR_PROPERTIES request)
    {
        HRESULT hr = m_pAllocator->SetProperties(&request, &m_Properties);
        if (FAILED(hr))
            return hr;
        if (m_Properties.cbBuffer < static_cast<long>(CSourcePacketizer::SOURCE_PACKET_SIZE))
            return VFW_E_BUFFER_NOTSET;
        return m_pInput->NotifyAllocator(m_pAllocator, FALSE);
    }

    void ReleaseConnection()
    {
        if (m_pAllocator) {
            m_pAllocator->Decommit();
            m_pAllocator->Release();
            m_pAllocator = nullptr;
        }
        if (m_pInput) {
            m_pInput->Release();
            m_pInput = nullptr;
        }
        if (m_pPeer) {
            m_pPeer->Release();
            m_pPeer = nullptr;
            FreeMediaTypeData(m_MediaType);
        }
    }

    // バッファが空くまで待って、1サンプル分を渡す
    HRESULT Deliver(const uint8_t *pData, long size)
    {
        IMediaSample *pSample = nullptr;
        HRESULT hr = m_pAllocator->GetBuffer(&pSample, nullptr, nullptr, 0);
        if (FAILED(hr))
            return hr;
        BYTE *pBuffer = nullptr;
        hr = pSample->GetPointer(&pBuffer);
        if (SUCCEEDED(hr)) {
            std::memcpy(pBuffer, pData, size);
            pSample->SetActualDataLength(size);
            pSample->SetSyncPoint(TRUE);
            hr = m_pInput->Receive(pSample);
        }
        pSample->Release();
        return hr;
    }

    // 渡したサンプルがすべて返ってくる(出力先が使い終わる)まで待つ
    void WaitForDrain()
    {
        std::vector<IMediaSample *> samples;
        const ULONGLONG start = GetTickCount64();
        while (static_cast<long>(samples.size()) < m_Properties.cBuffers &&
               GetTickCount64() - start < DRAIN_TIMEOUT_MS) {
            IMediaSample *pSample = nullptr;
            const HRESULT hr = m_pAllocator->GetBuffer(&pSample, nullptr, nullptr, AM_GBF_NOWAIT);
            if (SUCCEEDED(hr))
                samples.push_back(pSample);
            else if (hr == VFW_E_TIMEOUT)
                Sleep(10);
            else
                break;
        }
        for (IMediaSample *pSample : samples)
            pSample->Release();
    }

    void StreamProc()
    {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);

        const long chunkSize = m_Properties.cbBuffer -
            m_Properties.cbBuffer % static_cast<long>(CSourcePacketizer::SOURCE_PACKET_SIZE);

        const uint64_t chunkPackets = chunkSize / CSourcePacketizer::SOURCE_PACKET_SIZE;
        uint64_t pushed = 0;  // packetizer に渡したパケット数

        CSourcePacketizer packetizer;
        std::vector<uint8_t> input, output, monitored;
        size_t stride = 0;  // 188、または先頭4バイト付きの192
        bool delivered = false;
        bool preroll = m_Preroll;
        LONGLONG position = 0;  // ファイルの読み込み位置
        HRESULT hr = S_OK;

        for (bool endOfFile = false; !endOfFile && hr == S_OK;) {
            // 録画の準備ができたとき、または準備中に繰り返しの範囲を超えたときは、先頭に戻る
            if (preroll && (!m_Preroll || position >= (std::min)(PREROLL_BYTES, m_FileSize))) {
                preroll = m_Preroll;
                LARGE_INTEGER top = {};
                SetFilePointerEx(m_hFile, top, nullptr, FILE_BEGIN);
                input.clear();
                stride = 0;
                position = 0;
                m_ReadBytes = 0;
            }

            const size_t oldSize = input.size();
            input.resize(oldSize + READ_SIZE);
            DWORD read = 0;
            if (!ReadFile(m_hFile, input.data() + oldSize, READ_SIZE, &read, nullptr))
                hr = HRESULT_FROM_WIN32(::GetLastError());
            input.resize(oldSize + read);
            position += read;
            if (!preroll)
                m_ReadBytes += read;
            endOfFile = read == 0 && !(preroll && position > 0);

            size_t pos = 0;
            if (stride == 0 && !DetectStride(input, &stride, &pos)) {
                hr = VFW_E_INVALID_FILE_FORMAT;
                break;
            }
            while (pos + CSourcePacketizer::TS_PACKET_SIZE <= input.size()) {
                if (input[pos] != 0x47) {
                    ++pos;  // 同期を取り直す
                    continue;
                }
                packetizer.Push(&input[pos], output);
                ++pushed;
                pos += stride;
            }
            // 192バイトの場合は、次のパケットの先頭4バイトまで読み飛ばすことがある
            const size_t consumed = (std::min)(pos, input.size());
            const size_t skip = pos - consumed;
            input.erase(input.begin(), input.begin() + consumed);
            if (skip) {
                LARGE_INTEGER distance;
                distance.QuadPart = static_cast<LONGLONG>(skip);
                SetFilePointerEx(m_hFile, distance, nullptr, FILE_CURRENT);
                position += skip;
                if (!preroll)
                    m_ReadBytes += skip;
            }

            if (endOfFile) {
                // 61883.sys が端数のサンプルを扱えない可能性に備え、ヌルパケットで満杯にする
                uint8_t null[CSourcePacketizer::TS_PACKET_SIZE];
                std::memset(null, 0xFF, sizeof(null));
                null[0] = 0x47;
                null[1] = 0x1F;
                null[3] = 0x10;
                for (; pushed % chunkPackets != 0; ++pushed)
                    packetizer.Push(null, output);
                packetizer.Flush(output);
            }

            size_t sent = 0;
            while (hr == S_OK && output.size() - sent >= (endOfFile ? 1u : static_cast<size_t>(chunkSize))) {
                const long size = static_cast<long>((std::min)(output.size() - sent, static_cast<size_t>(chunkSize)));
                hr = Deliver(output.data() + sent, size);
                if (hr == S_OK && !preroll && m_Monitor) {
                    // 先頭の4バイトを外して188バイトに戻す
                    monitored.clear();
                    for (size_t i = sent; i + CSourcePacketizer::SOURCE_PACKET_SIZE <= sent + size;
                         i += CSourcePacketizer::SOURCE_PACKET_SIZE) {
                        const uint8_t *p = output.data() + i + 4;
                        monitored.insert(monitored.end(), p, p + CSourcePacketizer::TS_PACKET_SIZE);
                    }
                    m_Monitor(monitored.data(), monitored.size());
                }
                sent += size;
                delivered = true;
            }
            output.erase(output.begin(), output.begin() + sent);
        }

        if (hr == S_OK && !delivered)
            hr = VFW_E_INVALID_FILE_FORMAT;  // PCRがなく、時刻を付けられなかった
        if (hr == S_OK) {
            m_pPeer->EndOfStream();
            WaitForDrain();
        }

        // Stop によるDecommitは失敗扱いにしない
        m_Result = hr == VFW_E_NOT_COMMITTED || hr == S_FALSE ? E_ABORT : hr;
        m_Finished = true;
        CoUninitialize();
    }

    static bool DetectStride(const std::vector<uint8_t> &data, size_t *pStride, size_t *pOffset)
    {
        constexpr size_t CHECK_PACKETS = 8;
        for (const size_t stride : {size_t(188), size_t(192)}) {
            for (size_t offset = 0; offset < stride; ++offset) {
                size_t count = 0;
                while (count < CHECK_PACKETS && offset + count * stride < data.size() &&
                       data[offset + count * stride] == 0x47)
                    ++count;
                if (count == CHECK_PACKETS) {
                    *pStride = stride;
                    *pOffset = offset;
                    return true;
                }
            }
        }
        return false;
    }

    std::atomic<ULONG> m_RefCount;
    FILTER_STATE m_State;
    IFilterGraph *m_pGraph;
    IReferenceClock *m_pClock;
    IPin *m_pPeer;
    IMemInputPin *m_pInput;
    IMemAllocator *m_pAllocator;
    AM_MEDIA_TYPE m_MediaType;
    ALLOCATOR_PROPERTIES m_Properties;
    ALLOCATOR_PROPERTIES m_Requirements;
    HRESULT m_RequirementsResult;
    bool m_UsesPinAllocator;
    HANDLE m_hFile;
    LONGLONG m_FileSize;
    std::atomic<LONGLONG> m_ReadBytes;
    std::atomic<bool> m_Preroll;
    std::function<void(const uint8_t *, size_t)> m_Monitor;
    std::atomic<bool> m_Finished;
    std::atomic<HRESULT> m_Result;
    std::thread m_Thread;
};

CTapeWriter::CTapeWriter()
    : m_pGraphBuilder(nullptr)
    , m_pMediaControl(nullptr)
    , m_pTransport(nullptr)
    , m_pSink(nullptr)
    , m_pSource(nullptr)
    , m_Recording(false)
    , m_NotRecordingCount(0)
{
}

CTapeWriter::~CTapeWriter()
{
    Close();
}

bool CTapeWriter::Open(IBaseFilter *pSink, const wchar_t *path)
{
    Close();
    m_Error.clear();

    HRESULT hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IGraphBuilder, reinterpret_cast<void **>(&m_pGraphBuilder));
    if (FAILED(hr))
        return Fail(L"フィルタグラフを作成できません", hr);
    hr = m_pGraphBuilder->QueryInterface(IID_IMediaControl, reinterpret_cast<void **>(&m_pMediaControl));
    if (FAILED(hr))
        return Fail(L"IMediaControlを取得できません", hr);

    m_pSource = new CTsFileSourceFilter;
    if (!m_pSource->OpenFile(path))
        return Fail(L"ファイルを開けません", HRESULT_FROM_WIN32(::GetLastError()));

    hr = m_pGraphBuilder->AddFilter(m_pSource, L"TS File Source");
    if (FAILED(hr))
        return Fail(L"ソースフィルタを追加できません", hr);
    hr = m_pGraphBuilder->AddFilter(pSink, L"Tape Sink");
    if (FAILED(hr))
        return Fail(L"出力先フィルタを追加できません", hr);
    m_pSink = pSink;
    m_pSink->AddRef();

    IPin *pInput = FindPin(pSink, PINDIR_INPUT);
    if (!pInput)
        return Fail(L"出力先に入力ピンがありません", E_FAIL);
    hr = m_pGraphBuilder->ConnectDirect(static_cast<IPin *>(m_pSource), pInput, nullptr);
    pInput->Release();
    if (FAILED(hr))
        return Fail(L"出力先に接続できません", hr);

    pSink->QueryInterface(IID_IAMExtTransport, reinterpret_cast<void **>(&m_pTransport));
    return true;
}

// hCancel がシグナル状態になったら false
static bool Wait(DWORD ms, HANDLE hCancel, const std::function<void()> &onWait)
{
    while (ms > 0) {
        const DWORD step = ms < 500 ? ms : 500;
        if (!hCancel)
            ::Sleep(step);
        else if (::WaitForSingleObject(hCancel, step) != WAIT_TIMEOUT)
            return false;
        if (onWait)
            onWait();
        ms -= step;
    }
    return true;
}

void CTapeWriter::SetMonitor(std::function<void(const uint8_t *, size_t)> monitor)
{
    if (m_pSource)
        m_pSource->SetMonitor(std::move(monitor));
}

bool CTapeWriter::Start(HANDLE hCancel, const std::function<void()> &onWait)
{
    if (!m_pSink)
        return Fail(L"接続されていません", E_UNEXPECTED);

    // 電源ON → 送り出し → 録画 → ファイルを先頭から送り直す
    if (m_pTransport)
        PowerOn();
    m_pSource->SetPreroll(true);
    const HRESULT hr = m_pMediaControl->Run();
    if (FAILED(hr))
        return Fail(L"送り出しを開始できません", hr);
    if (!Wait(SIGNAL_WAIT_MS, hCancel, onWait))
        return false;
    if (m_pTransport) {
        if (!SetTransportMode(ED_MODE_RECORD))
            return false;
        m_Recording = true;
        m_NotRecordingCount = 0;
    }
    if (!Wait(RECORD_WAIT_MS, hCancel, onWait))
        return false;
    m_pSource->SetPreroll(false);
    return true;
}

bool CTapeWriter::PollDeckStopped()
{
    if (!m_Recording)
        return false;

    long mode = 0;
    if (FAILED(m_pTransport->get_Mode(&mode)) || mode == ED_MODE_RECORD || mode == ED_MODE_RECORD_FREEZE) {
        m_NotRecordingCount = 0;
        return false;
    }
    // 一時的な値で打ち切らないよう、続けて3回確認する
    if (++m_NotRecordingCount < 3)
        return false;

    m_Recording = false;
    return true;
}

void CTapeWriter::Close()
{
    // 映像が途切れた状態で録画しないよう、デッキを先に止める
    if (m_Recording) {
        SetTransportMode(ED_MODE_STOP);
        m_Recording = false;
        Sleep(1000);
    }
    if (m_pMediaControl) {
        m_pMediaControl->Stop();
        m_pMediaControl->Release();
        m_pMediaControl = nullptr;
    }
    if (m_pTransport) {
        m_pTransport->Release();
        m_pTransport = nullptr;
    }
    if (m_pGraphBuilder) {
        if (m_pSink)
            m_pGraphBuilder->RemoveFilter(m_pSink);
        if (m_pSource)
            m_pGraphBuilder->RemoveFilter(m_pSource);
        m_pGraphBuilder->Release();
        m_pGraphBuilder = nullptr;
    }
    if (m_pSink) {
        m_pSink->Release();
        m_pSink = nullptr;
    }
    if (m_pSource) {
        m_pSource->Release();
        m_pSource = nullptr;
    }
}

bool CTapeWriter::IsFinished() const
{
    return !m_pSource || m_pSource->IsFinished();
}

std::wstring CTapeWriter::DescribeConnection() const
{
    return m_pSource ? m_pSource->DescribeConnection() : L"";
}

double CTapeWriter::GetProgress() const
{
    return m_pSource ? m_pSource->GetProgress() : 0.0;
}

std::wstring CTapeWriter::GetError() const
{
    if (m_Error.empty() && m_pSource && m_pSource->IsFinished() && FAILED(m_pSource->GetResult())) {
        wchar_t text[64];
        swprintf_s(text, L"送り出しに失敗しました (0x%08X)", static_cast<unsigned>(m_pSource->GetResult()));
        return text;
    }
    return m_Error;
}

bool CTapeWriter::Fail(const wchar_t *message, HRESULT hr)
{
    wchar_t text[128];
    swprintf_s(text, L"%s (0x%08X)", message, static_cast<unsigned>(hr));
    m_Error = text;
    return false;
}

bool CTapeWriter::SetTransportMode(long mode)
{
    const HRESULT hr = m_pTransport->put_Mode(mode);
    if (FAILED(hr))
        return Fail(mode == ED_MODE_STOP ? L"デッキを停止できません" : L"デッキを録画状態にできません", hr);
    return true;
}

void CTapeWriter::PowerOn()
{
    IAMExtDevice *pDevice = nullptr;
    if (FAILED(m_pSink->QueryInterface(IID_IAMExtDevice, reinterpret_cast<void **>(&pDevice))))
        return;
    long power = ED_POWER_ON;
    if (SUCCEEDED(pDevice->get_DevicePower(&power)) && power != ED_POWER_ON) {
        pDevice->put_DevicePower(ED_POWER_ON);
        Sleep(2000);
    }
    pDevice->Release();
}
