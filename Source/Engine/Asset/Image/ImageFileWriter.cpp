#include "pch.h"

#include "Engine/Asset/Image/ImageFileWriter.h"

#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/StringUtil.h"

#include "Engine/Asset/Image/DDSFormat.h"
#include "Engine/Asset/Image/DDSLoader.h"
#include "Engine/Compression/CompressionCodecInfo.h"

namespace sw
{
    namespace
    {
        struct ImageFileWriterInternal
        {
            static constexpr uint32 kDXGIR8G8B8A8Unorm = 28;
            /** @brief PNG 의 deflate 레벨입니다 - 캡처는 자주 쓰고 크기보다 시간이 중요하다(zlib `Z_BEST_SPEED`). */
            static constexpr int32 kPNGDeflateLevel = 1;

            static void appendUint32Be( vector<uint8>& inoutBytes, uint32 value )
            {
                for ( int32 shift = 24; shift >= 0; shift -= 8 )
                {
                    inoutBytes.push_back( static_cast<uint8>( ( value >> shift ) & 0xFFu ) );
                }
            }

            /** @brief PNG 청크 하나(길이 · 종류 · 내용 · CRC)를 붙입니다. CRC 는 종류 + 내용에 걸고, 붙인 자리에서 바로 센다(사본을 만들지 않는다). */
            static void appendChunk( vector<uint8>& inoutBytes, const utf8* pType, const vector<uint8>& dataBytes )
            {
                appendUint32Be( inoutBytes, static_cast<uint32>( dataBytes.size() ) );
                const size_t typeOffset = inoutBytes.size();
                inoutBytes.insert( inoutBytes.end(), pType, pType + 4 );
                inoutBytes.insert( inoutBytes.end(), dataBytes.begin(), dataBytes.end() );
                appendUint32Be( inoutBytes, Hash::compute<HashAlgorithm::CRC32>( inoutBytes.data() + typeOffset, inoutBytes.size() - typeOffset ) );
            }

            static bool isSizeValid( const vector<uint8>& rgbaBytes, uint32 width, uint32 height )
            {
                return width > 0 && height > 0 && rgbaBytes.size() >= static_cast<size_t>( width ) * height * 4u;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool ImageFileWriter::writeDDSRGBA8( const AbsolutePath& path, const vector<uint8>& rgbaBytes, uint32 width, uint32 height )
    {
        using Internal = ImageFileWriterInternal;
        if ( Internal::isSizeValid( rgbaBytes, width, height ) == false )
            return false;
        const vector<uint8> payload( rgbaBytes.begin(), rgbaBytes.begin() + static_cast<ptrdiff_t>( static_cast<size_t>( width ) * height * 4u ) );
        return writeDDS( path, payload, width, height, 1, Internal::kDXGIR8G8B8A8Unorm );
    }

    bool ImageFileWriter::writeDDS( const AbsolutePath& path, const vector<uint8>& payload, uint32 width, uint32 height, uint32 mipCount, uint32 dxgiFormat )
    {
        // 행 · 밉 0 바이트와 픽셀 바이트 전체는 로더와 같은 블록 표로 셈한다. 표에 없는 형식이나 길이가 다른 사슬은 로더가 거절할 파일이라 쓰지 않는다.
        const optional<DDSFormatSize> formatSize = DDSFormat::findFormatSize( dxgiFormat );
        const bool                    bEmptySize = width == 0 || height == 0 || mipCount == 0;
        if ( formatSize.has_value() == false || bEmptySize )
        {
            SW_LOG_ERROR_ID( "ImageFileWriter.InvalidDDS", "DDS '%#': DXGI format %# at %# x %# with %# mips cannot be written (unknown format or empty size)", path.c_str(), dxgiFormat, width,
                             height, mipCount );
            return false;
        }
        DDSHeaderInfo info;
        info._width      = width;
        info._height     = height;
        info._mipCount   = mipCount;
        info._dxgiFormat = dxgiFormat;
        info._formatSize = *formatSize;
        if ( payload.size() != info.computePayloadBytes() )
        {
            SW_LOG_ERROR_ID( "ImageFileWriter.DDSPayloadSize", "DDS '%#': payload is %# bytes but DXGI format %# at %# x %#, %# mips needs %# bytes", path.c_str(), payload.size(), dxgiFormat,
                             width, height, mipCount, info.computePayloadBytes() );
            return false;
        }

        const bool    bCompressed = formatSize->_blockWidth > 1;
        DDSFileHeader header{};
        header._size                = DDSFormat::kHeaderSize;
        header._flags               = DDSFormat::kHeaderFlagsRequired | ( bCompressed ? DDSFormat::kHeaderFlagLinearSize : DDSFormat::kHeaderFlagPitch );
        header._height              = height;
        header._width               = width;
        header._pitchOrLinearSize   = bCompressed ? static_cast<uint32>( info.computeMipBytes( 0 ) ) : width * formatSize->_blockBytes;
        header._mipMapCount         = mipCount;
        header._pixelFormat._size   = DDSFormat::kPixelFormatSize;
        header._pixelFormat._flags  = DDSFormat::kPixelFormatFourCCFlag;
        header._pixelFormat._fourCC = DDSFormat::kDx10FourCC;
        header._caps                = DDSFormat::kCapsTexture;
        // 밉 수 칸만 적고 표지를 끄면 DirectXTex · 포토샵 같은 바깥 도구는 밉 0 하나로 읽는다.
        if ( mipCount > 1 )
        {
            header._flags |= DDSFormat::kHeaderFlagMipMapCount;
            header._caps |= DDSFormat::kCapsComplex | DDSFormat::kCapsMipMap;
        }
        DDSHeaderDxt10 dxt10{};
        dxt10._dxgiFormat = dxgiFormat;
        dxt10._dimension  = DDSFormat::kDx10DimensionTexture2D;
        dxt10._arraySize  = 1;

        vector<uint8> bytes;
        bytes.reserve( sizeof( uint32 ) + sizeof( header ) + sizeof( dxt10 ) + payload.size() );
        ByteOrderCodec::appendUint32( bytes, DDSFormat::kMagic );
        const uint8* const pHeader = reinterpret_cast<const uint8*>( &header );
        bytes.insert( bytes.end(), pHeader, pHeader + sizeof( header ) );
        const uint8* const pDxt10 = reinterpret_cast<const uint8*>( &dxt10 );
        bytes.insert( bytes.end(), pDxt10, pDxt10 + sizeof( dxt10 ) );
        bytes.insert( bytes.end(), payload.begin(), payload.end() );
        if ( FileUtil::writeFile( path, bytes.data(), bytes.size() ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "ImageFileWriter.FailedWriteDDS", "Failed to write DDS '%#'", path.c_str() );
            return false;
        }
        return true;
    }

    void ImageFileWriter::encodePNGRGBA8( const vector<uint8>& rgbaBytes, uint32 width, uint32 height, vector<uint8>& outBytes )
    {
        using Internal = ImageFileWriterInternal;
        outBytes.clear();
        if ( Internal::isSizeValid( rgbaBytes, width, height ) == false )
            return;
        static constexpr uint8 kArrSignature[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
        outBytes.insert( outBytes.end(), kArrSignature, kArrSignature + 8 );

        vector<uint8> headerBytes;
        Internal::appendUint32Be( headerBytes, width );
        Internal::appendUint32Be( headerBytes, height );
        headerBytes.push_back( 8 ); // 채널당 비트
        headerBytes.push_back( 6 ); // RGBA
        headerBytes.push_back( 0 ); // 압축 방식(deflate)
        headerBytes.push_back( 0 ); // 필터 방식
        headerBytes.push_back( 0 ); // 비월 없음
        Internal::appendChunk( outBytes, "IHDR", headerBytes );

        // 원본 줄: 행마다 필터 바이트(0 = 없음) + RGBA.
        const size_t  rowBytes = static_cast<size_t>( width ) * 4u;
        vector<uint8> rawBytes;
        rawBytes.reserve( ( rowBytes + 1 ) * height );
        for ( uint32 row = 0; row < height; ++row )
        {
            rawBytes.push_back( 0 );
            const uint8* pRow = rgbaBytes.data() + row * rowBytes;
            rawBytes.insert( rawBytes.end(), pRow, pRow + rowBytes );
        }

        // IDAT 는 zlib 스트림(머리 · deflate · Adler-32)이다 - 엔진의 zlib 코덱을 속도 우선 레벨로 쓴다. 예전의 압축 없는 저장 블록은 1600x900 캡처가 5.7 MB 였고
        // 바이트마다 Adler 를 세느라 Debug 에서 장마다 1.4 초가 들어 편집기 UI 캡처 시나리오 시간의 대부분이었다.
        ZlibCompressionCodec codec;
        vector<uint8>        zlibBytes( codec.compressBound( rawBytes.size() ) );
        size_t               compressedSize{ 0 };
        if ( codec.compress( rawBytes.data(), rawBytes.size(), zlibBytes.data(), zlibBytes.size(), compressedSize, Internal::kPNGDeflateLevel ) == false )
        {
            outBytes.clear(); // 코덱이 까닭을 남긴다 - 빈 결과는 쓰는 쪽이 실패로 받는다
            return;
        }
        zlibBytes.resize( compressedSize );
        Internal::appendChunk( outBytes, "IDAT", zlibBytes );
        Internal::appendChunk( outBytes, "IEND", vector<uint8>{} );
    }

    bool ImageFileWriter::writePNGRGBA8( const AbsolutePath& path, const vector<uint8>& rgbaBytes, uint32 width, uint32 height )
    {
        vector<uint8> bytes;
        encodePNGRGBA8( rgbaBytes, width, height, bytes );
        if ( bytes.empty() )
            return false;
        if ( FileUtil::writeFile( path, bytes.data(), bytes.size() ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "ImageFileWriter.FailedWritePNG", "Failed to write PNG '%#'", path.c_str() );
            return false;
        }
        return true;
    }
} // namespace sw
