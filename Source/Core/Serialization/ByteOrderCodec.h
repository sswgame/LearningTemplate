/**
 * @file ByteOrderCodec.h
 * @brief 파일 · 네트워크 바이트를 정해진 바이트 순서(`ByteOrder`)의 정수로 읽고 쓰는 도우미입니다. 호스트 바이트 순서와 무관합니다.
 * @details 엔진 파일 · 패킷은 리틀 엔디언(기본 인자)이고, 외부 와이어 형식(HTTP/2 프레임 · PROXY v2 · WebSocket · Live Link Face)은 빅 엔디언이다.
 *          순서를 형식 인자 하나로 받는다(언리얼 `FArchive` 의 byte swap · Godot `StreamPeer::big_endian` 자리). 순서마다 함수를 따로 두면 형식마다 손 시프트 사본이 생겼다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/BitUtil.h"

#include <type_traits>

namespace sw
{
    class ByteReader;

    /** @brief 여러 바이트 정수의 바이트 순서입니다. */
    enum class ByteOrder : uint8
    {
        Little, ///< 낮은 바이트가 앞(엔진 파일 · 패킷)
        Big,    ///< 높은 바이트가 앞(네트워크 순서 — 외부 와이어 형식)
    };

    /**
     * @struct ByteOrderCodec
     * @brief 정수 하나를 바이트 포인터에서 읽고(`read*`), 그 위치에 쓰고(`write*`), 벡터 끝에 덧붙이는(`append*`) static 도우미입니다. 순서는 형식 인자이고 기본은 리틀 엔디언입니다.
     * @details 범위 검사는 하지 않습니다. 정렬되지 않은 주소도 됩니다(바이트 단위로 읽습니다). 부호 있는 값은 같은 비트의 부호 없는 값으로 읽고 씁니다.
     *          읽기는 비공개이고 `ByteReader` 만 부른다(friend). 바깥이 포인터 · 오프셋으로 제 커서를 굴리면 남은 바이트 검사를 빠뜨려 버퍼 밖을 읽는다 —
     *          읽는 쪽은 모두 범위를 보는 `ByteReader` 를 지난다(언리얼 `FMemoryReader` 가 `FArchive` 로만 읽게 하는 자리). 쓰기 · 덧붙이기는 버퍼를 쥔 쪽이 크기를 정하므로 공개다.
     */
    struct SW_API ByteOrderCodec
    {
    public:
        /**
         * @brief 네 글자 표식(FourCC)입니다. 형식 표식 · 상태 구간 태그를 16 진 값 대신 네 글자로 적는다.
         * @details 첫 글자가 낮은 바이트라 리틀 엔디언으로 쓰면 파일 앞 네 바이트가 글자 순서 그대로다(`makeFourCC( "SWHF" )` → 파일에 `S W H F`).
         *          DDS · glTF 같은 바깥 형식의 표식과 같은 규약이다. `char[5]` 만 받아 글자 수가 넷이 아니면 컴파일되지 않는다.
         */
        [[nodiscard]] static constexpr uint32 makeFourCC( const utf8 ( &text )[5] ) noexcept;

        template <ByteOrder kOrder = ByteOrder::Little>
        static constexpr void writeUint16( uint8* pOut, const uint16 value ) noexcept
        {
            store<kOrder>( pOut, value );
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        static constexpr void writeUint32( uint8* pOut, const uint32 value ) noexcept
        {
            store<kOrder>( pOut, value );
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        static constexpr void writeUint64( uint8* pOut, const uint64 value ) noexcept
        {
            store<kOrder>( pOut, value );
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        static constexpr void writeInt64( uint8* pOut, const int64 value ) noexcept
        {
            store<kOrder>( pOut, static_cast<uint64>( value ) );
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        static void appendUint16( vector<uint8>& inoutBytes, const uint16 value )
        {
            append<kOrder>( inoutBytes, value );
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        static void appendUint32( vector<uint8>& inoutBytes, const uint32 value )
        {
            append<kOrder>( inoutBytes, value );
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        static void appendUint64( vector<uint8>& inoutBytes, const uint64 value )
        {
            append<kOrder>( inoutBytes, value );
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        static void appendInt16( vector<uint8>& inoutBytes, const int16 value )
        {
            append<kOrder>( inoutBytes, static_cast<uint16>( value ) );
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        static void appendInt64( vector<uint8>& inoutBytes, const int64 value )
        {
            append<kOrder>( inoutBytes, static_cast<uint64>( value ) );
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        static void appendFloat32( vector<uint8>& inoutBytes, const float32 value )
        {
            append<kOrder>( inoutBytes, BitUtil::floatToBits( value ) );
        }

    private:
        friend class ByteReader;

        /** @brief 바이트 @p index 가 값의 몇 번째 비트에서 시작하는지입니다(순서가 정한다). */
        template <ByteOrder kOrder, typename T>
        static constexpr uint32 getShift( const size_t index ) noexcept
        {
            constexpr uint32 kBitsPerByte = 8;
            const size_t     byteFromLow  = kOrder == ByteOrder::Little ? index : sizeof( T ) - 1 - index;
            return static_cast<uint32>( byteFromLow ) * kBitsPerByte;
        }

        template <ByteOrder kOrder, typename T>
        static constexpr void store( uint8* pOut, const T value ) noexcept
        {
            static_assert( std::is_unsigned_v<T>, "ByteOrderCodec stores unsigned bits" );
            for ( size_t index = 0; index < sizeof( T ); ++index )
            {
                pOut[index] = static_cast<uint8>( value >> getShift<kOrder, T>( index ) );
            }
        }

        template <ByteOrder kOrder, typename T>
        static void append( vector<uint8>& inoutBytes, const T value )
        {
            uint8 byteArray[sizeof( T )]{};
            store<kOrder>( byteArray, value );
            inoutBytes.insert( inoutBytes.end(), byteArray, byteArray + sizeof( T ) );
        }

        template <ByteOrder kOrder, typename T>
        [[nodiscard]] static constexpr T load( const uint8* pData ) noexcept
        {
            static_assert( std::is_unsigned_v<T>, "ByteOrderCodec loads unsigned bits" );
            T value = 0;
            for ( size_t index = 0; index < sizeof( T ); ++index )
            {
                value = static_cast<T>( value | ( static_cast<T>( pData[index] ) << getShift<kOrder, T>( index ) ) );
            }
            return value;
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        [[nodiscard]] static constexpr uint16 readUint16( const uint8* pData ) noexcept
        {
            return load<kOrder, uint16>( pData );
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        [[nodiscard]] static constexpr uint32 readUint32( const uint8* pData ) noexcept
        {
            return load<kOrder, uint32>( pData );
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        [[nodiscard]] static constexpr uint64 readUint64( const uint8* pData ) noexcept
        {
            return load<kOrder, uint64>( pData );
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        [[nodiscard]] static constexpr int16 readInt16( const uint8* pData ) noexcept
        {
            return static_cast<int16>( readUint16<kOrder>( pData ) );
        }

        template <ByteOrder kOrder = ByteOrder::Little>
        [[nodiscard]] static constexpr int64 readInt64( const uint8* pData ) noexcept
        {
            return static_cast<int64>( readUint64<kOrder>( pData ) );
        }

        /** @brief IEEE 754 비트를 uint32 로 읽습니다(NaN 비트도 그대로). */
        template <ByteOrder kOrder = ByteOrder::Little>
        [[nodiscard]] static constexpr float32 readFloat32( const uint8* pData ) noexcept
        {
            return BitUtil::bitsToFloat( readUint32<kOrder>( pData ) );
        }
    };

    // 클래스 밖에서 정의한다 — 클래스 안의 정의는 아직 정의되지 않은 `load` 를 상수식에서 부르게 된다(clang).
    constexpr uint32 ByteOrderCodec::makeFourCC( const utf8 ( &text )[5] ) noexcept
    {
        const uint8 byteArray[4] = { static_cast<uint8>( text[0] ), static_cast<uint8>( text[1] ), static_cast<uint8>( text[2] ), static_cast<uint8>( text[3] ) };
        return load<ByteOrder::Little, uint32>( byteArray );
    }
} // namespace sw
