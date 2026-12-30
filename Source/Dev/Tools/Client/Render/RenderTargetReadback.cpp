#include "pch.h"

#include "Dev/Tools/Client/Render/RenderTargetReadback.h"

#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"

namespace sw
{
    bool RenderTargetReadback::isDecodableFormat( RHIFormat format, bool bDepth )
    {
        // 깊이는 bDepth 로 온다 — 깊이 배치가 아닌 D24 바이트는 풀지 않는다.
        return bDepth || RenderTargetImageFile::findTexelDecoder( format ) != nullptr;
    }

    uint32 RenderTargetReadback::getChannelCount( RHIFormat format, bool bDepth )
    {
        if ( bDepth )
            return 1;
        if ( isDecodableFormat( format, false ) == false )
            return 0; // 깊이 배치가 아닌 D24 · Unknown · 블록 압축은 풀지 않는다
        // 옥타헤드럴 법선(두 채널)을 방향 색(xyz * 0.5 + 0.5)으로 풀어 보이므로 보이는 채널은 RGB 셋이다(`readPixel`).
        return format == RHIFormat::R16G16_SNORM ? 3 : RHIFormatInfo::getChannelCount( format );
    }

    RenderTargetReadback::TexelReader RenderTargetReadback::makeTexelReader( const vector<uint8>& bytes, const RHITextureMipSpan& layout, RHIFormat format, bool bDepth )
    {
        const RHIFormat sourceFormat = bDepth ? kRHIDepthReadbackFormat : format;
        TexelReader     reader{};
        reader._pData         = bytes.data();
        reader._byteCount     = bytes.size();
        reader._pDecode       = isDecodableFormat( format, bDepth ) ? RenderTargetImageFile::findTexelDecoder( sourceFormat ) : nullptr;
        reader._width         = layout._width;
        reader._height        = layout._height;
        reader._rowBytes      = layout._rowBytes;
        reader._bytesPerPixel = reader._pDecode != nullptr ? RHIFormatInfo::getBytesPerPixel( sourceFormat ) : 0;
        return reader;
    }

    bool RenderTargetReadback::readPixel( const vector<uint8>& bytes, const RHITextureMipSpan& layout, RHIFormat format, bool bDepth, uint32 x, uint32 y,
                                          float4& outValue )
    {
        return makeTexelReader( bytes, layout, format, bDepth ).read( x, y, outValue );
    }
} // namespace sw
