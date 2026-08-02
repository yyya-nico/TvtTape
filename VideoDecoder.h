#pragma once

#include <Windows.h>
#include <dshow.h>

#include "ITVTestVideoDecoder.h"

class CVideoDecoder
    : protected ITVTestVideoDecoderFrameCapture
{
public:
    struct FrameInfo
    {
        int Width;
        int Height;
        int BitsPerPixel;
        int AspectRatioX;
        int AspectRatioY;
        unsigned int Flags;
        const BYTE *Buffer;
        int Pitch;
    };

    class CFrameCapture
    {
    public:
        virtual bool OnFrame(const FrameInfo &frame) = 0;
    };

    ~CVideoDecoder();

    bool Initialize();
    void Finalize();
    bool Open(DWORD format);
    void Close();
    void SetFrameCapture(CFrameCapture *pFrameCapture);
    bool InputStream(const void *pData, SIZE_T size);

private:
    HMODULE m_hLib = nullptr;
    ITVTestVideoFrameDecoder *m_pDecoder = nullptr;
    CFrameCapture *m_pFrameCapture = nullptr;
    decltype(TVTestVideoDecoder_CreateInstance) *m_pCreateInstance = nullptr;
    LONG m_RefCount = 1;

    STDMETHOD_(ULONG, AddRef)() override;
    STDMETHOD_(ULONG, Release)() override;
    STDMETHOD(QueryInterface)(REFIID riid, void **ppvObject) override;
    STDMETHOD(OnFrame)(const TVTVIDEODEC_FrameInfo *pFrameInfo) override;
};