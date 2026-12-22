/**
 * @file DDSTestFormat.h
 * @brief 밉 배치 테스트가 쓰는 DDS 형식 한 줄(DXGI 번호 · 블록)과 그 형식의 DX10 머리 DDS 만들기입니다(Tests 폴더라 배포에 없다).
 * @details 밉 바이트는 테스트가 블록 수 × 블록 바이트로 따로 센다 — 로더의 셈(`DDSLoader`)과 견주는 쪽이라 그 셈을 부르지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Engine/Data/Asset/Image/DDSFormat.h"

namespace sw::test
{
    struct DDSTestFormat
    {
        uint32 _dxgiFormat;
        uint32 _blockSize;  ///< 블록 한 변(압축 없으면 1)
        uint32 _blockBytes; ///< 블록 하나의 바이트

        /** @brief 이 형식의 DX10 머리 DDS(@p width × @p height, 밉 @p mipCount)를 만듭니다. 픽셀 바이트는 자리마다 다른 값이다(구간이 어긋나면 내용이 다르다). */
        vector<uint8> makeDDS( uint32 width, uint32 height, uint32 mipCount, uint64& outPayloadBytes ) const
        {
            vector<uint8> bytes;
            ByteOrderCodec::appendUint32( bytes, DDSFormat::kMagic );
            ByteOrderCodec::appendUint32( bytes, DDSFormat::kHeaderSize );
            ByteOrderCodec::appendUint32( bytes, 0 );
            ByteOrderCodec::appendUint32( bytes, height );
            ByteOrderCodec::appendUint32( bytes, width );
            ByteOrderCodec::appendUint32( bytes, 0 );
            ByteOrderCodec::appendUint32( bytes, 0 );
            ByteOrderCodec::appendUint32( bytes, mipCount );
            for ( uint32 index = 0; index < 11; ++index )
            {
                ByteOrderCodec::appendUint32( bytes, 0 );
            }
            ByteOrderCodec::appendUint32( bytes, DDSFormat::kPixelFormatSize );
            ByteOrderCodec::appendUint32( bytes, DDSFormat::kPixelFormatFourCCFlag );
            ByteOrderCodec::appendUint32( bytes, DDSFormat::kDx10FourCC );
            for ( uint32 index = 0; index < 5; ++index )
            {
                ByteOrderCodec::appendUint32( bytes, 0 );
            }
            for ( uint32 index = 0; index < 5; ++index )
            {
                ByteOrderCodec::appendUint32( bytes, 0 ); // caps · caps2 · caps3 · caps4 · 예약
            }
            ByteOrderCodec::appendUint32( bytes, _dxgiFormat );
            ByteOrderCodec::appendUint32( bytes, 3 ); // TEXTURE2D
            ByteOrderCodec::appendUint32( bytes, 0 );
            ByteOrderCodec::appendUint32( bytes, 1 );
            ByteOrderCodec::appendUint32( bytes, 0 );
            outPayloadBytes = 0;
            for ( uint32 mip = 0; mip < mipCount; ++mip )
            {
                outPayloadBytes += computeMipBytes( width, height, mip );
            }
            const size_t headerBytes = bytes.size();
            bytes.resize( headerBytes + static_cast<size_t>( outPayloadBytes ) );
            for ( size_t index = headerBytes; index < bytes.size(); ++index )
            {
                bytes[index] = static_cast<uint8>( ( index * 31u ) & 0xFFu );
            }
            return bytes;
        }

        /** @brief 테스트가 따로 셈한 밉 하나의 바이트입니다(블록 수 × 블록 바이트). */
        uint64 computeMipBytes( uint32 width, uint32 height, uint32 mip ) const
        {
            const uint64 mipWidth  = ( width >> mip ) > 0 ? ( width >> mip ) : 1u;
            const uint64 mipHeight = ( height >> mip ) > 0 ? ( height >> mip ) : 1u;
            const uint64 blocksX   = ( mipWidth + _blockSize - 1 ) / _blockSize;
            const uint64 blocksY   = ( mipHeight + _blockSize - 1 ) / _blockSize;
            return blocksX * blocksY * _blockBytes;
        }
    };
} // namespace sw::test
