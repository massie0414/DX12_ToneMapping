#include "Screenshot.h"

#include "D3DUtil.h"

#include <vector>
#include <wincodec.h>

bool SavePngFromRgba8(const std::wstring& path, const uint8_t* rgba, uint32_t width, uint32_t height,
                      uint32_t rowPitch)
{
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
    {
        return false;
    }

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)))
    {
        return false;
    }

    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)))
    {
        return false;
    }

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(&frame, &props)) || FAILED(frame->Initialize(props.Get())) ||
        FAILED(frame->SetSize(width, height)))
    {
        return false;
    }

    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (FAILED(frame->SetPixelFormat(&format)) || format != GUID_WICPixelFormat24bppBGR)
    {
        return false;
    }

    // RGBA -> BGR へ並べ替えて 1 行ずつ書き込む
    std::vector<uint8_t> row(static_cast<size_t>(width) * 3);
    for (uint32_t y = 0; y < height; ++y)
    {
        const uint8_t* src = rgba + static_cast<size_t>(y) * rowPitch;
        for (uint32_t x = 0; x < width; ++x)
        {
            row[x * 3 + 0] = src[x * 4 + 2];
            row[x * 3 + 1] = src[x * 4 + 1];
            row[x * 3 + 2] = src[x * 4 + 0];
        }
        if (FAILED(frame->WritePixels(1, width * 3, static_cast<UINT>(row.size()), row.data())))
        {
            return false;
        }
    }

    return SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}
