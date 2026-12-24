#include "pch.h"

#include "Engine/Rendering/Renderer/Capture/RenderTargetImageFile.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/WallClock.h"

#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Rendering/Graphics/Debug/RenderTargetInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"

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
            return FileUtil::writeFile( outFilePath, outBytes ).has_value();
        }

        /** @brief 이미지 8 비트 채널의 최댓값(흰색 · 불투명 알파)입니다. */
        constexpr uint8 kImageByteMax = 255;

        /**
         * @brief 푼 채널 하나를 [0,1] 로 자른 8비트 값으로 바꿉니다.
         * @details 톤매핑하지 않고 자른다 — 덤프는 그 단계에 무엇이 들어 있는지 보려는 것이다. unorm8::fromFloat 는 NaN 을 0 으로 만들므로 NaN 은 눈에 띄게 흰색으로 둔다.
         */
        uint8 toImageByte( float32 value )
        {
            return MathUtil::isNan( value ) ? kImageByteMax : unorm8::fromFloat( value ).getRaw();
        }
    } // namespace
} // namespace sw

namespace sw
{
    bool RenderTargetImageFile::unpackRGBA8( const vector<uint8>& bytes, const RHITextureMipSpan& layout, RHIFormat format, vector<uint8>& outRGBABytes )
    {
        const RenderTargetReadback::TexelDecoder pDecode = RenderTargetReadback::findTexelDecoder( format );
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
                    pOut[0]            = toImageByte( value._x );
                    pOut[1]            = bGray ? pOut[0] : toImageByte( value._y );
                    pOut[2]            = bGray ? pOut[0] : toImageByte( value._z );
                }
                pOut[3] = kImageByteMax;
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
        return ProcessRoots::get()._output.join( constant::path::kScreenshotsFolder ).join( fileName.view() );
    }

    AbsolutePath RenderTargetImageFile::reserveScreenshotPath()
    {
        // 같은 초의 두 번째 사진(같은 프로세스든 다른 프로세스든)이 앞 사진을 덮지 않게 이름을 먼저 잡는다(`-2` …).
        const AbsolutePath path = makeScreenshotPath( WallClock::getLocalCalendarNow() );
        return FileUtil::reserveUniquePath( path.removeExtension(), PathText::getExtension( path.str() ), FileEntryKind::File );
    }
} // namespace sw
