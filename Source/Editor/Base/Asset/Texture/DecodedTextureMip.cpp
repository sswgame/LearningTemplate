#include "pch.h"

#include "Editor/Base/Asset/Texture/DecodedTextureMip.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Asset/Image/DDSLoader.h"
#include "Engine/Rendering/Graphics/Diagnostics/RenderTargetInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"

#if defined( TileShape )
    #undef TileShape
#endif
#if defined( CursorShape )
    #undef CursorShape
#endif
#if defined( PixmapShape )
    #undef PixmapShape
#endif

#include <DirectXTex.h>

namespace sw::editor
{
    namespace
    {
        struct DecodedTextureMipInternal
        {
            /** @brief 형식 @p format 의 밉을 푼 뒤의 형식입니다. 풀 수 없으면 Unknown 입니다. */
            static RHIFormat findDecodedFormat( RHIFormat format )
            {
                if ( RenderTargetReadback::isDecodableFormat( format, false ) )
                    return format;
                switch ( RHIFormatInfo::toLinear( format ) )
                {
                    case RHIFormat::BC1_UNORM:
                    case RHIFormat::BC2_UNORM:
                    case RHIFormat::BC3_UNORM:
                    case RHIFormat::BC5_UNORM:
                    case RHIFormat::BC7_UNORM:
                        return RHIFormatInfo::isSRGB( format ) ? RHIFormat::R8G8B8A8_UNORM_SRGB : RHIFormat::R8G8B8A8_UNORM;
                    case RHIFormat::BC4_UNORM:
                        return RHIFormat::R8_UNORM;
                    case RHIFormat::BC6H_UF16:
                        return RHIFormat::R16G16B16A16_FLOAT;
                    default:
                        return RHIFormat::Unknown;
                }
            }
        };
    } // namespace

    bool DecodedTextureMip::decode( const DDSImageData& image, uint32 mip, DecodedTextureMip& outMip )
    {
        outMip                         = DecodedTextureMip{};
        const DDSFormatRow* pRow       = DDSFormat::findRow( image._dxgiFormat );
        const bool          bMipExists = image.isValid() && mip < image._mipCount;
        if ( pRow == nullptr || bMipExists == false )
            return false;
        const RHIFormat decodedFormat = DecodedTextureMipInternal::findDecodedFormat( pRow->_format );
        if ( decodedFormat == RHIFormat::Unknown )
            return false;

        // 파일의 바이트는 층마다 밉 사슬 하나이고, 밉은 그 깊이만큼 슬라이스가 이어진다.
        uint64            offset = 0;
        RHITextureMipSpan source{};
        for ( uint32 level = 0; level <= mip; ++level )
        {
            if ( level > 0 )
                offset += static_cast<uint64>( source._sizeBytes ) * MathUtil::getMipExtent( image._depth, level - 1 );
            if ( RHITextureMipSpan::tryComputeLayout( pRow->_format, image._width, image._height, level, source ) == false )
                return false;
        }
        if ( offset + source._sizeBytes > image._bytes.size() )
            return false;

        RHITextureMipSpan decoded{};
        if ( RHITextureMipSpan::tryComputeLayout( decodedFormat, image._width, image._height, mip, decoded ) == false )
            return false;
        const uint8* const pSource = image.getPixels() + offset;
        vector<uint8>      bytes( decoded._sizeBytes );
        if ( decodedFormat == pRow->_format )
        {
            Memory::copy( bytes.data(), pSource, bytes.size() );
        }
        else
        {
            // `DirectX::Decompress` 는 입력을 읽기만 하지만 `Image::pixels` 가 const 가 아니다(설치한 DirectXTex.h, DIRECTX_TEX_VERSION 212 의 선언).
            DirectX::Image compressed{};
            compressed.width      = source._width;
            compressed.height     = source._height;
            compressed.format     = static_cast<DXGI_FORMAT>( image._dxgiFormat );
            compressed.rowPitch   = source._rowBytes;
            compressed.slicePitch = source._sizeBytes;
            compressed.pixels     = const_cast<uint8*>( pSource );

            const optional<uint32> decodedNumber = DDSFormat::findDXGIFormatOf( decodedFormat );
            if ( decodedNumber.has_value() == false )
                return false;
            DirectX::ScratchImage scratch;
            const HRESULT         hr = DirectX::Decompress( compressed, static_cast<DXGI_FORMAT>( *decodedNumber ), scratch );
            if ( FAILED( hr ) )
            {
                SW_LOG_ERROR_ID( "DecodedTextureMip.DecompressFailed", "밉 %# (%#) 을 풀지 못했다: 0x%#", mip, pRow->_pName, Fmt( static_cast<uint32>( hr ), Format( 8, Format::Padding::Zero ).hex() ) );
                return false;
            }
            const DirectX::Image& plain = *scratch.GetImage( 0, 0, 0 );
            if ( plain.rowPitch < decoded._rowBytes )
                return false;
            for ( uint32 y = 0; y < decoded._height; ++y )
            {
                Memory::copy( bytes.data() + static_cast<size_t>( y ) * decoded._rowBytes, plain.pixels + y * plain.rowPitch, decoded._rowBytes );
            }
        }
        outMip._bytes  = std::move( bytes );
        outMip._layout = decoded;
        outMip._format = decodedFormat;
        return true;
    }
} // namespace sw::editor
