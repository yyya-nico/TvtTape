#include "VideoDecoder.h"

#include <cstring>

namespace {

bool BuildDecoderModulePath(wchar_t *pPath, size_t pathCount)
{
    if (!pPath || pathCount == 0)
        return false;

    const DWORD length = ::GetModuleFileNameW(nullptr, pPath, static_cast<DWORD>(pathCount));
    if (length == 0 || length >= pathCount)
        return false;

    wchar_t *pSep = wcsrchr(pPath, L'\\');
    if (!pSep)
        return false;

    *(pSep + 1) = L'\0';
    if (wcscat_s(pPath, pathCount, L"TVTestVideoDecoder.ax") != 0)
        return false;

    return true;
}

} // namespace

CVideoDecoder::~CVideoDecoder()
{
    Finalize();
}

bool CVideoDecoder::Initialize()
{
    if (!m_hLib) {
        wchar_t path[MAX_PATH] = {};
        if (BuildDecoderModulePath(path, _countof(path)))
            m_hLib = ::LoadLibraryW(path);
        if (!m_hLib)
            return false;
    }

    if (!m_pCreateInstance) {
        auto pGetInfo = reinterpret_cast<decltype(TVTestVideoDecoder_GetInfo)*>(
            ::GetProcAddress(m_hLib, "TVTestVideoDecoder_GetInfo"));
        if (!pGetInfo)
            return false;

        TVTestVideoDecoderInfo info = {};
        info.HostVersion = TVTVIDEODEC_HOST_VERSION;
        if (!pGetInfo(&info) || info.InterfaceVersion != TVTVIDEODEC_INTERFACE_VERSION)
            return false;

        m_pCreateInstance = reinterpret_cast<decltype(TVTestVideoDecoder_CreateInstance)*>(
            ::GetProcAddress(m_hLib, "TVTestVideoDecoder_CreateInstance"));
        if (!m_pCreateInstance)
            return false;
    }

    return true;
}

void CVideoDecoder::Finalize()
{
    Close();

    if (m_hLib) {
        ::FreeLibrary(m_hLib);
        m_hLib = nullptr;
        m_pCreateInstance = nullptr;
    }
}

bool CVideoDecoder::Open(DWORD format)
{
    Close();

    if (!m_pCreateInstance || format != MAKEFOURCC('m', 'p', '2', 'v'))
        return false;

    ITVTestVideoFrameDecoder *pDecoder = nullptr;
    if (FAILED(m_pCreateInstance(IID_PPV_ARGS(&pDecoder))) || !pDecoder)
        return false;

    pDecoder->SetWaitForKeyFrame(TRUE);
    pDecoder->SetSkipBFrames(TRUE);
    pDecoder->SetFrameCapture(this, MEDIASUBTYPE_RGB24);
    if (FAILED(pDecoder->Open(MEDIASUBTYPE_MPEG2_VIDEO))) {
        pDecoder->Release();
        return false;
    }

    m_pDecoder = pDecoder;
    return true;
}

void CVideoDecoder::Close()
{
    if (m_pDecoder) {
        m_pDecoder->Close();
        m_pDecoder->Release();
        m_pDecoder = nullptr;
    }
}

void CVideoDecoder::SetFrameCapture(CFrameCapture *pFrameCapture)
{
    m_pFrameCapture = pFrameCapture;
}

bool CVideoDecoder::InputStream(const void *pData, SIZE_T size)
{
    if (!m_pDecoder)
        return false;

    return m_pDecoder->InputStream(pData, size) == S_OK;
}

STDMETHODIMP_(ULONG) CVideoDecoder::AddRef()
{
    return ::InterlockedIncrement(&m_RefCount);
}

STDMETHODIMP_(ULONG) CVideoDecoder::Release()
{
    return ::InterlockedDecrement(&m_RefCount);
}

STDMETHODIMP CVideoDecoder::QueryInterface(REFIID riid, void **ppvObject)
{
    if (!ppvObject)
        return E_POINTER;

    if (riid == IID_IUnknown) {
        *ppvObject = static_cast<IUnknown *>(this);
    } else if (riid == __uuidof(ITVTestVideoDecoderFrameCapture)) {
        *ppvObject = static_cast<ITVTestVideoDecoderFrameCapture *>(this);
    } else {
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP CVideoDecoder::OnFrame(const TVTVIDEODEC_FrameInfo *pFrameInfo)
{
    if (m_pFrameCapture) {
        FrameInfo info = {};
        info.Width = pFrameInfo->Width;
        info.Height = pFrameInfo->Height;
        info.BitsPerPixel = 24;
        info.AspectRatioX = pFrameInfo->AspectX;
        info.AspectRatioY = pFrameInfo->AspectY;
        info.Flags = pFrameInfo->Flags;
        info.Buffer = pFrameInfo->Buffer[0];
        info.Pitch = pFrameInfo->Pitch[0];
        return m_pFrameCapture->OnFrame(info) ? S_OK : E_ABORT;
    }

    return S_OK;
}