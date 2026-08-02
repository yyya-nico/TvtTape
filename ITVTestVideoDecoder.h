#pragma once


#if defined(_WIN64)
#include <pshpack8.h>
#else
#include <pshpack4.h>
#endif


#define TVTVIDEODEC_FILTER_NAME L"TVTest DTV Video Decoder"

enum TVTVIDEODEC_DeinterlaceMethod : int
{
    TVTVIDEODEC_DEINTERLACE_WEAVE,
    TVTVIDEODEC_DEINTERLACE_BLEND,
    TVTVIDEODEC_DEINTERLACE_BOB,
    TVTVIDEODEC_DEINTERLACE_ELA,
    TVTVIDEODEC_DEINTERLACE_YADIF,
    TVTVIDEODEC_DEINTERLACE_YADIF_BOB
};

#define TVTVIDEODEC_FRAME_TOP_FIELD_FIRST    0x00000001
#define TVTVIDEODEC_FRAME_REPEAT_FIRST_FIELD 0x00000002
#define TVTVIDEODEC_FRAME_PROGRESSIVE        0x00000004
#define TVTVIDEODEC_FRAME_WEAVE              0x00000008
#define TVTVIDEODEC_FRAME_TYPE_I             0x00000010
#define TVTVIDEODEC_FRAME_TYPE_P             0x00000020
#define TVTVIDEODEC_FRAME_TYPE_B             0x00000040

struct TVTVIDEODEC_ColorDescription
{
    BYTE Flags;
    BYTE ColorPrimaries;
    BYTE MatrixCoefficients;
    BYTE TransferCharacteristics;
};

struct TVTVIDEODEC_FrameInfo
{
    int Width;
    int Height;
    int AspectX;
    int AspectY;
    GUID Subtype;
    const BYTE * const *Buffer;
    const int *Pitch;
    DWORD Flags;
    TVTVIDEODEC_ColorDescription ColorDescription;
};

MIDL_INTERFACE("37669070-5574-44DA-BF20-A84A959990B5")
ITVTestVideoDecoderFrameCapture : public IUnknown
{
    STDMETHOD(OnFrame)(const TVTVIDEODEC_FrameInfo *pFrameInfo) PURE;
};

MIDL_INTERFACE("B08074A7-7033-4ABA-AC28-972F55543736")
ITVTestVideoFrameDecoder : public IUnknown
{
    STDMETHOD(Open)(REFGUID VideoSubtype) PURE;
    STDMETHOD(Close)() PURE;
    STDMETHOD(InputStream)(const void *pData, SIZE_T Size) PURE;
    STDMETHOD(SetFrameCapture)(ITVTestVideoDecoderFrameCapture *pFrameCapture, REFGUID Subtype) PURE;
    STDMETHOD(SetDeinterlaceMethod)(TVTVIDEODEC_DeinterlaceMethod Method) PURE;
    STDMETHOD_(TVTVIDEODEC_DeinterlaceMethod, GetDeinterlaceMethod)() PURE;
    STDMETHOD(SetWaitForKeyFrame)(BOOL fWait) PURE;
    STDMETHOD_(BOOL, GetWaitForKeyFrame)() PURE;
    STDMETHOD(SetSkipBFrames)(BOOL fSkip) PURE;
    STDMETHOD_(BOOL, GetSkipBFrames)() PURE;
    STDMETHOD(SetNumThreads)(int NumThreads) PURE;
    STDMETHOD_(int, GetNumThreads)() PURE;
};

struct TVTestVideoDecoderInfo
{
    DWORD HostVersion;
    DWORD ModuleVersion;
    DWORD InterfaceVersion;
};

#define TVTVIDEODEC_VERSION_(major, minor, rev) \
    (((major) << 24) | ((minor) << 12) | (rev))

#define TVTVIDEODEC_HOST_VERSION      TVTVIDEODEC_VERSION_(0, 0, 0)
#define TVTVIDEODEC_INTERFACE_VERSION TVTVIDEODEC_VERSION_(0, 2, 0)

#ifdef TVTVIDEODEC_IMPL
#define TVTVIDEODEC_EXPORT extern "C" __declspec(dllexport)
#else
#define TVTVIDEODEC_EXPORT extern "C" __declspec(dllimport)
#endif

TVTVIDEODEC_EXPORT BOOL WINAPI TVTestVideoDecoder_GetInfo(TVTestVideoDecoderInfo *pInfo);
TVTVIDEODEC_EXPORT HRESULT WINAPI TVTestVideoDecoder_CreateInstance(REFIID riid, void **ppObject);


#include <poppack.h>