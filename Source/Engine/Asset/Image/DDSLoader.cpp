#include "pch.h"

#include "Engine/Asset/Image/DDSLoader.h"

#include "Core/File/FileUtil.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Serialization/LittleEndianUtil.h"

#include "Engine/Asset/Image/DDSFormat.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Foundation/EngineSubsystems.h"

namespace sw
{
    namespace
    {

        // DXT 계열 FourCC 코드
        constexpr uint32 kFourCC_DXT1 = LittleEndianUtil::makeFourCC( "DXT1" );
        constexpr uint32 kFourCC_DXT2 = LittleEndianUtil::makeFourCC( "DXT2" );
        constexpr uint32 kFourCC_DXT3 = LittleEndianUtil::makeFourCC( "DXT3" );
        constexpr uint32 kFourCC_DXT4 = LittleEndianUtil::makeFourCC( "DXT4" );
        constexpr uint32 kFourCC_DXT5 = LittleEndianUtil::makeFourCC( "DXT5" );
        constexpr uint32 kFourCC_ATI1 = LittleEndianUtil::makeFourCC( "ATI1" );
        constexpr uint32 kFourCC_BC4U = LittleEndianUtil::makeFourCC( "BC4U" );
        constexpr uint32 kFourCC_ATI2 = LittleEndianUtil::makeFourCC( "ATI2" );
        constexpr uint32 kFourCC_BC5U = LittleEndianUtil::makeFourCC( "BC5U" );

        // D3DFMT 열거값이 그대로 들어앉은 FourCC — 네 글자 코드가 아니다.
        // D3D9 시절 DDS 라이터는 부동소수점 포맷에 네 글자 이름을 주지 않고 `D3DFORMAT` 의 정수를
        // dwFourCC 에 밀어 넣었다. 그래서 값이 0x71 같은 작은 수로 보인다. 이 저장소의 임포터는 DX10 머리를 쓰므로
        // 이 모양은 밖에서 들여온 DDS 에만 있다(`DDSLoaderTest.LegacyHeadersMapToDXGIFormats`).
        constexpr uint32 kD3dFmt_R16F          = 111;
        constexpr uint32 kD3dFmt_G16R16F       = 112;
        constexpr uint32 kD3dFmt_A16B16G16R16F = 113;
        constexpr uint32 kD3dFmt_R32F          = 114;
        constexpr uint32 kD3dFmt_G32R32F       = 115;
        constexpr uint32 kD3dFmt_A32B32G32R32F = 116;

        // 매핑하는 DXGI 포맷
        constexpr uint32 kDXGIFormatBC1Unorm          = 71;
        constexpr uint32 kDXGIFormatBC2Unorm          = 74;
        constexpr uint32 kDXGIFormatBC3Unorm          = 77;
        constexpr uint32 kDXGIFormatBC4Unorm          = 80;
        constexpr uint32 kDXGIFormatBC5Unorm          = 83;
        constexpr uint32 kDXGIFormatR8G8B8A8Unorm     = 28;
        constexpr uint32 kDXGIFormatB8G8R8A8Unorm     = 87;
        constexpr uint32 kDXGIFormatB8G8R8A8UnormSRGB = 91;
        constexpr uint32 kDXGIFormatB8G8R8X8Unorm     = 88;
        constexpr uint32 kDXGIFormatR32G32B32A32Float = 2;
        constexpr uint32 kDXGIFormatR16G16B16A16Float = 10;
        constexpr uint32 kDXGIFormatR32G32Float       = 16;
        constexpr uint32 kDXGIFormatR16G16Float       = 34;
        constexpr uint32 kDXGIFormatR32Float          = 41;
        constexpr uint32 kDXGIFormatR16Float          = 54;

        // DXGI_FORMAT_UNKNOWN. 어떤 이미지도 이 포맷일 수 없으므로 "못 알아봤다" 의 표시로 쓴다.
        constexpr uint32 kDXGIFormatUnknown = 0;

#pragma pack( push, 1 )
        struct DDSPixelFormatHeader
        {
            uint32 _size;
            uint32 _flags;
            uint32 _fourCC;
            uint32 _rgbBitCount;
            uint32 _rBitMask;
            uint32 _gBitMask;
            uint32 _bBitMask;
            uint32 _aBitMask;
        };

        struct DDSFileHeader
        {
            uint32               _size;
            uint32               _flags;
            uint32               _height;
            uint32               _width;
            uint32               _pitchOrLinearSize;
            uint32               _depth;
            uint32               _mipMapCount;
            uint32               _arrReserved1[11];
            DDSPixelFormatHeader _pixelFormat;
            uint32               _caps;
            uint32               _caps2;
            uint32               _caps3;
            uint32               _caps4;
            uint32               _reserved2;
        };

        struct DDSHeaderDxt10
        {
            uint32 _dxgiFormat;
            uint32 _dimension;
            uint32 _miscFlag;
            uint32 _arraySize;
            uint32 _miscFlags2;
        };
#pragma pack( pop )

        struct DDSLoaderInternal
        {
            /** @brief FourCC 코드 하나가 가리키는 DXGI 포맷의 표입니다. 가리키는 번호는 모두 `DDSFormat::kArrFormatRow` 에 있다(아래 static_assert). */
            static constexpr DDSLegacyFourCC kArrFourCCRow[] = {
                {         kFourCC_DXT1,          kDXGIFormatBC1Unorm},
                {         kFourCC_DXT2,          kDXGIFormatBC2Unorm},
                {         kFourCC_DXT3,          kDXGIFormatBC2Unorm},
                {         kFourCC_DXT4,          kDXGIFormatBC3Unorm},
                {         kFourCC_DXT5,          kDXGIFormatBC3Unorm},
                {         kFourCC_ATI1,          kDXGIFormatBC4Unorm},
                {         kFourCC_BC4U,          kDXGIFormatBC4Unorm},
                {         kFourCC_ATI2,          kDXGIFormatBC5Unorm},
                {         kFourCC_BC5U,          kDXGIFormatBC5Unorm},
                {         kD3dFmt_R16F,          kDXGIFormatR16Float},
                {      kD3dFmt_G16R16F,       kDXGIFormatR16G16Float},
                {kD3dFmt_A16B16G16R16F, kDXGIFormatR16G16B16A16Float},
                {         kD3dFmt_R32F,          kDXGIFormatR32Float},
                {      kD3dFmt_G32R32F,       kDXGIFormatR32G32Float},
                {kD3dFmt_A32B32G32R32F, kDXGIFormatR32G32B32A32Float},
            };

            /** @brief 압축 계열 FourCC 와 D3DFMT 정수 코드를 DXGI 포맷으로 바꿉니다. 모르는 코드는 `kDXGIFormatUnknown`(호출한 쪽의 포맷 검사가 실패로 끝낸다)입니다. */
            static uint32 findDXGIFormatOfFourCC( uint32 fourCC )
            {
                for ( const DDSLegacyFourCC& row : kArrFourCCRow )
                {
                    if ( row._fourCC == fourCC )
                        return row._dxgiFormat;
                }
                return kDXGIFormatUnknown;
            }

            /**
             * @brief 옛 머리의 비트 수 · 채널 마스크가 가리키는 DXGI 포맷의 표입니다. 마스크는 다섯 칸이 모두 같아야 맞는다(비슷한 모양을 어림하지 않는다).
             * @details 가리키는 번호는 모두 `DDSFormat::kArrFormatRow` 에 있다(아래 static_assert). 알파 마스크가 0 인 RGB 순서는 X 채널 형식이 DXGI 에 없어
             *          R8G8B8A8 로 읽는다(알파 바이트는 그 파일이 쓴 값이다).
             */
            static constexpr DDSLegacyRGBMask kArrRGBMaskRow[] = {
                {32, 0x000000FF, 0x0000FF00, 0x00FF0000, 0xFF000000, kDXGIFormatR8G8B8A8Unorm},
                {32, 0x000000FF, 0x0000FF00, 0x00FF0000, 0x00000000, kDXGIFormatR8G8B8A8Unorm},
                {32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000, kDXGIFormatB8G8R8A8Unorm},
                {32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0x00000000, kDXGIFormatB8G8R8X8Unorm},
            };

            /**
             * @brief 옛 머리의 RGB 마스크를 DXGI 포맷으로 바꿉니다. 표에 없는 모양은 `kDXGIFormatUnknown` 입니다.
             * @details BGRA 계열이면 호출한 쪽이 포맷으로 `_bIsBgra` 를 켠다(`bBgraFormat`) — 여기서 따로 정하지 않는다.
             */
            static uint32 findDXGIFormatOfRGBMasks( const DDSPixelFormatHeader& pixelFormat )
            {
                for ( const DDSLegacyRGBMask& row : kArrRGBMaskRow )
                {
                    const bool bSame = row._bitCount == pixelFormat._rgbBitCount && row._rMask == pixelFormat._rBitMask && row._gMask == pixelFormat._gBitMask &&
                                       row._bMask == pixelFormat._bBitMask && row._aMask == pixelFormat._aBitMask;
                    if ( bSame )
                        return row._dxgiFormat;
                }
                return kDXGIFormatUnknown;
            }

            /** @brief 너비 · 높이 · 깊이 중 가장 큰 변을 1 까지 반씩 줄인 밉 수(온전한 밉 사슬의 길이)입니다. */
            static uint32 computeFullMipCount( uint32 width, uint32 height, uint32 depth )
            {
                uint32 extent   = width > height ? width : height;
                extent          = extent > depth ? extent : depth;
                uint32 mipCount = 1;
                while ( extent > 1 )
                {
                    extent >>= 1;
                    ++mipCount;
                }
                return mipCount;
            }

            /**
             * @brief 머리가 적을 수 있는 크기의 상한입니다. D3D11 · D3D12 하드웨어 한도(2D 변 16384, 3D 변 2048, 배열 층 2048)이고 DirectXTex DDSTextureLoader 도 이 값으로 거른다.
             * @details 이보다 큰 머리는 깨진 파일이다. 이 한도 안에서는 바이트 셈이 64 비트를 넘지 않는다.
             */
            static constexpr uint32 kMaxExtent2D   = 16384;
            static constexpr uint32 kMaxExtent3D   = 2048;
            static constexpr uint32 kMaxLayerCount = 2048;
            /// @brief 셀 수 없는(64 비트를 넘는) 바이트 수입니다. 어떤 버퍼 길이와도 같지 않아 크기 견주기가 거절한다.
            static constexpr uint64 kOverflowBytes = ~uint64{ 0 };

            /** @brief 층 하나의 밉 사슬이 차지하는 바이트입니다(밉마다 블록 수 × 블록 바이트 × 그 밉의 깊이). 넘치면 `kOverflowBytes` 입니다. */
            static uint64 computeLayerBytes( const DDSFormatSize& size, uint32 width, uint32 height, uint32 depth, uint32 mipCount )
            {
                uint64 total = 0;
                for ( uint32 mip = 0; mip < mipCount; ++mip )
                {
                    const uint64 mipWidth  = ( width >> mip ) > 0 ? ( width >> mip ) : 1;
                    const uint64 mipHeight = ( height >> mip ) > 0 ? ( height >> mip ) : 1;
                    const uint64 mipDepth  = ( depth >> mip ) > 0 ? ( depth >> mip ) : 1;
                    const uint64 blocksX   = ( mipWidth + size._blockWidth - 1 ) / size._blockWidth;
                    const uint64 blocksY   = ( mipHeight + size._blockHeight - 1 ) / size._blockHeight;
                    uint64       mipBytes  = 0;
                    if ( ByteReader::tryMultiplyCounts( { blocksX, blocksY, size._blockBytes, mipDepth }, mipBytes ) == false || mipBytes > kOverflowBytes - total )
                        return kOverflowBytes;
                    total += mipBytes;
                }
                return total;
            }

            /** @brief 옛 머리 표 둘이 가리키는 번호가 모두 크기 표에 있는지입니다 — 없으면 알아본 머리를 크기 셈에서 거절한다. */
            static constexpr bool isEveryLegacyFormatSized()
            {
                for ( const DDSLegacyFourCC& row : kArrFourCCRow )
                {
                    if ( DDSFormat::findRow( row._dxgiFormat ) == nullptr )
                        return false;
                }
                for ( const DDSLegacyRGBMask& row : kArrRGBMaskRow )
                {
                    if ( DDSFormat::findRow( row._dxgiFormat ) == nullptr )
                        return false;
                }
                return true;
            }
        };
        static_assert( DDSLoaderInternal::isEveryLegacyFormatSized(), "a legacy FourCC or RGB mask row points at a DXGI number that DDSFormat::kArrFormatRow does not list" );
    } // namespace

    bool DDSLoader::loadFromAsset( const AssetID& assetID, DDSImageData& outImage )
    {
        const string_view relativePath = assetID.view();
        // 이 호스트(전용 서버)의 패키지에 없는 종류다 — 없는 것으로 치고 오류를 남기지 않는다(AssetPaths::setHostTarget).
        if ( engine::getSubsystem<AssetPaths>().isExcludedForHost( relativePath ) )
            return false;
        vector<uint8> bytes;
        if ( AssetIO::readBinaryAsset( assetID, bytes ) == false || bytes.empty() )
        {
            SW_LOG_ERROR_ID( "DDS.ReadFailed", "Failed to read DDS asset: %#", relativePath );
            return false;
        }

        return loadFromMemory( bytes.data(), bytes.size(), outImage );
    }

    bool DDSLoader::loadFromMemory( const uint8* pBuffer, size_t bufferSize, DDSImageData& outImage )
    {
        // 실패는 출력에 아무것도 남기지 않는다. 나가는 길이 여섯 군데인데 그중 넷은 크기를
        // 이미 채운 뒤에 있다. 그래서 여기서 비우고, 파싱은 지역 변수에 한 뒤 성공했을 때만
        // 옮긴다. "실패 경로마다 잊지 말고 비우기" 를 사람이 지키는 대신 구조로 못 박는다.
        outImage = DDSImageData{};

        const expected<DDSHeaderInfo> header = parseHeader( pBuffer, bufferSize );
        if ( header.has_value() == false )
            return false;
        const DDSHeaderInfo& info       = header.value();
        const size_t         dataOffset = info._dataOffset;
        DDSImageData         image;
        image._width       = info._width;
        image._height      = info._height;
        image._depth       = info._depth;
        image._mipCount    = info._mipCount;
        image._layerCount  = info._layerCount;
        image._dxgiFormat  = info._dxgiFormat;
        image._dataOffset  = info._dataOffset;
        image._bIsBgra     = info._bIsBgra;
        image._bCompressed = info._bCompressed;

        // 머리만 있고 픽셀이 없으면 실패다 — 성공은 곧 `isValid()` 여야 한다(빈 바이트로 텍스처를 만들지 않게).
        if ( bufferSize <= dataOffset )
        {
            SW_LOG_ERROR_ID( "DDS.Truncated", "DDS has no pixel data after its header." );
            return false;
        }

        // 픽셀 바이트는 형식 · 크기 · 밉 · 층으로 정해진다. 짧으면 업로드가 버퍼 밖을 읽고, 길면 형식이나 밉 수를 잘못 읽은 것이다(DirectXTex 도 크기를 셈해 견준다).
        const size_t payloadSize   = bufferSize - dataOffset;
        const uint64 expectedBytes = info.computePayloadBytes();
        if ( payloadSize != expectedBytes )
        {
            SW_LOG_ERROR_ID( "DDS.PayloadSizeMismatch", "DDS pixel data is %# bytes but DXGI format %# at %# x %# x %#, %# mips, %# layers needs %# bytes.", payloadSize,
                             image._dxgiFormat, image._width, image._height, image._depth, image._mipCount, image._layerCount, expectedBytes );
            return false;
        }
        image._bytes.resize( payloadSize );
        Memory::copy( image._bytes.data(), pBuffer + dataOffset, payloadSize );

        outImage = std::move( image );
        return true;
    }

    expected<DDSHeaderInfo> DDSLoader::parseHeader( const uint8* pBuffer, size_t bufferSize )
    {
        DDSHeaderInfo image;

        if ( pBuffer == nullptr || bufferSize < sizeof( uint32 ) + sizeof( DDSFileHeader ) )
        {
            SW_LOG_ERROR_ID( "DDS.Truncated", "DDS buffer is null or smaller than minimum header size." );
            return unexpected( Error{ ErrorKind::InvalidArgument, "not a readable DDS header" } );
        }

        const uint32 magic = *reinterpret_cast<const uint32*>( pBuffer );
        if ( magic != DDSFormat::kMagic )
        {
            SW_LOG_ERROR_ID(
                "DDS.InvalidMagic", "Invalid DDS magic: 0x%# (expected 0x%#).",
                Fmt( magic, Format( 8, Format::Padding::Zero ).hex() ),
                Fmt( static_cast<uint32>( DDSFormat::kMagic ), Format( 8, Format::Padding::Zero ).hex() ) );
            return unexpected( Error{ ErrorKind::InvalidArgument, "not a readable DDS header" } );
        }

        const DDSFileHeader* pHeader = reinterpret_cast<const DDSFileHeader*>( pBuffer + sizeof( uint32 ) );
        if ( pHeader->_size != DDSFormat::kHeaderSize || pHeader->_pixelFormat._size != sizeof( DDSPixelFormatHeader ) )
        {
            SW_LOG_ERROR_ID( "DDS.CorruptHeader", "Corrupted DDS header size (%#, expected %#).", pHeader->_size, DDSFormat::kHeaderSize );
            return unexpected( Error{ ErrorKind::InvalidArgument, "not a readable DDS header" } );
        }
        if ( pHeader->_width == 0 || pHeader->_height == 0 )
        {
            SW_LOG_ERROR_ID( "DDS.CorruptHeader", "DDS header has an empty size (%# x %#).", pHeader->_width, pHeader->_height );
            return unexpected( Error{ ErrorKind::InvalidArgument, "not a readable DDS header" } );
        }

        image._width           = pHeader->_width;
        image._height          = pHeader->_height;
        image._depth           = ( pHeader->_depth > 0 ) ? pHeader->_depth : 1u;
        image._mipCount        = ( pHeader->_mipMapCount > 0 ) ? pHeader->_mipMapCount : 1u;
        const bool   bVolume   = image._depth > 1;
        const uint32 maxExtent = bVolume ? DDSLoaderInternal::kMaxExtent3D : DDSLoaderInternal::kMaxExtent2D;
        if ( image._width > maxExtent || image._height > maxExtent || image._depth > DDSLoaderInternal::kMaxExtent3D )
        {
            SW_LOG_ERROR_ID( "DDS.CorruptHeader", "DDS header size %# x %# x %# exceeds the texture limit (%# per side).", image._width, image._height, image._depth, maxExtent );
            return unexpected( Error{ ErrorKind::InvalidArgument, "not a readable DDS header" } );
        }

        size_t dataOffset = sizeof( uint32 ) + sizeof( DDSFileHeader );

        if ( ( pHeader->_pixelFormat._flags & DDSFormat::kPixelFormatFourCCFlag ) != 0 && pHeader->_pixelFormat._fourCC == DDSFormat::kDx10FourCC )
        {
            if ( bufferSize < dataOffset + sizeof( DDSHeaderDxt10 ) )
            {
                SW_LOG_ERROR_ID( "DDS.Truncated", "DDS buffer truncated before DX10 header." );
                return unexpected( Error{ ErrorKind::InvalidArgument, "not a readable DDS header" } );
            }

            const DDSHeaderDxt10* pDxt10 = reinterpret_cast<const DDSHeaderDxt10*>( pBuffer + dataOffset );
            if ( pDxt10->_arraySize == 0 )
            {
                SW_LOG_ERROR_ID( "DDS.CorruptHeader", "DDS DX10 header has an array size of 0." );
                return unexpected( Error{ ErrorKind::InvalidArgument, "not a readable DDS header" } );
            }
            // 큐브 면을 곱한 층 수는 64 비트로 셈한다. 32 비트로 곱하면 배열 크기 0x2AAAAAAB 가 층 둘로 감긴다.
            const uint64 layerCount = uint64{ pDxt10->_arraySize } * ( ( pDxt10->_miscFlag & DDSFormat::kDx10MiscTextureCubeFlag ) != 0 ? 6u : 1u );
            if ( layerCount > DDSLoaderInternal::kMaxLayerCount )
            {
                SW_LOG_ERROR_ID( "DDS.CorruptHeader", "DDS DX10 header lists %# layers (at most %#).", layerCount, DDSLoaderInternal::kMaxLayerCount );
                return unexpected( Error{ ErrorKind::InvalidArgument, "not a readable DDS header" } );
            }
            image._dxgiFormat = pDxt10->_dxgiFormat;
            image._layerCount = static_cast<uint32>( layerCount );
            dataOffset += sizeof( DDSHeaderDxt10 );
        }
        else if ( ( pHeader->_pixelFormat._flags & DDSFormat::kPixelFormatFourCCFlag ) != 0 )
        {
            // 모르는 코드는 포맷을 정하지 않는다. 아래 `kDXGIFormatUnknown` 검사가 실패로 끝낸다.
            image._dxgiFormat = DDSLoaderInternal::findDXGIFormatOfFourCC( pHeader->_pixelFormat._fourCC );
        }
        else if ( ( pHeader->_pixelFormat._flags & DDSFormat::kPixelFormatRGBFlag ) != 0 )
        {
            image._dxgiFormat = DDSLoaderInternal::findDXGIFormatOfRGBMasks( pHeader->_pixelFormat );
        }
        // 옛 머리의 큐브 맵은 caps2 가 면 여섯을 말한다(DX10 머리는 위에서 misc 플래그로 정했다).
        if ( dataOffset == sizeof( uint32 ) + sizeof( DDSFileHeader ) && ( pHeader->_caps2 & DDSFormat::kCaps2CubemapFlag ) != 0 )
            image._layerCount = 6;

        const bool bBgraFormat = image._dxgiFormat == kDXGIFormatB8G8R8A8Unorm || image._dxgiFormat == kDXGIFormatB8G8R8X8Unorm ||
                                 image._dxgiFormat == kDXGIFormatB8G8R8A8UnormSRGB;
        if ( bBgraFormat )
            image._bIsBgra = 1;

        // 못 알아본 포맷은 실패다. `_dxgiFormat == 0` 인 채로 true 를 돌려주면 알아보지 못한 이미지가
        // "성공적으로 로드된 이미지" 로 흘러 나간다(`isValid()` 도 포맷을 본다).
        if ( image._dxgiFormat == kDXGIFormatUnknown )
        {
            SW_LOG_ERROR_ID(
                "DDS.UnsupportedFormat", "Unsupported DDS pixel format (pfFlags=0x%#, fourCC=0x%#, rgbBits=%#) — cannot determine a DXGI format.",
                Fmt( pHeader->_pixelFormat._flags, Format( 8, Format::Padding::Zero ).hex() ),
                Fmt( pHeader->_pixelFormat._fourCC, Format( 8, Format::Padding::Zero ).hex() ),
                pHeader->_pixelFormat._rgbBitCount );
            return unexpected( Error{ ErrorKind::InvalidArgument, "not a readable DDS header" } );
        }
        // 형식은 알지만 크기 표에 없으면(DX10 머리가 적은 아무 번호) 바이트 수를 셀 수 없다 — 읽지 않는다.
        const optional<DDSFormatSize> formatSize = DDSFormat::findFormatSize( image._dxgiFormat );
        if ( formatSize.has_value() == false )
        {
            SW_LOG_ERROR_ID( "DDS.UnsupportedFormat", "Unsupported DXGI format %# in the DDS header — the loader has no block size for it.", image._dxgiFormat );
            return unexpected( Error{ ErrorKind::InvalidArgument, "not a readable DDS header" } );
        }
        image._bCompressed = formatSize->_blockWidth > 1 ? 1 : 0;
        image._formatSize  = *formatSize;

        const uint32 fullMipCount = DDSLoaderInternal::computeFullMipCount( image._width, image._height, image._depth );
        if ( image._mipCount > fullMipCount )
        {
            SW_LOG_ERROR_ID( "DDS.CorruptHeader", "DDS header lists %# mips but a %# x %# x %# image has at most %#.", image._mipCount, image._width, image._height, image._depth,
                             fullMipCount );
            return unexpected( Error{ ErrorKind::InvalidArgument, "not a readable DDS header" } );
        }

        image._dataOffset = static_cast<uint32>( dataOffset );
        return image;
    }

    uint64 DDSHeaderInfo::computeMipBytes( uint32 mip ) const
    {
        return DDSLoaderInternal::computeLayerBytes( _formatSize, MathUtil::max( _width >> mip, 1u ), MathUtil::max( _height >> mip, 1u ), MathUtil::max( _depth >> mip, 1u ), 1 );
    }

    uint64 DDSHeaderInfo::computePayloadBytes() const
    {
        uint64 payloadBytes = 0;
        if ( ByteReader::tryMultiplyCounts( { DDSLoaderInternal::computeLayerBytes( _formatSize, _width, _height, _depth, _mipCount ), _layerCount }, payloadBytes ) == false )
            return DDSLoaderInternal::kOverflowBytes;
        return payloadBytes;
    }

    vector<DDSLegacyFourCC> DDSLoader::getLegacyFourCCTable()
    {
        vector<DDSLegacyFourCC> listRow;
        for ( const DDSLegacyFourCC& row : DDSLoaderInternal::kArrFourCCRow )
        {
            listRow.push_back( row );
        }
        return listRow;
    }

    vector<DDSFormatSize> DDSLoader::getFormatSizeTable()
    {
        vector<DDSFormatSize> listRow;
        for ( const SortedTableRow<uint32, DDSFormatRow>& row : DDSFormat::kArrFormatRow )
        {
            listRow.push_back( DDSFormatSize{ row._key, row._value._blockWidth, row._value._blockHeight, row._value._blockBytes } );
        }
        return listRow;
    }

    vector<DDSLegacyRGBMask> DDSLoader::getLegacyRGBMaskTable()
    {
        vector<DDSLegacyRGBMask> listRow;
        for ( const DDSLegacyRGBMask& row : DDSLoaderInternal::kArrRGBMaskRow )
        {
            listRow.push_back( row );
        }
        return listRow;
    }
} // namespace sw
