#include "pch.h"

#include "Engine/Rendering/Renderer/Capture/RenderTargetImageFile.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"

namespace sw
{
    // 로그 접두어는 옮기기 전과 같게 둔다(로그를 읽는 스크립트와 사람이 같은 이름으로 찾는다).
    namespace
    {
        struct RenderTargetImageFileInternal
        {
            static constexpr uint8   kImageByteMax = 255;  ///< 이미지 8 비트 채널의 최댓값(흰색 · 불투명 알파)
            static constexpr float32 kSignedToUnit = 0.5f; ///< [-1, 1] 방향을 [0, 1] 색으로 옮기는 배율 · 치우침(n * 0.5 + 0.5)

            /** @brief RGBA8 을 PPM(P6: 아스키 헤더 + RGB 8bit)으로 씁니다. */
            [[nodiscard]] static bool writePpm( const AbsolutePath& outFilePath, const vector<uint8>& rgbaBytes, uint32 width, uint32 height )
            {
                StringBuilder<constant::buffer::kMax64> header;
                // PPM 헤더의 구분자는 아무 공백이면 된다. 공백만 써서 이스케이프 없이 적는다.
                header.appendFormat( "P6 %# %# 255 ", width, height );
                const size_t  pixelCount = static_cast<size_t>( width ) * height;
                vector<uint8> outBytes( header.size() + pixelCount * 3 );
                Memory::copy( outBytes.data(), header.c_str(), header.size() );
                // 크기를 한 번 잡고 포인터로 쓴다 - 픽셀마다 push_back 세 번은 Debug 의 검사 반복자로 스크린샷 한 장에 수백 ms 였다(`unpackRGBA8` 과 같다).
                uint8*       pOut = outBytes.data() + header.size();
                const uint8* pIn  = rgbaBytes.data();
                for ( size_t pixel = 0; pixel < pixelCount; ++pixel, pOut += 3, pIn += 4 )
                {
                    pOut[0] = pIn[0];
                    pOut[1] = pIn[1];
                    pOut[2] = pIn[2];
                }
                return FileUtil::writeFile( outFilePath, outBytes ).has_value();
            }

            /**
             * @brief 푼 채널 하나를 [0,1] 로 자른 8비트 값으로 바꿉니다.
             * @details 톤매핑하지 않고 자른다 — 덤프는 그 단계에 무엇이 들어 있는지 보려는 것이다. unorm8::fromFloat 는 NaN 을 0 으로 만들므로 NaN 은 눈에 띄게 흰색으로 둔다.
             */
            static uint8 toImageByte( float32 value )
            {
                return MathUtil::isNan( value ) ? kImageByteMax : unorm8::fromFloat( value ).getRaw();
            }

            /** @brief 8 비트 네 채널입니다. @p RedByte 는 R 이 놓인 바이트(RGBA 0, BGRA 2)입니다. sRGB 짝은 저장된 부호 값 그대로입니다. */
            template <uint32 RedByte>
            static float4 decodeUnorm8x4( const uint8* pTexel )
            {
                return float4{ unorm8::fromRaw( pTexel[RedByte] ).toFloat(), unorm8::fromRaw( pTexel[1] ).toFloat(), unorm8::fromRaw( pTexel[2 - RedByte] ).toFloat(), unorm8::fromRaw( pTexel[3] ).toFloat() };
            }

            static float4 decodeR8( const uint8* pTexel ) { return float4{ unorm8::fromRaw( pTexel[0] ).toFloat(), 0.0f, 0.0f, 1.0f }; }

            template <uint32 ChannelCount>
            static float4 decodeFloat32( const uint8* pTexel )
            {
                float32 arrValue[4]{ 0.0f, 0.0f, 0.0f, 1.0f };
                Memory::copy( arrValue, pTexel, ChannelCount * sizeof( float32 ) );
                return float4{ arrValue[0], arrValue[1], arrValue[2], arrValue[3] };
            }

            template <uint32 ChannelCount>
            static float4 decodeFloat16( const uint8* pTexel )
            {
                uint16 arrHalf[ChannelCount]{};
                Memory::copy( arrHalf, pTexel, sizeof( arrHalf ) );
                float32 arrValue[4]{ 0.0f, 0.0f, 0.0f, 1.0f };
                for ( uint32 channel = 0; channel < ChannelCount; ++channel )
                {
                    arrValue[channel] = half::fromBits( arrHalf[channel] ).toFloat();
                }
                return float4{ arrValue[0], arrValue[1], arrValue[2], arrValue[3] };
            }

            static float4 decodeR11G11B10( const uint8* pTexel )
            {
                uint32 packed{ 0 };
                Memory::copy( &packed, pTexel, sizeof( packed ) );
                const R11G11B10Float texel = R11G11B10Float::fromPacked( packed );
                return float4{ texel.getRed().toFloat(), texel.getGreen().toFloat(), texel.getBlue().toFloat(), 1.0f };
            }

            /** @brief R 이 낮은 자리입니다(DXGI R10G10B10A2 · Vulkan A2B10G10R10_PACK32 가 같은 배치). */
            static float4 decodeRGB10A2( const uint8* pTexel )
            {
                uint32 packed{ 0 };
                Memory::copy( &packed, pTexel, sizeof( packed ) );
                return RGB10A2::fromPacked( packed ).toFloat4();
            }

            /** @brief G버퍼 법선(옥타헤드럴 좌표)입니다. 방향으로 풀어 `n * 0.5 + 0.5` 색으로 냅니다. */
            static float4 decodeOctahedral( const uint8* pTexel )
            {
                int16 arrCoordinate[2]{};
                Memory::copy( arrCoordinate, pTexel, sizeof( arrCoordinate ) );
                const float3 direction = OctahedralNormal{ snorm16::fromRaw( arrCoordinate[0] ), snorm16::fromRaw( arrCoordinate[1] ) }.toNormal();
                return float4{ direction._x * kSignedToUnit + kSignedToUnit, direction._y * kSignedToUnit + kSignedToUnit,
                               direction._z * kSignedToUnit + kSignedToUnit, 1.0f };
            }
        };
    } // namespace

    RenderTargetImageFile::TexelDecoder RenderTargetImageFile::findTexelDecoder( RHIFormat format )
    {
        using Internal = RenderTargetImageFileInternal;
        // 푸는 형식만 적는다. 깊이 배치가 아닌 D24 · Unknown · 블록 압축은 풀지 않는다. 첨부가 되는 색 형식에 디코더가 빠지면 단위 테스트가 진다(`RenderableColorFormatsDecode`).
        switch ( format )
        {
            case RHIFormat::R8G8B8A8_UNORM:
            case RHIFormat::R8G8B8A8_UNORM_SRGB:
                return &Internal::decodeUnorm8x4<0>;
            case RHIFormat::B8G8R8A8_UNORM:
            case RHIFormat::B8G8R8A8_UNORM_SRGB:
                return &Internal::decodeUnorm8x4<2>;
            case RHIFormat::R8_UNORM:
                return &Internal::decodeR8;
            case RHIFormat::R32_FLOAT:
                return &Internal::decodeFloat32<1>;
            case RHIFormat::R32G32_FLOAT:
                return &Internal::decodeFloat32<2>;
            case RHIFormat::R32G32B32_FLOAT:
                return &Internal::decodeFloat32<3>;
            case RHIFormat::R32G32B32A32_FLOAT:
                return &Internal::decodeFloat32<4>;
            case RHIFormat::R16G16_FLOAT:
                return &Internal::decodeFloat16<2>;
            case RHIFormat::R16G16B16A16_FLOAT:
                return &Internal::decodeFloat16<4>;
            case RHIFormat::R10G10B10A2_UNORM:
                return &Internal::decodeRGB10A2;
            case RHIFormat::R11G11B10_FLOAT:
                return &Internal::decodeR11G11B10;
            case RHIFormat::R16G16_SNORM:
                return &Internal::decodeOctahedral;
            default:
                return nullptr;
        }
    }

    bool RenderTargetImageFile::unpackRGBA8( const vector<uint8>& bytes, const RHITextureMipSpan& layout, RHIFormat format, vector<uint8>& outRGBABytes )
    {
        using Internal = RenderTargetImageFileInternal;

        const TexelDecoder pDecode = findTexelDecoder( format );
        if ( pDecode == nullptr )
            return false;
        const uint32 bytesPerPixel = RHIFormatInfo::getBytesPerPixel( format );
        // 읽어 온 바이트가 행 간격 · 크기만큼 있어야 한다. 마지막 행은 행 간격의 남는 자리가 없어도 된다.
        const size_t pixelRowBytes = static_cast<size_t>( layout._width ) * bytesPerPixel;
        const bool   bEmpty        = layout._width == 0 || layout._height == 0;
        const bool   bShort        = bEmpty == false && ( layout._rowBytes < pixelRowBytes ||
                                                          bytes.size() < static_cast<size_t>( layout._height - 1 ) * layout._rowBytes + pixelRowBytes );
        if ( bShort )
            return false;

        // 크기를 한 번 잡고 포인터로 쓴다. 픽셀마다 push_back 네 번은 Debug 의 검사 반복자로 1600x900 한 장에 0.25 초였다(편집기 UI 캡처가 장마다 푼다).
        // 8 비트 색은 바이트를 옮기기만 한다(float 왕복 없음 — UI 캡처가 장마다 푸는 형식이다). 저장된 sRGB 부호 값이 그대로 이미지 파일의 값이다.
        const bool bRGBA8 = format == RHIFormat::R8G8B8A8_UNORM || format == RHIFormat::R8G8B8A8_UNORM_SRGB;
        const bool bBGRA8 = format == RHIFormat::B8G8R8A8_UNORM || format == RHIFormat::B8G8R8A8_UNORM_SRGB;
        const bool bGray  = RHIFormatInfo::getChannelCount( format ) == 1;

        outRGBABytes.resize( static_cast<size_t>( layout._width ) * layout._height * 4 );
        uint8* pOut = outRGBABytes.data();
        for ( uint32 row = 0; row < layout._height; ++row )
        {
            const uint8* pRow = bytes.data() + static_cast<size_t>( row ) * layout._rowBytes;
            for ( uint32 column = 0; column < layout._width; ++column, pOut += 4 )
            {
                const uint8* pPixel = pRow + static_cast<size_t>( column ) * bytesPerPixel;
                if ( bRGBA8 || bBGRA8 )
                {
                    pOut[0] = pPixel[bBGRA8 ? 2 : 0];
                    pOut[1] = pPixel[1];
                    pOut[2] = pPixel[bBGRA8 ? 0 : 2];
                }
                else
                {
                    const float4 value = pDecode( pPixel );
                    pOut[0]            = Internal::toImageByte( value._x );
                    pOut[1]            = bGray ? pOut[0] : Internal::toImageByte( value._y );
                    pOut[2]            = bGray ? pOut[0] : Internal::toImageByte( value._z );
                }
                pOut[3] = Internal::kImageByteMax;
            }
        }
        return true;
    }

    bool RenderTargetImageFile::writeImageFile( const vector<uint8>& bytes, const RHITextureMipSpan& layout, RHIFormat format, const AbsolutePath& outFilePath )
    {
        vector<uint8> rgbaBytes;
        if ( unpackRGBA8( bytes, layout, format, rgbaBytes ) == false )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.WriteImageFileFormatCannotWritten", "writeImageFile: format %# cannot be written as an image.", static_cast<uint32>( format ) );
            return false;
        }
        return writeRGBA8File( rgbaBytes, layout._width, layout._height, outFilePath );
    }

    bool RenderTargetImageFile::writeRGBA8File( const vector<uint8>& rgbaBytes, uint32 width, uint32 height, const AbsolutePath& outFilePath )
    {
        bool bWritten = false;
        if ( StringUtil::endsWith( outFilePath.str(), ".png", TextCase::IgnoreCase ) )
            bWritten = ImageFileWriter::writePNGRGBA8( outFilePath, rgbaBytes, width, height );
        else
            bWritten = RenderTargetImageFileInternal::writePpm( outFilePath, rgbaBytes, width, height );
        if ( bWritten == false )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.WriteImageFileCouldNotWrite", "writeImageFile: could not write %#.", string( outFilePath.str() ).c_str() );
            return false;
        }
        SW_LOG_INFO_ID( "FrameRenderer.Screenshot", "Screenshot: %#×%# -> %#", width, height, string( outFilePath.str() ).c_str() );
        return true;
    }
} // namespace sw
