/**
 * @file VarIntUtil.h
 * @brief LEB128 가변 길이 정수 인코딩과 ZigZag(부호 있는 정수를 작은 부호 없는 정수로 바꾸기) 도우미입니다.
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ReadLimits.h"

namespace sw
{
    /**
     * @struct VarIntUtil
     * @brief LEB128 · ZigZag 인코딩과 디코딩을 하는 정적 도우미입니다.
     */
    struct VarIntUtil
    {
        static constexpr uint64 kPayloadMask          = 0x7FULL; ///< 바이트마다 싣는 7 비트
        static constexpr uint8  kContinuationBit      = 0x80;    ///< 뒤에 바이트가 더 있다
        static constexpr uint32 kValueBits            = 64;
        static constexpr uint32 kLastByteShift        = 63;   ///< 열째 바이트가 싣는 자리(7 × 9)
        static constexpr int32  kLastByteOverflowMask = 0x7E; ///< 열째 바이트는 1 비트만 싣는다 — 나머지가 서면 64 비트를 넘는다

        // 인코딩에는 32비트 오버로드가 없다(일부러 비대칭이다).
        // 32비트 값을 `encodeVarUint64` 에 넘기면 승격되어 같은 바이트가 나온다. 오버로드는 `static_cast` 한 줄을 감쌀 뿐이라
        // 두지 않는다(`ByteWriter::writeVarUint` 도 32비트 값을 64비트 인코더로 넣는다).
        // 반대로 디코딩에는 있다. 그쪽은 캐스팅이 아니라 uint32/int32 범위를 벗어난 값을 걸러 내는 진짜 검사를 한다.
        //
        // 주의: 32비트 디코더가 `static_cast` 로 자르면 범위 밖 값을 조용히 잘라 망가진 아카이브가 거부되지 않고 엉뚱하게
        // 읽힌다(표 번호의 `>= count` 검사는 0x1'0000'0000+n 이 n 으로 잘린 뒤에 보므로 통과한다).
        // `WriteLimits::narrowLength<uint32>`(ReadLimits.h) · `narrowToInt32` 가 실제로 거른다.

        /** @brief 64비트 부호 없는 값을 LEB128로 인코딩할 때 필요한 최대 10바이트입니다. */
        static constexpr size_t kMaxVarUint64Bytes = 10;

        /**
         * @brief 64비트 값이 int32 에 손실 없이 들어갈 때만 옮깁니다.
         * @return 범위를 벗어나면 false 이고, 그때 outValue 는 그대로 둡니다.
         */
        static bool narrowToInt32( int64 value, int32& outValue )
        {
            if ( value < static_cast<int64>( std::numeric_limits<int32>::lowest() ) || value > static_cast<int64>( std::numeric_limits<int32>::max() ) )
                return false;
            outValue = static_cast<int32>( value );
            return true;
        }

        /**
         * @brief 64비트 부호 없는 정수를 LEB128 가변 길이 바이트열로 벡터에 추가합니다.
         * @param value 인코딩할 64비트 정수 (0~127: 1B, 128~16383: 2B 등)
         * @param outBytes 대상 바이트 벡터
         * @return 기록된 바이트 수 (1~10)
         */
        static size_t encodeVarUint64( uint64 value, vector<uint8>& outBytes )
        {
            return encodeVarUint64To( value, [&outBytes]( uint8 byte )
            { outBytes.push_back( byte ); } );
        }

        /**
         * @brief @p value 를 LEB128 바이트로 @p writeByte( uint8 ) 에 차례로 넘기고 넘긴 바이트 수(1~10)를 돌려줍니다.
         * @details 바이트 · 비트 스트림(`BitWriter::writeVarUint`)이 이 한 벌을 쓴다. 두 벌이면 한쪽만 고친 규칙이 와이어를 가른다.
         */
        template <typename TWriteByte>
        static size_t encodeVarUint64To( uint64 value, TWriteByte&& writeByte )
        {
            size_t written = 0;
            do
            {
                uint8 byte = static_cast<uint8>( value & kPayloadMask );
                value >>= 7;
                if ( value != 0 )
                    byte |= kContinuationBit;
                writeByte( byte );
                ++written;
            } while ( value != 0 );
            return written;
        }

        /** @brief 부호 있는 값을 ZigZag 로 작은 부호 없는 값으로 바꿉니다(0, -1, 1, -2 → 0, 1, 2, 3). */
        static constexpr uint64 encodeZigZag( int64 value )
        {
            // 부호 있는 값의 왼쪽 시프트는 C++17 에서 음수면 UB 다. 부호 없는 쪽에서 민다.
            return ( static_cast<uint64>( value ) << 1 ) ^ static_cast<uint64>( value >> 63 );
        }

        /** @brief `encodeZigZag` 의 역입니다. */
        static constexpr int64 decodeZigZag( uint64 zigZag )
        {
            const uint64 mask = static_cast<uint64>( -( static_cast<int64>( zigZag & 1ULL ) ) );
            return static_cast<int64>( ( zigZag >> 1 ) ^ mask );
        }

        /**
         * @brief 64비트 부호 있는 정수를 ZigZag 인코딩 후 LEB128로 벡터에 추가합니다.
         */
        static size_t encodeVarInt64( int64 value, vector<uint8>& outBytes ) { return encodeVarUint64( encodeZigZag( value ), outBytes ); }

        /**
         * @brief LEB128 64 비트 정수를 @p nextByte( uint8& ) 에서 한 바이트씩 읽습니다. 바이트가 모자라거나(공급자가 false) 깨졌으면 false 이고 @p outValue 는 0 입니다.
         * @details 10번째 바이트(shift == 63)에 남은 비트는 1비트뿐이다. 나머지 비트가 켜져 있으면 64비트를 넘는 값이거나 불필요하게 긴 인코딩이다.
         *          조용히 버리지 말고 거절한다. 정상 인코더는 여기서 0 이나 1 만 낸다(`encodeVarUint64To` 의 마지막 바이트). 10 바이트로 끝나지 않아도 깨진 값이다.
         */
        template <typename TNextByte>
        static bool decodeVarUint64From( TNextByte&& nextByte, uint64& outValue )
        {
            outValue      = 0;
            uint64 result = 0;
            for ( uint32 shift = 0; shift < kValueBits; shift += 7 )
            {
                uint8 byte = 0;
                if ( nextByte( byte ) == false )
                    return false;
                if ( shift == kLastByteShift && ( byte & kLastByteOverflowMask ) != 0 )
                    return false;
                result |= static_cast<uint64>( byte & kPayloadMask ) << shift;
                if ( ( byte & kContinuationBit ) == 0 )
                {
                    outValue = result;
                    return true;
                }
            }
            return false;
        }

        /**
         * @brief 버퍼에서 LEB128 인코딩된 64비트 부호 없는 정수를 읽습니다.
         * @param pData 데이터 시작 포인터
         * @param dataSize 전체 버퍼 크기
         * @param inoutOffset 현재 오프셋 (성공 시 소비된 바이트만큼 증가)
         * @param outValue 디코딩된 값 출력
         * @return 성공 여부
         */
        static bool decodeVarUint64( const uint8* pData, size_t dataSize, size_t& inoutOffset, uint64& outValue )
        {
            if ( pData == nullptr || inoutOffset >= dataSize )
                return false;
            size_t     currentOffset = inoutOffset;
            uint64     value         = 0;
            const bool bDecoded      = decodeVarUint64From( [&]( uint8& outByte )
            {
                if ( currentOffset >= dataSize )
                    return false;
                outByte = pData[currentOffset++];
                return true;
            }, value );
            if ( bDecoded == false )
                return false; // 실패한 읽기는 오프셋 · 출력을 건드리지 않는다
            outValue    = value;
            inoutOffset = currentOffset;
            return true;
        }

        /**
         * @brief 버퍼에서 LEB128 인코딩된 32비트 부호 없는 정수를 읽습니다.
         */
        static bool decodeVarUint32( const uint8* pData, size_t dataSize, size_t& inoutOffset, uint32& outValue )
        {
            size_t currentOffset = inoutOffset;
            uint64 value64       = 0;
            if ( decodeVarUint64( pData, dataSize, currentOffset, value64 ) == false )
                return false;
            // 범위를 벗어나면 오프셋도 되돌린다 — 실패한 읽기가 스트림을 먹고 가면 안 된다.
            const optional<uint32> narrowValue = WriteLimits::narrowLength<uint32>( value64 );
            if ( narrowValue.has_value() == false )
                return false;
            outValue    = *narrowValue;
            inoutOffset = currentOffset;
            return true;
        }

        /**
         * @brief 버퍼에서 ZigZag + LEB128 인코딩된 64비트 부호 있는 정수를 읽습니다.
         */
        static bool decodeVarInt64( const uint8* pData, size_t dataSize, size_t& inoutOffset, int64& outValue )
        {
            uint64 zigZag = 0;
            if ( decodeVarUint64( pData, dataSize, inoutOffset, zigZag ) == false )
                return false;
            outValue = decodeZigZag( zigZag );
            return true;
        }

        /**
         * @brief 버퍼에서 ZigZag + LEB128 인코딩된 32비트 부호 있는 정수를 읽습니다.
         */
        static bool decodeVarInt32( const uint8* pData, size_t dataSize, size_t& inoutOffset, int32& outValue )
        {
            size_t currentOffset = inoutOffset;
            int64  value64       = 0;
            if ( decodeVarInt64( pData, dataSize, currentOffset, value64 ) == false )
                return false;
            if ( narrowToInt32( value64, outValue ) == false )
                return false;
            inoutOffset = currentOffset;
            return true;
        }
    };
} // namespace sw
