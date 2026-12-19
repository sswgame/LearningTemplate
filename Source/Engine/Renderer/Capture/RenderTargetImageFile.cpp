#include "pch.h"

#include "Engine/Renderer/Capture/RenderTargetImageFile.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/WallClock.h"

#include "Engine/Asset/Image/ImageFileWriter.h"
#include "Engine/Graphics/RHI/RHIFormatInfo.h"

namespace sw
{
    // 로그 접두어는 옮기기 전과 같게 둔다(로그를 읽는 스크립트와 사람이 같은 이름으로 찾는다).
    namespace
    {
        /** @brief RGBA8 을 PPM(P6: 아스키 헤더 + RGB 8bit)으로 씁니다. */
        [[nodiscard]] bool writePpm( const AbsolutePath& outFilePath, const vector<uint8>& rgbaBytes, uint32 width, uint32 height )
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
            return FileUtil::writeFile( outFilePath, outBytes.data(), outBytes.size() ).has_value();
        }

        /**
         * @brief IEEE half(16비트) 한 채널을 [0,1] 로 자른 8비트 값으로 바꿉니다.
         * @details 톤매핑하지 않고 자른다 — 덤프는 그 단계에 무엇이 들어 있는지 보려는 것이다.
         */
        uint8 halfToUnorm8( uint16 bits )
        {
            constexpr uint16 kHalfSignBit = static_cast<uint16>( 1u << 15u );
            const half       value        = half::fromBits( bits );
            if ( ( bits & kHalfSignBit ) != 0u )
                return 0; // 음수(-0 · 음의 NaN 포함)는 0으로 자른다.
            if ( value.isFinite() == false )
                return unorm8::fromFloat( 1.0f ).getRaw(); // Inf 나 NaN 은 눈에 띄게 흰색으로 둔다. unorm8::fromFloat 는 NaN 을 0 으로 만들어 따로 가른다.
            return unorm8::fromFloat( value.toFloat() ).getRaw();
        }

        /** @brief 형식 하나를 RGBA8 로 푸는 방법입니다. */
        enum class UnpackLayout : uint8
        {
            None,      ///< 풀지 않는다(깊이 · 블록 압축 · Unknown)
            GrayFloat, ///< R32_FLOAT 를 회색으로
            GrayByte,  ///< R8 을 회색으로
            Octahedral,
            Half4,
            RGBA8,
            BGRA8,
            RGB10A2, ///< 10 비트 채널을 8 비트로 줄인다. HDR10 백버퍼는 PQ 부호 값 그대로다(견줌용, 톤 매핑 없음)
            RawBytes ///< 앞 세 바이트를 그대로 보인다(색으로 풀지 않은 디버그 보기)
        };

        /** @brief @p format 을 푸는 방법입니다. default 를 두지 않아 RHIFormat 에 열거자가 늘면 -Werror=switch 로 컴파일이 멈춘다. */
        constexpr UnpackLayout findUnpackLayout( RHIFormat format )
        {
            switch ( format )
            {
                case RHIFormat::R32_FLOAT:
                    return UnpackLayout::GrayFloat;
                case RHIFormat::R8_UNORM:
                    return UnpackLayout::GrayByte;
                case RHIFormat::R16G16_SNORM:
                    return UnpackLayout::Octahedral;
                case RHIFormat::R16G16B16A16_FLOAT:
                    return UnpackLayout::Half4;
                case RHIFormat::R8G8B8A8_UNORM:
                case RHIFormat::R8G8B8A8_UNORM_SRGB:
                    return UnpackLayout::RGBA8; // sRGB 짝은 바이트가 같다. 저장된 sRGB 부호 값이 그대로 이미지 파일의 값이다
                case RHIFormat::B8G8R8A8_UNORM:
                case RHIFormat::B8G8R8A8_UNORM_SRGB:
                    return UnpackLayout::BGRA8;
                case RHIFormat::R32G32B32_FLOAT:
                case RHIFormat::R32G32_FLOAT:
                case RHIFormat::R32G32B32A32_FLOAT:
                case RHIFormat::R16G16_FLOAT:
                    return UnpackLayout::RawBytes;
                case RHIFormat::R10G10B10A2_UNORM:
                    return UnpackLayout::RGB10A2;
                case RHIFormat::D24_UNORM_S8_UINT:
                case RHIFormat::Unknown:
                case RHIFormat::BC1_UNORM:
                case RHIFormat::BC2_UNORM:
                case RHIFormat::BC3_UNORM:
                case RHIFormat::BC4_UNORM:
                case RHIFormat::BC5_UNORM:
                case RHIFormat::BC7_UNORM:
                case RHIFormat::BC6H_UF16:
                case RHIFormat::ASTC_4x4_UNORM:
                case RHIFormat::ETC2_RGBA8_UNORM:
                case RHIFormat::EAC_R11_UNORM:
                case RHIFormat::EAC_RG11_UNORM:
                case RHIFormat::BC1_UNORM_SRGB:
                case RHIFormat::BC2_UNORM_SRGB:
                case RHIFormat::BC3_UNORM_SRGB:
                case RHIFormat::BC7_UNORM_SRGB:
                case RHIFormat::ASTC_4x4_UNORM_SRGB:
                case RHIFormat::ETC2_RGBA8_UNORM_SRGB:
                case RHIFormat::Count:
                    return UnpackLayout::None;
            }
            return UnpackLayout::None;
        }

        /** @brief 그 방법이 한 픽셀에서 읽는 바이트 수입니다. */
        constexpr uint32 getMinBytesPerPixel( UnpackLayout unpackLayout )
        {
            switch ( unpackLayout )
            {
                case UnpackLayout::None:
                case UnpackLayout::GrayByte:
                    return 1;
                case UnpackLayout::RawBytes:
                    return 3;
                case UnpackLayout::GrayFloat:
                case UnpackLayout::Octahedral:
                case UnpackLayout::RGBA8:
                case UnpackLayout::BGRA8:
                case UnpackLayout::RGB10A2:
                    return 4;
                case UnpackLayout::Half4:
                    return 6;
            }
            return 4;
        }
    } // namespace
} // namespace sw

namespace sw
{
    bool RenderTargetImageFile::unpackRGBA8( const vector<uint8>& bytes, const RHITextureMipSpan& layout, RHIFormat format, vector<uint8>& outRGBABytes )
    {
        const uint32       bytesPerPixel = RHIFormatInfo::getBytesPerPixel( format );
        const UnpackLayout unpackLayout  = findUnpackLayout( format );
        if ( unpackLayout == UnpackLayout::None || bytesPerPixel < getMinBytesPerPixel( unpackLayout ) )
            return false;
        // 읽어 온 바이트가 행 간격 · 크기만큼 있어야 한다. 마지막 행은 행 간격의 남는 자리가 없어도 된다.
        const size_t pixelRowBytes = static_cast<size_t>( layout._width ) * bytesPerPixel;
        const bool   bEmpty        = layout._width == 0 || layout._height == 0;
        const bool   bShort        = bEmpty == false && ( layout._rowBytes < pixelRowBytes ||
                                                 bytes.size() < static_cast<size_t>( layout._height - 1 ) * layout._rowBytes + pixelRowBytes );
        if ( bShort )
            return false;

        // 크기를 한 번 잡고 포인터로 쓴다. 픽셀마다 push_back 네 번은 Debug 의 검사 반복자로 1600x900 한 장에 0.25 초였다(편집기 UI 캡처가 장마다 푼다).
        // 원본 바이트는 정렬을 보장하지 않으므로 여러 바이트 값은 Memory::copy 로 읽는다.
        outRGBABytes.resize( static_cast<size_t>( layout._width ) * layout._height * 4 );
        uint8* pOut = outRGBABytes.data();
        for ( uint32 row = 0; row < layout._height; ++row )
        {
            const uint8* pRow = bytes.data() + static_cast<size_t>( row ) * layout._rowBytes;
            for ( uint32 column = 0; column < layout._width; ++column, pOut += 4 )
            {
                const uint8* pPixel = pRow + static_cast<size_t>( column ) * bytesPerPixel;
                switch ( unpackLayout )
                {
                    case UnpackLayout::GrayFloat:
                    {
                        float32 value = 0.0f;
                        Memory::copy( &value, pPixel, sizeof( value ) );
                        pOut[0] = pOut[1] = pOut[2] = unorm8::fromFloat( value ).getRaw();
                        break;
                    }
                    case UnpackLayout::GrayByte:
                    {
                        pOut[0] = pOut[1] = pOut[2] = pPixel[0];
                        break;
                    }
                    case UnpackLayout::Octahedral:
                    {
                        // G버퍼 법선(옥타헤드럴 좌표)은 방향으로 풀어 `xyz * 0.5 + 0.5` 색으로 낸다.
                        int16 arrCoordinate[2]{};
                        Memory::copy( arrCoordinate, pPixel, sizeof( arrCoordinate ) );
                        const float3 direction = OctahedralNormal{ snorm16::fromRaw( arrCoordinate[0] ), snorm16::fromRaw( arrCoordinate[1] ) }.toNormal();
                        pOut[0]                = unorm8::fromFloat( direction._x * 0.5f + 0.5f ).getRaw();
                        pOut[1]                = unorm8::fromFloat( direction._y * 0.5f + 0.5f ).getRaw();
                        pOut[2]                = unorm8::fromFloat( direction._z * 0.5f + 0.5f ).getRaw();
                        break;
                    }
                    case UnpackLayout::Half4:
                    {
                        uint16 arrHalf[3]{};
                        Memory::copy( arrHalf, pPixel, sizeof( arrHalf ) );
                        for ( uint32 channel = 0; channel < 3; ++channel )
                        {
                            pOut[channel] = halfToUnorm8( arrHalf[channel] );
                        }
                        break;
                    }
                    case UnpackLayout::RGB10A2:
                    {
                        uint32 packed = 0;
                        Memory::copy( &packed, pPixel, sizeof( packed ) );
                        const float4 color = RGB10A2::fromPacked( packed ).toFloat4();
                        pOut[0]            = unorm8::fromFloat( color._x ).getRaw();
                        pOut[1]            = unorm8::fromFloat( color._y ).getRaw();
                        pOut[2]            = unorm8::fromFloat( color._z ).getRaw();
                        break;
                    }
                    case UnpackLayout::BGRA8:
                    {
                        pOut[0] = pPixel[2];
                        pOut[1] = pPixel[1];
                        pOut[2] = pPixel[0];
                        break;
                    }
                    case UnpackLayout::RGBA8:
                    case UnpackLayout::RawBytes:
                    case UnpackLayout::None:
                    {
                        pOut[0] = pPixel[0];
                        pOut[1] = pPixel[1];
                        pOut[2] = pPixel[2];
                        break;
                    }
                }
                pOut[3] = 255;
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
            bWritten = writePpm( outFilePath, rgbaBytes, width, height );
        if ( bWritten == false )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.WriteImageFileCouldNotWrite", "writeImageFile: could not write %#.", string( outFilePath.str() ).c_str() );
            return false;
        }
        SW_LOG_INFO_ID( "FrameRenderer.Screenshot", "Screenshot: %#×%# -> %#", width, height, string( outFilePath.str() ).c_str() );
        return true;
    }

    AbsolutePath RenderTargetImageFile::makeScreenshotPath( const LocalCalendarTime& localTime )
    {
        utf8 arrFileName[LocalCalendarTime::kFileNameTextLength + 1];
        localTime.writeFileNameText( arrFileName );
        StringBuilder<constant::buffer::kMax32> fileName;
        fileName.appendFormat( "%#.png", arrFileName );
        return ProcessRoots::get()._saved.join( kScreenshotFolderName ).join( fileName.view() );
    }

    AbsolutePath RenderTargetImageFile::makeScreenshotPathNow()
    {
        // 같은 초의 두 번째 사진(같은 프로세스든 다른 프로세스든)이 앞 사진을 덮지 않게 이름을 먼저 잡는다(`-2` …).
        const AbsolutePath path = makeScreenshotPath( WallClock::getLocalCalendarNow() );
        return FileUtil::reserveUniquePath( path.removeExtension(), PathText::getExtension( path.str() ), FileEntryKind::File );
    }
} // namespace sw
