/**
 * @file ByteReader.h
 * @brief 바이트 단위 직렬화 — 리틀 엔디언 정수 · 실수를 버퍼 끝에 덧붙이는 `ByteWriter` 와, 범위를 검사하며 읽는 `ByteReader` 입니다.
 * @details 파일 형식(프로브 · 메시 · 파괴 기록)과 패킷이 같은 바이트 순서 규칙을 쓰도록 한 자리에 둡니다. 바이트 순서는 `ByteOrderCodec` 이 정하고
 *          (호스트 순서와 무관), 이 두 타입은 위치와 범위를 맡습니다. 비트 단위로 줄여 쓰는 패킷은 `BitWriter.h` 입니다.
 *          읽기가 남은 바이트를 넘으면 0 을 돌려주고 `hasFailed` 가 참이 됩니다(`BitReader` 와 같은 규칙) — 깨진 파일을 받아도 버퍼 밖을 읽지 않으며,
 *          부르는 쪽은 필드를 모두 읽은 뒤 한 번 확인합니다. `read*( T& )` 꼴(가변 정수 · 길이 붙은 글 · POD)은 바로 bool 로도 답한다(넘침 표시도 함께 남긴다).
 *          파일이 적은 개수는 이 타입의 개수 읽기(`readCount`)와 목록 읽기(`readList` · `readCountedList` · `readPodList`)로만 할당한다. 남은 바이트로 먼저 거르므로(`ReadLimits::canHoldCount`)
 *          위조된 개수 하나가 수십 기가 할당이 되지 못한다. 바이트 순서 읽기(`ByteOrderCodec::read*`)는 이 타입만 부른다(비공개 + friend). 언리얼 `FArchive::IsError` 처럼 끈적한 실패다.
 *          `readFloat32` 는 유한한 값만 받는다(`MathUtil::isFinite`). 쓰기 쪽도 끈적한 실패(`ByteWriter::hasFailed`)를 둔다 — 길이 접두가 uint32 를 넘으면 잘라 쓰지 않는다.
 *          POD 통째 쓰기(`writePod` · `readPod`)는 호스트 바이트를 그대로 옮긴다. 지원 플랫폼이 모두 리틀 엔디언이라 정수 쓰기와 같은 바이트다(아래 static_assert).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/Serialization/VarIntUtil.h"

#include <initializer_list>
#include <type_traits>

#if defined( __BYTE_ORDER__ )
static_assert( __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "ByteStream writePod/readPod copy host bytes - they equal the little-endian file format only on little-endian hosts" );
#endif

namespace sw
{
    /**
     * @class ByteWriter
     * @brief 빌린 바이트 벡터 끝에 리틀 엔디언 값을 덧붙입니다. 벡터는 이 객체보다 오래 삽니다.
     */
    class ByteWriter
    {
    public:
        explicit ByteWriter( vector<uint8>& outBytes )
            : _bytes{ outBytes }
            , _bFailed{ SW_FALSE }
        {
        }

        void writeUint8( uint8 value ) { _bytes.push_back( value ); }
        template <ByteOrder kOrder = ByteOrder::Little>
        void writeUint16( uint16 value )
        {
            ByteOrderCodec::appendUint16<kOrder>( _bytes, value );
        }
        template <ByteOrder kOrder = ByteOrder::Little>
        void writeUint32( uint32 value )
        {
            ByteOrderCodec::appendUint32<kOrder>( _bytes, value );
        }
        template <ByteOrder kOrder = ByteOrder::Little>
        void writeUint64( uint64 value )
        {
            ByteOrderCodec::appendUint64<kOrder>( _bytes, value );
        }
        void writeInt64( int64 value ) { ByteOrderCodec::appendInt64( _bytes, value ); }
        void writeFloat32( float32 value ) { ByteOrderCodec::appendFloat32( _bytes, value ); }
        /** @brief x · y · z 차례의 float32 셋을 씁니다. */
        void writeFloat3( const float3& value )
        {
            writeFloat32( value._x );
            writeFloat32( value._y );
            writeFloat32( value._z );
        }
        /** @brief @p byteCount 바이트를 씁니다. 데이터 없이(`nullptr`) 길이만 주면 쓰지 않고 `hasFailed` 를 세웁니다(`BitWriter::writeBytes` 와 같은 규칙). */
        void writeBytes( const uint8* pData, size_t byteCount )
        {
            if ( byteCount == 0 )
                return;
            if ( pData == nullptr )
            {
                _bFailed = SW_TRUE;
                return;
            }
            _bytes.insert( _bytes.end(), pData, pData + byteCount );
        }
        void writeVarUint( uint64 value ) { VarIntUtil::encodeVarUint64( value, _bytes ); }
        void writeVarInt( int64 value ) { VarIntUtil::encodeVarInt64( value, _bytes ); }
        // 부호가 다른 형식은 받지 않는다(`BitWriter::writeVarUint` 와 같은 규칙).
        template <typename T, std::enable_if_t<std::is_signed_v<T> || std::is_same_v<T, bool>, int> = 0>
        void writeVarUint( T value ) = delete;
        template <typename T, std::enable_if_t<std::is_unsigned_v<T>, int> = 0>
        void writeVarInt( T value ) = delete;
        /** @brief 길이(uint32)와 바이트를 씁니다. 길이가 uint32 를 넘으면 아무것도 쓰지 않고 `hasFailed` 를 세웁니다. */
        void writeString( string_view text ) { writeLengthPrefixed( reinterpret_cast<const uint8*>( text.data() ), text.size() ); }
        /** @brief 길이(uint32)와 바이트를 씁니다. 길이가 uint32 를 넘으면 아무것도 쓰지 않고 `hasFailed` 를 세웁니다. */
        void writeByteVector( const vector<uint8>& bytes ) { writeLengthPrefixed( bytes.data(), bytes.size() ); }
        /** @brief 사소히 복사되는 값 하나를 호스트 바이트 그대로 씁니다(머리 구조체 · float3 등). */
        template <typename T>
        void writePod( const T& value )
        {
            static_assert( std::is_trivially_copyable_v<T>, "writePod copies bytes - T must be trivially copyable" );
            static_assert( internal::ExpectedTraits<T>::value == false, "writePod: an optional / expected holds unset bytes - write the flag and the value" );
            writeBytes( reinterpret_cast<const uint8*>( &value ), sizeof( T ) );
        }
        /**
         * @brief 이미 쓴 자리 @p offset 에 값을 덮어씁니다(길이 · 오프셋 표를 나중에 채운다).
         * @details 자리는 이 버퍼가 앞서 쓴 칸이라 밖이면 쓰는 쪽 결함이다. 개발 구성은 범위 검사로 알리고, 어느 구성이든 쓰지 않고 `hasFailed` 를 세운다
         *          (조용히 건너뛰면 표가 빈 파일이 성공으로 끝난다).
         */
        template <typename T>
        void writePodAt( size_t offset, const T& value )
        {
            static_assert( std::is_trivially_copyable_v<T>, "writePodAt copies bytes - T must be trivially copyable" );
            SW_CHECK_INDEX_OR_END( offset, _bytes.size() );
            if ( offset <= _bytes.size() )
                SW_CHECK_INDEX_OR_END( sizeof( T ), _bytes.size() - offset );
            if ( offset > _bytes.size() || sizeof( T ) > _bytes.size() - offset )
            {
                _bFailed = SW_TRUE;
                return;
            }
            Memory::copy( _bytes.data() + offset, &value, sizeof( T ) );
        }
        /**
         * @brief @p additionalByteCount 바이트를 더 담게 합니다. 모자라면 지금 용량의 두 배와 필요한 양 중 큰 쪽을 잡는다.
         * @details 앞 내용이 있는 버퍼(중첩 직렬화가 같은 버퍼에 이어 쓴다)에 부를 때마다 꼭 맞게 잡으면 매번 통째로 옮겨 제곱이 된다(Rust `Vec::reserve` 와 같은 규칙).
         */
        void reserve( size_t additionalByteCount )
        {
            const size_t required = _bytes.size() + additionalByteCount;
            if ( required > _bytes.capacity() )
                _bytes.reserve( MathUtil::max( required, _bytes.capacity() * 2 ) );
        }

        /** @brief 지금까지 버퍼에 있는 바이트 수입니다(이 객체가 만들기 전부터 있던 바이트 포함). */
        size_t getByteCount() const { return _bytes.size(); }
        /** @brief 쓸 수 없는 값(uint32 를 넘는 길이 · 쓰지 않은 자리 덮어쓰기)을 받은 적이 있으면 true 입니다. 끈적하다(`BitWriter::hasFailed` 와 같은 규칙). */
        bool hasFailed() const { return _bFailed != SW_FALSE; }

    private:
        void writeLengthPrefixed( const uint8* pData, size_t byteCount )
        {
            const optional<uint32> length = WriteLimits::narrowLength<uint32>( byteCount );
            if ( length.has_value() == false )
            {
                _bFailed = SW_TRUE;
                return;
            }
            writeUint32( *length );
            writeBytes( pData, byteCount );
        }

    private:
        vector<uint8>& _bytes;
        uint8          _bFailed;
    };

    /**
     * @class ByteReader
     * @brief 빌린 바이트를 앞에서부터 리틀 엔디언 값으로 읽습니다. 남은 바이트가 모자라면 읽지 않고 실패로 표시합니다.
     * @details 오류 관례는 하나다 — 끈적한 실패(`_bFailed`). 모든 읽기(값 반환 · `bool` 반환 모두)와 `markFailed` 가 같은 깃발을 세우고, 한 번 서면 내려가지 않는다.
     *          한 값 읽기는 모두 값을 돌려준다(`[[nodiscard]]`, 실패면 0 · 빈 값) — 출력 인자 `readX( T& out )` 은 없앴다: 반환 `bool` 을 버리면 실패를 잃었고
     *          (`(void)` · 무시), 실패 때 출력 칸이 옛 값으로 남았다. 실패는 깃발 하나라 매 줄 검사하지 않아도 된다 — 형식의 끝에서 `finish()` 한 번이 모든 실패와
     *          남은 바이트를 보고, 중간에 갈라야 하면 `hasFailed()` 를 본다(언리얼 `FArchive::IsError` 와 같은 자리). `finish()` 는 `[[nodiscard]]` 라 끝 검사를 잊는 모양이 컴파일 경고다.
     */
    class SW_API ByteReader
    {
    public:
        ByteReader( const uint8* pData, size_t byteCount )
            : _pData{ pData }
            , _byteCount{ pData != nullptr ? byteCount : 0 }
            , _offset{ 0 }
            , _bFailed{ SW_FALSE }
        {
        }

        /**
         * @brief 파일이 적은 구간 [@p first, @p first + @p count) 가 원소 @p size 개 안이면 true 입니다(쿠킹 바이너리의 "시작 · 길이" 칸).
         * @details 더하지 않고 뺀다 — `first + count` 는 32 비트에서 돌아 작은 목록과 "맞아" 보인다. 구간 검사는 모두 이 하나를 쓴다.
         */
        [[nodiscard]] static constexpr bool isRangeInside( uint64 first, uint64 count, uint64 size ) noexcept { return first <= size && count <= size - first; }

        /** @brief 파일이 적은 차원들(너비 · 높이 · 층 …)의 곱을 @p outProduct 에 답합니다. 64 비트를 넘치면 false 입니다(32 비트 셋의 곱은 64 비트로도 넘친다). */
        [[nodiscard]] static constexpr bool tryMultiplyCounts( std::initializer_list<uint64> listCount, uint64& outProduct ) noexcept
        {
            uint64 product = 1;
            for ( const uint64 count : listCount )
            {
                if ( count != 0 && product > ~uint64{ 0 } / count )
                    return false;
                product *= count;
            }
            outProduct = product;
            return true;
        }

        [[nodiscard]] uint8 readUint8()
        {
            const uint8* pBytes = consume( 1 );
            return pBytes != nullptr ? pBytes[0] : uint8{ 0 };
        }
        template <ByteOrder kOrder = ByteOrder::Little>
        [[nodiscard]] uint16 readUint16()
        {
            const uint8* pBytes = consume( sizeof( uint16 ) );
            return pBytes != nullptr ? ByteOrderCodec::readUint16<kOrder>( pBytes ) : uint16{ 0 };
        }
        [[nodiscard]] int16 readInt16() { return static_cast<int16>( readUint16() ); }
        template <ByteOrder kOrder = ByteOrder::Little>
        [[nodiscard]] uint32 readUint32()
        {
            const uint8* pBytes = consume( sizeof( uint32 ) );
            return pBytes != nullptr ? ByteOrderCodec::readUint32<kOrder>( pBytes ) : 0u;
        }
        template <ByteOrder kOrder = ByteOrder::Little>
        [[nodiscard]] uint64 readUint64()
        {
            const uint8* pBytes = consume( sizeof( uint64 ) );
            return pBytes != nullptr ? ByteOrderCodec::readUint64<kOrder>( pBytes ) : 0ull;
        }
        [[nodiscard]] int64 readInt64() { return static_cast<int64>( readUint64() ); }
        /** @brief 유한한 실수를 읽습니다. NaN · 무한대는 깨진 데이터로 보고 0 을 돌려주며 넘침으로 표시합니다. */
        template <ByteOrder kOrder = ByteOrder::Little>
        [[nodiscard]] float32 readFloat32()
        {
            const uint8* pBytes = consume( sizeof( uint32 ) );
            if ( pBytes == nullptr )
                return 0.0f;
            const float32 value = ByteOrderCodec::readFloat32<kOrder>( pBytes );
            return recordReadResult( MathUtil::isFinite( value ) ) ? value : 0.0f;
        }
        /** @brief x · y · z 차례의 유한한 float32 셋을 읽습니다(`readFloat32` 규칙). */
        [[nodiscard]] float3 readFloat3()
        {
            const float32 x = readFloat32();
            const float32 y = readFloat32();
            const float32 z = readFloat32();
            return float3{ x, y, z };
        }
        /** @brief @p byteCount 바이트를 @p pOutData 에 복사합니다. 모자라면 false 이고 아무것도 쓰지 않습니다. */
        [[nodiscard]] bool readBytes( uint8* pOutData, size_t byteCount )
        {
            if ( byteCount == 0 )
                return true;
            if ( pOutData == nullptr )
                return recordReadResult( false ); // 받을 자리 없이 길이만 준 부르는 쪽 결함이다(`ByteWriter::writeBytes` 와 같은 규칙)
            const uint8* pBytes = consume( byteCount );
            if ( pBytes == nullptr )
                return false;
            Memory::copy( pOutData, pBytes, byteCount );
            return true;
        }
        /** @brief @p byteCount 바이트를 읽지 않고 넘깁니다. 모자라면 false 입니다. */
        [[nodiscard]] bool skipBytes( size_t byteCount ) { return byteCount == 0 || consume( byteCount ) != nullptr; }

        /** @brief 가변 길이 정수(`writeVarUint`)를 @p T(uint64 · uint32)로 읽습니다. T 를 넘거나 깨졌거나 모자라면 0 이고 끈적한 실패로 표시합니다. */
        template <typename T = uint64>
        [[nodiscard]] T readVarUint()
        {
            static_assert( std::is_same_v<T, uint64> || std::is_same_v<T, uint32>, "readVarUint takes uint64 or uint32" );
            T value = 0;
            if constexpr ( std::is_same_v<T, uint64> )
                return recordReadResult( VarIntUtil::decodeVarUint64( _pData, _byteCount, _offset, value ) ) ? value : T{ 0 };
            else
                return recordReadResult( VarIntUtil::decodeVarUint32( _pData, _byteCount, _offset, value ) ) ? value : T{ 0 };
        }
        /** @brief 지그재그 가변 길이 정수(`writeVarInt`)를 @p T(int64 · int32)로 읽습니다. T 를 넘거나 깨졌거나 모자라면 0 이고 실패로 표시합니다. */
        template <typename T = int64>
        [[nodiscard]] T readVarInt()
        {
            static_assert( std::is_same_v<T, int64> || std::is_same_v<T, int32>, "readVarInt takes int64 or int32" );
            T value = 0;
            if constexpr ( std::is_same_v<T, int64> )
                return recordReadResult( VarIntUtil::decodeVarInt64( _pData, _byteCount, _offset, value ) ) ? value : T{ 0 };
            else
                return recordReadResult( VarIntUtil::decodeVarInt32( _pData, _byteCount, _offset, value ) ) ? value : T{ 0 };
        }
        /** @brief `writeString` 이 쓴 글을 읽습니다. 모자라면 빈 글이고 실패로 표시합니다. */
        [[nodiscard]] string readString()
        {
            const string_view view = readStringView();
            return string{ view.data(), view.size() };
        }
        /** @brief `writeString` 이 쓴 글을 복사 없이 봅니다(버퍼보다 오래 쓰지 않는다). 모자라면 빈 뷰이고 실패로 표시합니다. */
        [[nodiscard]] string_view readStringView()
        {
            const uint32 size = readUint32();
            if ( hasFailed() || size == 0 )
                return {};
            const uint8* pBytes = consume( size );
            return pBytes != nullptr ? string_view{ reinterpret_cast<const utf8*>( pBytes ), size } : string_view{};
        }
        /** @brief `writeByteVector` 가 쓴 바이트를 읽습니다. 모자라면 빈 목록이고 실패로 표시합니다. */
        [[nodiscard]] vector<uint8> readByteVector()
        {
            const uint32 size = readUint32();
            if ( hasFailed() || size == 0 )
                return {};
            // 남은 바이트로 먼저 본다 — 깨진 길이 하나가 4 GB 할당을 일으키지 않게 한다.
            const uint8* pBytes = consume( size );
            return pBytes != nullptr ? vector<uint8>( pBytes, pBytes + size ) : vector<uint8>{};
        }
        /**
         * @brief @p byteCount 바이트를 복사 없이 봅니다(버퍼보다 오래 쓰지 않는다). 모자라면 nullptr 이고 실패로 표시합니다.
         * @details 0 바이트는 지금 자리를 돌려준다(빈 버퍼면 nullptr) — 실패는 반환값이 아니라 `hasFailed()` 로 본다.
         */
        [[nodiscard]] const uint8* readView( size_t byteCount ) { return byteCount == 0 ? _pData + _offset : consume( byteCount ); }
        /**
         * @brief 원소 @p declaredCount 개(하나가 적어도 @p minElementBytes 바이트)가 남은 바이트로 담길 수 있는지 봅니다. 없으면 넘침으로 표시하고 false 입니다.
         * @details 목록 읽기가 맞지 않는 자리(맵 · 글 묶음에 넣기)의 문지기입니다. 할당은 이 답을 본 뒤에만 합니다.
         */
        [[nodiscard]] bool validateElementCount( uint64 declaredCount, size_t minElementBytes )
        {
            return recordReadResult( hasFailed() == false && ReadLimits::canHoldCount( declaredCount, minElementBytes, getRemainingByteCount() ) );
        }
        /**
         * @brief 원소 개수(uint32)를 읽습니다. 원소 하나가 파일에서 적어도 @p minElementBytes 바이트이므로 남은 바이트로 담을 수 없는 개수면 0 이고 실패로 표시합니다.
         * @details 파일이 적은 개수로 맵 · 글 묶음처럼 목록 읽기가 맞지 않는 자리를 채울 때의 입구다(`Archive::readCount` 와 한 계산). 할당은 `hasFailed()` 를 본 뒤에만 한다.
         */
        [[nodiscard]] uint32 readCount( size_t minElementBytes )
        {
            const uint32 declaredCount = readUint32();
            return validateElementCount( declaredCount, minElementBytes ) ? declaredCount : 0u;
        }
        /**
         * @brief 파일이 적은 개수만큼 목록을 읽습니다. 개수를 남은 바이트로 먼저 거른 뒤에 자리를 잡고, 원소마다 @p readElement 를 부릅니다.
         * @param minElementBytes 원소 하나가 파일에서 차지하는 최소 바이트입니다. `sizeof( T )` 가 아니라 파일의 크기입니다.
         * @param readElement `void( T& )` 또는 `bool( T& )`. false 를 돌려주거나 넘침이 나면 그 자리에서 멈춥니다.
         * @return 실패하면 목록을 비우고 false 입니다(반쯤 읽은 목록을 남기지 않는다).
         */
        template <typename TList, typename TReadElement>
        [[nodiscard]] bool readList( TList& outList, uint64 declaredCount, size_t minElementBytes, TReadElement&& readElement )
        {
            outList.clear();
            if ( validateElementCount( declaredCount, minElementBytes ) == false )
                return false;
            outList.resize( static_cast<size_t>( declaredCount ) );
            for ( typename TList::value_type& element : outList )
            {
                bool bElementRead = true;
                if constexpr ( std::is_void_v<decltype( readElement( element ) )> )
                    readElement( element );
                else
                    bElementRead = readElement( element );
                if ( bElementRead == false || hasFailed() )
                {
                    outList.clear();
                    return false;
                }
            }
            return true;
        }
        /** @brief 앞에 붙은 개수(uint32)와 그 목록을 읽습니다(`readList` 규칙). */
        template <typename TList, typename TReadElement>
        [[nodiscard]] bool readCountedList( TList& outList, size_t minElementBytes, TReadElement&& readElement )
        {
            const uint32 declaredCount = readUint32();
            if ( hasFailed() )
            {
                outList.clear();
                return false;
            }
            return readList( outList, declaredCount, minElementBytes, static_cast<TReadElement&&>( readElement ) );
        }
        /** @brief 사소히 복사되는 원소 @p declaredCount 개를 통째로 읽습니다. 파일과 메모리의 배치가 같은 표(`writeBytes` 로 쓴 POD 배열)의 길입니다. 실패하면 비우고 false 입니다. */
        template <typename TList>
        [[nodiscard]] bool readPodList( TList& outList, uint64 declaredCount )
        {
            using TElement = typename TList::value_type;
            static_assert( std::is_trivially_copyable_v<TElement>, "readPodList copies bytes - the element must be trivially copyable" );
            outList.clear();
            if ( validateElementCount( declaredCount, sizeof( TElement ) ) == false )
                return false;
            outList.resize( static_cast<size_t>( declaredCount ) );
            return readBytes( reinterpret_cast<uint8*>( outList.data() ), static_cast<size_t>( declaredCount ) * sizeof( TElement ) );
        }
        /** @brief `writePod` 가 쓴 값을 읽습니다. 모자라면 값 초기화한 `T` 이고 실패로 표시합니다. */
        template <typename T>
        [[nodiscard]] T readPod()
        {
            static_assert( std::is_trivially_copyable_v<T>, "readPod copies bytes - T must be trivially copyable" );
            T value{};
            if ( const uint8* pBytes = consume( sizeof( T ) ) )
                Memory::copy( reinterpret_cast<uint8*>( &value ), pBytes, sizeof( T ) );
            return value;
        }

        /** @brief 값이 형식에 맞지 않으면(길이 상한을 넘은 글 등) 부르는 쪽이 실패로 표시합니다. 바이트 부족과 같은 끈적한 실패입니다. */
        void   markFailed() { _bFailed = SW_TRUE; }
        bool   hasFailed() const { return _bFailed != SW_FALSE; }
        size_t getOffset() const { return _offset; }
        size_t getRemainingByteCount() const { return _byteCount - _offset; }
        /** @brief 실패 없이 끝까지 읽었으면 true 입니다. 형식의 끝에서 한 번 봅니다 — 남은 바이트가 있으면 길이가 틀린 파일입니다. */
        bool isFullyRead() const { return hasFailed() == false && getRemainingByteCount() == 0; }
        /**
         * @brief 형식의 끝에서 한 번 부르는 끝 검사입니다. 읽기 중 실패(바이트 부족 · `markFailed`)나 남은 바이트가 있으면 그 까닭을 오류로 돌려줍니다.
         * @details `isFullyRead` 와 같은 판정에 까닭(실패 / 남은 바이트 수)을 붙인다. 결과를 버리면 컴파일 경고다(`[[nodiscard]]`).
         */
        [[nodiscard]] expected<void> finish() const
        {
            if ( hasFailed() )
                return unexpected( Error{ ErrorType::InvalidArgument, "byte stream is malformed (read past the end or a value out of range)" } );
            if ( getRemainingByteCount() != 0 )
                return unexpected( Error{ ErrorType::InvalidArgument, "byte stream has trailing bytes (length does not match the format)" } );
            return {};
        }

    private:
        /** @brief 읽기 결과 @p bRead 를 그대로 돌려줍니다. false 면 스트림에 실패를 남깁니다(뒤 읽기 · `finish` 가 본다 — 언리얼 `FArchive::SetError` 자리). */
        bool recordReadResult( bool bRead )
        {
            if ( bRead == false )
                _bFailed = SW_TRUE;
            return bRead;
        }
        /** @brief @p byteCount 바이트를 차지하고 그 시작을 돌려줍니다. 모자라면 nullptr 이고 위치는 그대로, 넘침으로 표시합니다. */
        const uint8* consume( size_t byteCount )
        {
            if ( byteCount > _byteCount - _offset )
            {
                _bFailed = SW_TRUE;
                return nullptr;
            }
            const uint8* pBytes = _pData + _offset;
            _offset += byteCount;
            return pBytes;
        }

    private:
        const uint8* _pData;
        size_t       _byteCount;
        size_t       _offset;
        uint8        _bFailed;
    };
} // namespace sw
