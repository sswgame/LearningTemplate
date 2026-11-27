/**
 * @file LittleEndianUtil.h
 * @brief 파일 · 네트워크 바이트를 리틀 엔디언 정수로 읽고 쓰는 도우미입니다 — 호스트 바이트 순서와 무관합니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/BitUtil.h"

namespace sw
{
    class ByteReader;

    /**
     * @struct LittleEndianUtil
     * @brief 리틀 엔디언 정수 하나를 바이트 포인터에서 읽고(`read*`), 그 위치에 쓰고(`write*`), 벡터 끝에 덧붙이는(`append*`) static 도우미입니다.
     * @details 범위 검사는 하지 않습니다. 정렬되지 않은 주소도 됩니다(바이트 단위로 읽습니다). 부호 있는 값은 같은 비트의 부호 없는 값으로 읽고 씁니다.
     *          읽기는 비공개이고 `ByteReader` 만 부른다(friend). 바깥이 포인터 · 오프셋으로 제 커서를 굴리면 남은 바이트 검사를 빠뜨려 버퍼 밖을 읽는다 —
     *          읽는 쪽은 모두 범위를 보는 `ByteReader` 를 지난다(언리얼 `FMemoryReader` 가 `FArchive` 로만 읽게 하는 자리). 쓰기 · 덧붙이기는 버퍼를 쥔 쪽이 크기를 정하므로 공개다.
     */
    struct LittleEndianUtil
    {
    public:
        /**
         * @brief 네 글자 표식(FourCC)입니다. 형식 표식 · 상태 구간 태그를 16 진 값 대신 네 글자로 적는다.
         * @details 첫 글자가 낮은 바이트라 리틀 엔디언으로 쓰면 파일 앞 네 바이트가 글자 순서 그대로다(`makeFourCC( "SWHF" )` → 파일에 `S W H F`).
         *          DDS · glTF 같은 바깥 형식의 표식과 같은 규약이다. `char[5]` 만 받아 글자 수가 넷이 아니면 컴파일되지 않는다.
         */
        [[nodiscard]] static constexpr uint32 makeFourCC( const utf8 ( &text )[5] ) noexcept
        {
            return static_cast<uint32>( static_cast<uint8>( text[0] ) ) | ( static_cast<uint32>( static_cast<uint8>( text[1] ) ) << 8 ) |
                   ( static_cast<uint32>( static_cast<uint8>( text[2] ) ) << 16 ) | ( static_cast<uint32>( static_cast<uint8>( text[3] ) ) << 24 );
        }

        static constexpr void writeUint16( uint8* pOut, const uint16 value ) noexcept
        {
            pOut[0] = static_cast<uint8>( value & 0xFFu );
            pOut[1] = static_cast<uint8>( value >> 8 );
        }

        static constexpr void writeUint32( uint8* pOut, const uint32 value ) noexcept
        {
            for ( int32 byteIndex = 0; byteIndex < 4; ++byteIndex )
            {
                pOut[byteIndex] = static_cast<uint8>( value >> ( byteIndex * 8 ) );
            }
        }

        static constexpr void writeUint64( uint8* pOut, const uint64 value ) noexcept
        {
            for ( int32 byteIndex = 0; byteIndex < 8; ++byteIndex )
            {
                pOut[byteIndex] = static_cast<uint8>( value >> ( byteIndex * 8 ) );
            }
        }

        static constexpr void writeInt64( uint8* pOut, const int64 value ) noexcept { writeUint64( pOut, static_cast<uint64>( value ) ); }

        static void appendUint16( vector<uint8>& inoutBytes, const uint16 value )
        {
            inoutBytes.push_back( static_cast<uint8>( value & 0xFFu ) );
            inoutBytes.push_back( static_cast<uint8>( value >> 8 ) );
        }

        static void appendUint32( vector<uint8>& inoutBytes, const uint32 value )
        {
            for ( int32 byteIndex = 0; byteIndex < 4; ++byteIndex )
            {
                inoutBytes.push_back( static_cast<uint8>( value >> ( byteIndex * 8 ) ) );
            }
        }

        static void appendUint64( vector<uint8>& inoutBytes, const uint64 value )
        {
            for ( int32 byteIndex = 0; byteIndex < 8; ++byteIndex )
            {
                inoutBytes.push_back( static_cast<uint8>( value >> ( byteIndex * 8 ) ) );
            }
        }

        static void appendInt16( vector<uint8>& inoutBytes, const int16 value ) { appendUint16( inoutBytes, static_cast<uint16>( value ) ); }

        static void appendInt64( vector<uint8>& inoutBytes, const int64 value ) { appendUint64( inoutBytes, static_cast<uint64>( value ) ); }

        static void appendFloat32( vector<uint8>& inoutBytes, const float32 value ) { appendUint32( inoutBytes, BitUtil::floatToBits( value ) ); }

    private:
        friend class ByteReader;

        [[nodiscard]] static constexpr uint16 readUint16( const uint8* pData ) noexcept
        {
            return static_cast<uint16>( static_cast<uint32>( pData[0] ) | ( static_cast<uint32>( pData[1] ) << 8 ) );
        }

        [[nodiscard]] static constexpr uint32 readUint32( const uint8* pData ) noexcept
        {
            return static_cast<uint32>( pData[0] ) | ( static_cast<uint32>( pData[1] ) << 8 ) | ( static_cast<uint32>( pData[2] ) << 16 ) |
                   ( static_cast<uint32>( pData[3] ) << 24 );
        }

        [[nodiscard]] static constexpr uint64 readUint64( const uint8* pData ) noexcept
        {
            return static_cast<uint64>( readUint32( pData ) ) | ( static_cast<uint64>( readUint32( pData + 4 ) ) << 32 );
        }

        [[nodiscard]] static constexpr int16 readInt16( const uint8* pData ) noexcept { return static_cast<int16>( readUint16( pData ) ); }

        [[nodiscard]] static constexpr int64 readInt64( const uint8* pData ) noexcept { return static_cast<int64>( readUint64( pData ) ); }

        /** @brief IEEE 754 비트를 리틀 엔디언 uint32 로 읽습니다(NaN 비트도 그대로). */
        [[nodiscard]] static constexpr float32 readFloat32( const uint8* pData ) noexcept { return BitUtil::bitsToFloat( readUint32( pData ) ); }
    };
} // namespace sw
