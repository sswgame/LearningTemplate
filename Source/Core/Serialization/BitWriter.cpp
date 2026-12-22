#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Core/Container/SecretBuffer.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/Serialization/VarIntUtil.h"

#include <cstring>
#include <limits>

namespace sw
{
    namespace
    {
        struct BitStreamInternal
        {
            /**
             * @brief 가변 길이 정수 바이트를 @p reader 에서 읽어 @p outValue 에 담습니다. 깨진 값(64 비트를 넘거나 끝나지 않는다)이나 비트가 모자라면 false 이고 0 입니다.
             * @details 규칙은 바이트 버퍼와 한 벌이다(`VarIntUtil::decodeVarUint64From`). 비트가 모자란 실패는 `readBits` 가 넘침으로도 표시한다.
             */
            [[nodiscard]] static bool decodeVarUint( BitReader& reader, uint64& outValue )
            {
                return VarIntUtil::decodeVarUint64From( [&reader]( uint8& outByte )
                {
                    outByte = static_cast<uint8>( reader.readBits( 8 ) );
                    return reader.hasFailed() == false;
                }, outValue );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // BitWriter
    // ------------------------------------------------------------------------------
    BitWriter::BitWriter()
        : _buffer{}
        , _bitCount{ 0 }
        , _bFailed{ SW_FALSE }
        , _bSecret{ SW_FALSE }
    {
    }

    BitWriter::BitWriter( vector<uint8>&& reuseBuffer )
        : _buffer{ std::move( reuseBuffer ) }
        , _bitCount{ 0 }
        , _bFailed{ SW_FALSE }
        , _bSecret{ SW_FALSE }
    {
        _buffer.clear();
    }

    BitWriter BitWriter::makeSecret()
    {
        BitWriter writer;
        writer._bSecret = SW_TRUE;
        return writer;
    }

    BitWriter::~BitWriter()
    {
        wipeIfSecret();
    }

    BitWriter::BitWriter( BitWriter&& other ) noexcept
        : _buffer{ std::move( other._buffer ) }
        , _bitCount{ other._bitCount }
        , _bFailed{ other._bFailed }
        , _bSecret{ other._bSecret }
    {
        other._buffer.clear();
        other._bitCount = 0;
        other._bFailed  = SW_FALSE;
    }

    BitWriter& BitWriter::operator=( const BitWriter& other )
    {
        if ( this != &other )
        {
            wipeIfSecret(); // 블록이 모자라면 vector 는 옛 블록을 지우지 않고 놓는다
            _buffer   = other._buffer;
            _bitCount = other._bitCount;
            _bFailed  = other._bFailed;
            _bSecret  = ( _bSecret != 0 || other._bSecret != 0 ) ? SW_TRUE : SW_FALSE;
        }
        return *this;
    }

    BitWriter& BitWriter::operator=( BitWriter&& other ) noexcept
    {
        if ( this != &other )
        {
            wipeIfSecret();
            _buffer = std::move( other._buffer );
            other._buffer.clear();
            _bitCount       = other._bitCount;
            _bFailed        = other._bFailed;
            _bSecret        = ( _bSecret != 0 || other._bSecret != 0 ) ? SW_TRUE : SW_FALSE;
            other._bitCount = 0;
            other._bFailed  = SW_FALSE;
        }
        return *this;
    }

    void BitWriter::wipeIfSecret()
    {
        if ( _bSecret != 0 && _buffer.empty() == false )
            Memory::secureZero( _buffer.data(), _buffer.size() );
    }

    void BitWriter::ensureCapacity( size_t byteCount )
    {
        // 보통 쓰개는 `resize` 의 늘리기(배수)에 맡긴다. 비밀 쓰개만 `SecretBuffer` 의 늘리기로 옛 블록을 지우고 놓는다.
        if ( _bSecret != 0 )
            SecretBuffer::grow( _buffer, byteCount );
    }

    vector<uint8> BitWriter::releaseBytes()
    {
        SW_ASSERT( _bSecret == 0 && "a secret BitWriter must not hand its bytes to a plain vector" );
        vector<uint8> bytes = std::move( _buffer );
        _buffer.clear();
        _bitCount = 0;
        _bFailed  = SW_FALSE;
        return bytes;
    }

    void BitWriter::writeBits( uint32 value, int32 bitCount )
    {
        const bool bValidBitCount = 0 <= bitCount && bitCount <= BitMath::kMaxBitsPerCall;
        SW_CHECK_INDEX_OR_END( bitCount, BitMath::kMaxBitsPerCall );
        if ( bValidBitCount == false || WriteLimits::canAppendBits( _bitCount, bitCount ) == false )
        {
            _bFailed = SW_TRUE;
            return;
        }
        if ( bitCount == 0 )
            return;
        if ( bitCount < BitMath::kMaxBitsPerCall )
            value &= ( 1u << bitCount ) - 1u;
        // 낮은 비트부터 — 바이트 안에서도 낮은 비트부터 채운다. 지금 끝 바이트부터 닿는 바이트(32 비트에 비트 위치 7 이면 5 개)를 64 비트 워드 하나로
        // 모아 바이트로 내보낸다(바이트마다 자르고 옮기던 반복이 없다). 와이어 바이트는 같다(`BitStreamWireTest`). 끝 바이트 위쪽과 새로 늘린 바이트는
        // 0 이라(값을 잘라 쓰고, `resize` 가 0 으로 늘린다) 워드에 끝 바이트만 합치면 된다.
        const int32  newBitCount  = _bitCount + bitCount;
        const size_t newByteCount = static_cast<size_t>( ( newBitCount + 7 ) >> 3 );
        ensureCapacity( newByteCount );
        _buffer.resize( newByteCount, 0 );
        const int32  bitOffset    = _bitCount & 7;
        const int32  touchedBytes = ( bitOffset + bitCount + 7 ) >> 3;
        uint8*       pBytes       = _buffer.data() + ( _bitCount >> 3 );
        const uint64 word         = static_cast<uint64>( pBytes[0] ) | ( static_cast<uint64>( value ) << bitOffset );
        for ( int32 byteIndex = 0; byteIndex < touchedBytes; ++byteIndex )
        {
            pBytes[byteIndex] = static_cast<uint8>( word >> ( byteIndex * 8 ) );
        }
        _bitCount = newBitCount;
    }

    void BitWriter::writeBits64( uint64 value, int32 bitCount )
    {
        const int32 lowBits = MathUtil::min( bitCount, BitMath::kMaxBitsPerCall );
        writeBits( static_cast<uint32>( value ), lowBits );
        if ( bitCount > lowBits )
            writeBits( static_cast<uint32>( value >> BitMath::kMaxBitsPerCall ), bitCount - lowBits );
    }

    bool BitWriter::writeInt( int64 value, int64 minValue, int64 maxValue )
    {
        const bool bInRange = minValue <= value && value <= maxValue;
        if ( bInRange == false )
            return false;
        // 부호 없는 뺄셈이라 폭이 64 비트여도 넘치지 않는다. 32 비트 이하 범위는 writeBits 한 번이라 바이트가 그대로다.
        writeBits64( static_cast<uint64>( value ) - static_cast<uint64>( minValue ), BitMath::computeBitsRequired( minValue, maxValue ) );
        return true;
    }

    void BitWriter::writeFloat( float32 value )
    {
        writeBits( BitUtil::floatToBits( value ), 32 );
    }

    void BitWriter::writeFloat3( const float3& value )
    {
        writeFloat( value._x );
        writeFloat( value._y );
        writeFloat( value._z );
    }

    void BitWriter::writeFloat4( const float4& value )
    {
        writeFloat( value._x );
        writeFloat( value._y );
        writeFloat( value._z );
        writeFloat( value._w );
    }

    void BitWriter::writeVarUint( uint64 value )
    {
        (void)VarIntUtil::encodeVarUint64To( value, [this]( uint8 byte )
        { writeBits( byte, 8 ); } );
    }

    void BitWriter::writeVarInt( int64 value )
    {
        writeVarUint( VarIntUtil::encodeZigZag( value ) );
    }

    void BitWriter::writeBytes( const uint8* pData, int32 byteCount )
    {
        if ( byteCount == 0 )
            return;
        // 비트로 바꾸기 전에 64 비트로 넓힌다 — `byteCount * 8` 은 2^28 부터 int32 를 넘친다.
        const bool bWritable = byteCount > 0 && pData != nullptr && WriteLimits::canAppendBits( _bitCount, int64{ byteCount } * 8 );
        if ( bWritable == false )
        {
            _bFailed = SW_TRUE;
            return;
        }
        if ( ( _bitCount & 7 ) == 0 )
        {
            // 바이트 경계 — 통째로 복사한다.
            const size_t offset = static_cast<size_t>( _bitCount >> 3 );
            ensureCapacity( offset + static_cast<size_t>( byteCount ) );
            _buffer.resize( offset + static_cast<size_t>( byteCount ) );
            std::memcpy( _buffer.data() + offset, pData, static_cast<size_t>( byteCount ) );
            _bitCount += byteCount * 8;
            return;
        }
        // 경계가 아니면 4 바이트씩 모아 보낸다. x64 · ARM64 는 리틀 엔디언이라 메모리 순서가 비트 순서와 같다.
        constexpr int32 kWordByteCount = static_cast<int32>( sizeof( uint32 ) );
        int32           index          = 0;
        for ( ; index + kWordByteCount <= byteCount; index += kWordByteCount )
        {
            uint32 word = 0;
            std::memcpy( &word, pData + index, sizeof( word ) );
            writeBits( word, BitMath::kMaxBitsPerCall );
        }
        for ( ; index < byteCount; ++index )
        {
            writeBits( pData[index], 8 );
        }
    }

    void BitWriter::writeBlob( const uint8* pData, int32 byteCount )
    {
        const int32 size = MathUtil::max( 0, byteCount );
        writeVarUint( static_cast<uint64>( size ) );
        writeBytes( pData, size );
    }

    void BitWriter::reserve( int32 byteCount )
    {
        if ( byteCount <= 0 )
            return;
        if ( _bSecret != 0 )
            ensureCapacity( static_cast<size_t>( byteCount ) );
        else
            _buffer.reserve( static_cast<size_t>( byteCount ) );
    }

    void BitWriter::alignToByte()
    {
        const int32 remainder = _bitCount & 7;
        if ( remainder != 0 )
            writeBits( 0, 8 - remainder );
    }

    void BitWriter::clear()
    {
        wipeIfSecret();
        _buffer.clear();
        _bitCount = 0;
        _bFailed  = SW_FALSE;
    }

    void BitWriter::truncate( int32 bitCount )
    {
        SW_CHECK_INDEX_OR_END( bitCount, _bitCount );
        if ( bitCount < 0 || bitCount > _bitCount )
            return;
        const size_t keptByteCount = static_cast<size_t>( ( bitCount + 7 ) >> 3 );
        if ( _bSecret != 0 && keptByteCount < _buffer.size() )
            Memory::secureZero( _buffer.data() + keptByteCount, _buffer.size() - keptByteCount ); // 용량 안에 남는 꼬리도 지운 채로 둔다
        _buffer.resize( keptByteCount );
        const int32 remainder = bitCount & 7;
        if ( remainder != 0 )
            _buffer.back() = static_cast<uint8>( _buffer.back() & ( ( 1u << remainder ) - 1u ) ); // 끝 바이트의 남은 비트는 0 이다(`getBytes`)
        _bitCount = bitCount;
    }

    void BitWriter::overwriteByte( int32 byteIndex, uint8 value )
    {
        SW_CHECK_INDEX_OR_END( byteIndex, static_cast<int32>( _buffer.size() ) );
        // 다 쓴 바이트만 바꾼다(끝 바이트의 남은 비트는 다음 쓰기가 채운다). 밖이면 머리 칸이 빈 채로 나가지 않게 실패로 남긴다.
        if ( 0 <= byteIndex && byteIndex < _bitCount / 8 )
            _buffer[static_cast<size_t>( byteIndex )] = value;
        else
            _bFailed = SW_TRUE;
    }

    // ------------------------------------------------------------------------------
    // BitReader
    // ------------------------------------------------------------------------------
    BitReader::BitReader( const uint8* pData, int32 byteCount )
        : _pData{ pData }
        , _bitCapacity{ MathUtil::clamp( byteCount, 0, ReadLimits::kMaxBitStreamByteCount ) * 8 }
        , _bitPosition{ 0 }
        , _bOverflow{ SW_FALSE }
    {
    }

    uint32 BitReader::readBits( int32 bitCount )
    {
        const bool bValidBitCount = 0 <= bitCount && bitCount <= BitMath::kMaxBitsPerCall;
        SW_CHECK_INDEX_OR_END( bitCount, BitMath::kMaxBitsPerCall );
        if ( bValidBitCount == false )
        {
            _bOverflow = SW_TRUE; // 쓰는 쪽과 다른 비트 수를 읽으면 그 뒤가 모두 어긋난다 — 깨진 읽기로 멈춘다
            return 0;
        }
        if ( bitCount == 0 )
            return 0;
        if ( _bitPosition + bitCount > _bitCapacity )
        {
            _bOverflow   = SW_TRUE;
            _bitPosition = _bitCapacity;
            return 0;
        }
        // 닿는 바이트를 64 비트 워드 하나로 읽어 한 번에 자른다. 뒤에 8 바이트 넘게 남았으면 8 바이트를 통째로 읽는다(x64 · ARM64 는 리틀 엔디언이라
        // 바이트 순서가 비트 순서와 같다). 끝 근처에서는 닿는 바이트만 읽는다 — 버퍼 밖을 읽지 않는다.
        const int32  bitOffset     = _bitPosition & 7;
        const int32  byteIndex     = _bitPosition >> 3;
        const int32  touchedBytes  = ( bitOffset + bitCount + 7 ) >> 3;
        const int32  byteAvailable = ( _bitCapacity >> 3 ) - byteIndex;
        const uint8* pBytes        = _pData + byteIndex;
        uint64       word          = 0;
        if ( byteAvailable >= static_cast<int32>( sizeof( word ) ) )
        {
            std::memcpy( &word, pBytes, sizeof( word ) );
        }
        else
        {
            for ( int32 touched = 0; touched < touchedBytes; ++touched )
            {
                word |= static_cast<uint64>( pBytes[touched] ) << ( touched * 8 );
            }
        }
        _bitPosition += bitCount;
        const uint64 mask = ( static_cast<uint64>( 1 ) << bitCount ) - 1u;
        return static_cast<uint32>( ( word >> bitOffset ) & mask );
    }

    uint64 BitReader::readBits64( int32 bitCount )
    {
        const int32 lowBits = MathUtil::min( bitCount, BitMath::kMaxBitsPerCall );
        uint64      value   = readBits( lowBits );
        if ( bitCount > lowBits )
            value |= static_cast<uint64>( readBits( bitCount - lowBits ) ) << BitMath::kMaxBitsPerCall;
        return value;
    }

    int64 BitReader::readRangedInt64( int64 minValue, int64 maxValue )
    {
        if ( minValue > maxValue )
        {
            _bOverflow = SW_TRUE; // 쓰는 쪽은 뒤집힌 범위로 쓰지 않으므로 읽을 비트 수를 정할 수 없다
            return minValue;
        }
        const uint64 offset = readBits64( BitMath::computeBitsRequired( minValue, maxValue ) );
        if ( hasFailed() )
            return minValue;
        if ( offset > static_cast<uint64>( maxValue ) - static_cast<uint64>( minValue ) )
        {
            _bOverflow = SW_TRUE; // 쓰는 쪽은 범위 밖을 쓰지 않으므로 깨진 데이터다
            return minValue;
        }
        return static_cast<int64>( static_cast<uint64>( minValue ) + offset );
    }

    float32 BitReader::readFiniteFloat()
    {
        const float32 value = readFloatBits();
        if ( hasFailed() )
            return 0.0f;
        if ( MathUtil::isFinite( value ) == false )
        {
            _bOverflow = SW_TRUE; // 쓰는 쪽은 유한한 값만 보내므로 깨진(또는 꾸민) 데이터다
            return 0.0f;
        }
        return value;
    }

    float3 BitReader::readFiniteFloat3()
    {
        float3 value{};
        value._x = readFiniteFloat();
        value._y = readFiniteFloat();
        value._z = readFiniteFloat();
        return value;
    }

    float4 BitReader::readFiniteFloat4()
    {
        float4 value{};
        value._x = readFiniteFloat();
        value._y = readFiniteFloat();
        value._z = readFiniteFloat();
        value._w = readFiniteFloat();
        return value;
    }

    float32 BitReader::readFloatBits()
    {
        return BitUtil::bitsToFloat( readBits( 32 ) );
    }

    template <typename T>
    T BitReader::readVarUint()
    {
        static_assert( std::is_same_v<T, uint64> || std::is_same_v<T, uint32> || std::is_same_v<T, int32> || std::is_same_v<T, int64>, "readVarUint takes uint64, uint32, int32 or int64" );
        uint64 value = 0;
        if ( BitStreamInternal::decodeVarUint( *this, value ) == false )
            _bOverflow = SW_TRUE;
        if constexpr ( std::is_same_v<T, uint64> )
        {
            return value;
        }
        else
        {
            if ( hasFailed() )
                return 0;
            // 쓰는 쪽은 T 범위만 쓰므로 넘친 값은 깨진 데이터다. 자르면 다른 값 · 음수 번호가 된다.
            if ( value > static_cast<uint64>( std::numeric_limits<T>::max() ) )
            {
                _bOverflow = SW_TRUE;
                return 0;
            }
            return static_cast<T>( value );
        }
    }
    template SW_API uint64 BitReader::readVarUint<uint64>();
    template SW_API uint32 BitReader::readVarUint<uint32>();
    template SW_API int32  BitReader::readVarUint<int32>();
    template SW_API int64  BitReader::readVarUint<int64>();

    template <typename T>
    T BitReader::readVarInt()
    {
        static_assert( std::is_same_v<T, int64> || std::is_same_v<T, int32>, "readVarInt takes int64 or int32" );
        const int64 value = VarIntUtil::decodeZigZag( readVarUint<uint64>() );
        if constexpr ( std::is_same_v<T, int64> )
        {
            return value;
        }
        else
        {
            if ( hasFailed() )
                return 0;
            const bool bInRange = std::numeric_limits<T>::min() <= value && value <= std::numeric_limits<T>::max();
            if ( bInRange == false )
            {
                _bOverflow = SW_TRUE; // 쓰는 쪽은 T 범위만 쓰므로 깨진 데이터다
                return 0;
            }
            return static_cast<T>( value );
        }
    }
    template SW_API int64 BitReader::readVarInt<int64>();
    template SW_API int32 BitReader::readVarInt<int32>();

    bool BitReader::hasBytes( int32 byteCount ) const
    {
        // 비트로 바꾸기 전에 남은 바이트와 비교한다 — `byteCount * 8` 은 2^28 부터 int32 를 넘쳐 음수 · 작은 수가 된다.
        return 0 <= byteCount && byteCount <= ( _bitCapacity - _bitPosition ) / 8;
    }

    bool BitReader::skipBytes( int32 byteCount )
    {
        if ( hasBytes( byteCount ) == false )
        {
            _bOverflow = SW_TRUE;
            return false;
        }
        _bitPosition += byteCount * 8;
        return true;
    }

    bool BitReader::readBytes( uint8* pOutData, int32 byteCount )
    {
        const bool bNoTarget = byteCount > 0 && pOutData == nullptr; // 받을 자리 없이 길이만 준 부르는 쪽 결함이다(`writeBytes` 와 같은 규칙)
        if ( bNoTarget || hasBytes( byteCount ) == false )
        {
            _bOverflow = SW_TRUE;
            return false;
        }
        if ( ( _bitPosition & 7 ) == 0 )
        {
            if ( byteCount > 0 )
                std::memcpy( pOutData, _pData + ( _bitPosition >> 3 ), static_cast<size_t>( byteCount ) );
            _bitPosition += byteCount * 8;
            return true;
        }
        constexpr int32 kWordByteCount = static_cast<int32>( sizeof( uint32 ) );
        int32           index          = 0;
        for ( ; index + kWordByteCount <= byteCount; index += kWordByteCount )
        {
            const uint32 word = readBits( BitMath::kMaxBitsPerCall );
            std::memcpy( pOutData + index, &word, sizeof( word ) );
        }
        for ( ; index < byteCount; ++index )
        {
            pOutData[index] = static_cast<uint8>( readBits( 8 ) );
        }
        return true;
    }

    bool BitReader::readBlobSize( int32 maxSize, int32& outSize )
    {
        outSize                        = 0;
        const uint64 size              = readVarUint();
        const bool   bInvalidByteBlock = hasFailed() || size > static_cast<uint64>( MathUtil::max( 0, maxSize ) ) || hasBytes( static_cast<int32>( size ) ) == false;
        if ( bInvalidByteBlock )
        {
            _bOverflow = SW_TRUE;
            return false;
        }
        outSize = static_cast<int32>( size );
        return true;
    }

    bool BitReader::readBlob( vector<uint8>& outBuffer, int32 maxSize )
    {
        int32 size = 0;
        if ( readBlobSize( maxSize, size ) == false )
        {
            outBuffer.clear();
            return false;
        }
        outBuffer.resize( static_cast<size_t>( size ) );
        return size == 0 || readBytes( outBuffer.data(), size );
    }

    bool BitReader::readBlob( SecretBuffer& outBuffer, int32 maxSize )
    {
        outBuffer.secureZero();
        int32 size = 0;
        if ( readBlobSize( maxSize, size ) == false )
            return false;
        return size == 0 || readBytes( outBuffer.appendForWrite( static_cast<size_t>( size ) ), size );
    }

    bool BitReader::skipBlob( int32 maxSize )
    {
        int32 size = 0;
        return readBlobSize( maxSize, size ) && skipBytes( size );
    }

    uint32 BitReader::readCount( uint32 maxCount )
    {
        const uint64 count = readVarUint();
        if ( hasFailed() )
            return 0;
        if ( count > static_cast<uint64>( maxCount ) )
        {
            _bOverflow = SW_TRUE;
            return 0;
        }
        return static_cast<uint32>( count );
    }

    bool BitReader::readEnd()
    {
        if ( hasFailed() )
            return false;
        const int32 bitsRemaining = getBitsRemaining();
        const bool  bTrailing     = bitsRemaining >= 8 || ( bitsRemaining > 0 && readBits( bitsRemaining ) != 0 );
        if ( bTrailing )
            _bOverflow = SW_TRUE;
        return hasFailed() == false;
    }

    void BitReader::alignToByte()
    {
        const int32 remainder = _bitPosition & 7;
        if ( remainder != 0 )
            (void)readBits( 8 - remainder ); // 채움 비트는 값이 필요 없다 — 넘치면 readBits 가 _bOverflow 를 세운다
    }
} // namespace sw
