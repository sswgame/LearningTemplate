/**
 * @file BitWriter.h
 * @brief 비트 단위 직렬화 — 범위가 정해진 정수는 필요한 비트만, 실수는 정밀도만큼 양자화, 가변 길이 정수, 바이트 덩어리입니다.
 * @details 비트는 낮은 비트부터 채우고, 쓰기 · 읽기는 바이트의 남은 비트만큼씩 모아(32 비트도 다섯 번 안) 처리합니다. 바이트 경계의 덩어리는 통째로 복사합니다.
 *          스냅샷 · 입력은 수가 많고 패킷은 작으므로(1200 바이트) bool 하나에 1 비트, 0..100 체력에 7 비트를 씁니다(Gaffer "Reading and Writing Packets").
 *          읽기가 버퍼를 넘으면 0 을 돌려주고 `hasFailed` 가 참이 됩니다 — 깨진 패킷을 받아도 버퍼 밖을 읽지 않습니다.
 *          범위가 있는 값(`writeInt`, `writeQuantizedFloat`)은 범위 밖을 잘라 쓰거나 잘라 읽지 않고 실패를 돌려줍니다. 자르면 깨진 패킷이나 잘못 정한 범위가
 *          경고 없이 다른 값이 됩니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include <type_traits>

namespace sw
{
    struct float3;
    class SecretBuffer;

    /**
     * @struct BitMath
     * @brief 비트 수 계산입니다.
     */
    struct SW_API BitMath
    {
        /** @brief `writeBits` · `readBits` 한 번에 다루는 비트 수의 상한입니다. 64 비트까지는 `writeBits64` · `readBits64` 가 나눠 씁니다. */
        static constexpr int32 kMaxBitsPerCall = 32;

        /** @brief [@p minValue, @p maxValue] 를 담는 데 필요한 비트 수입니다. */
        static constexpr int32 computeBitsRequired( int64 minValue, int64 maxValue )
        {
            uint64 range = static_cast<uint64>( maxValue ) - static_cast<uint64>( minValue ); // 부호 있는 뺄셈은 양 끝이 int64 끝에 가까우면 넘친다
            int32  bits  = 0;
            while ( range > 0 )
            {
                ++bits;
                range >>= 1;
            }
            return bits;
        }
        /** @brief `writeVarUint( @p value )` 가 쓰는 비트 수입니다(7 비트마다 한 바이트 — 0 도 한 바이트). 예산을 어림이 아니라 정확히 셉니다. */
        static constexpr int32 computeVarUintBits( uint64 value )
        {
            int32 byteCount = 1;
            while ( value >= 0x80u )
            {
                ++byteCount;
                value >>= 7;
            }
            return byteCount * 8;
        }
        /** @brief `writeBlob` 이 @p byteCount 바이트에 쓰는 비트 수입니다(길이 + 바이트). */
        static constexpr int32 computeBlobBits( int32 byteCount )
        {
            const int32 size = byteCount > 0 ? byteCount : 0;
            return computeVarUintBits( static_cast<uint64>( size ) ) + size * 8;
        }
    };
} // namespace sw

namespace sw
{
    /** @brief 비트를 이어 씁니다. */
    class SW_API BitWriter
    {
    public:
        BitWriter();
        /**
         * @brief @p reuseBuffer 의 잡힌 용량을 이어받아 빈 상태로 시작합니다(내용은 버린다).
         * @details 매 프레임 상태를 같은 위치(롤백 링 슬롯 등)에 쓰는 쪽이 `BitWriter writer{ std::move( outBuffer ) }; … outBuffer = writer.releaseBytes();`
         *          로 쓰면, 그 슬롯의 버퍼를 돌려 쓸 뿐 새로 할당하지 않는다.
         */
        explicit BitWriter( vector<uint8>&& reuseBuffer );
        /**
         * @brief 비밀(비밀번호 · 티켓 · 세션 토큰)이 실리는 본문을 쓰는 쓰개입니다(온라인 서비스 요청 · 응답).
         * @details 버퍼를 늘릴 때 옛 블록을, 비우거나 되돌리거나 사라질 때 쓴 바이트를 지운다(`SecretBuffer` 와 같은 규칙). 복사본도 같은 규칙을 따른다.
         *          `releaseBytes` 는 지우지 않는 그릇으로 넘기는 길이라 단언으로 멈춘다. 스냅샷 · 입력처럼 매 프레임 쓰는 쓰개는 이 비용을 내지 않게 보통 생성자를 쓴다.
         */
        [[nodiscard]] static BitWriter makeSecret();
        ~BitWriter();

        BitWriter( const BitWriter& ) = default;
        // 이동된 원본은 빈 쓰개다(비트 수 · 실패도 비운다). `= default` 는 버퍼만 비워 원본에 다시 쓰면 앞에 0 비트가 깔렸다.
        BitWriter( BitWriter&& other ) noexcept;
        // 대입은 받는 쪽이 비밀 쓰개면 옛 바이트를 지운 뒤 받고, 한 번 비밀이면 비밀로 남는다
        BitWriter& operator=( const BitWriter& other );
        BitWriter& operator=( BitWriter&& other ) noexcept;

        /**
         * @brief @p value 의 낮은 @p bitCount 비트를 씁니다. @p bitCount 는 0 ~ `BitMath::kMaxBitsPerCall` 입니다.
         * @details 범위 밖이면 32 로 잘라 쓰지 않습니다 — 잘라 쓰면 쓰는 쪽이 센 비트 수(예산 · 받는 쪽의 읽기)와 스트림이 조용히 어긋납니다.
         *          단언으로 멈추고, 단언이 없는 구성에서는 아무것도 쓰지 않고 `hasFailed` 를 세웁니다. 스트림이 `WriteLimits::kMaxBitStreamBitCount` 를
         *          넘게 되는 쓰기도 같다(비트 수가 int32 라 넘치면 정의되지 않은 동작이고, 읽는 쪽도 그 크기를 받지 않는다).
         */
        void writeBits( uint32 value, int32 bitCount );
        /**
         * @brief @p value 의 낮은 @p bitCount 비트(0 ~ 64)를 씁니다. 32 비트 이하는 `writeBits` 한 번과 바이트가 같고, 넘으면 낮은 32 비트 뒤에 나머지를 잇습니다.
         * @details 비트를 낮은 쪽부터 채우므로 나눠 써도 한 번에 쓴 것과 와이어 비트가 같습니다. 범위 밖 비트 수는 `writeBits` 가 `hasFailed` 로 막습니다.
         */
        void writeBits64( uint64 value, int32 bitCount );
        void writeBool( bool bValue ) { writeBits( bValue ? 1u : 0u, 1 ); }
        /**
         * @brief [@p minValue, @p maxValue] 의 정수를 필요한 비트만 씁니다. 범위 폭은 64 비트까지입니다(int64 나노초 시간 길이).
         * @return 범위 밖이거나 범위가 뒤집혔으면 아무것도 쓰지 않고 false 입니다. 잘라 쓰면 받는 쪽이 경고 없이 다른 값을 받습니다.
         */
        [[nodiscard]] bool writeInt( int64 value, int64 minValue, int64 maxValue );
        void               writeUint32( uint32 value ) { writeBits( value, 32 ); }
        void               writeFloat( float32 value );
        /**
         * @brief [@p minValue, @p maxValue] 를 @p resolution 간격으로 양자화합니다(위치 0.01 m, 각도 0.1°).
         * @return 값이 범위 안의 단계로 반올림되지 않으면(범위 밖, NaN) 아무것도 쓰지 않고 false 입니다(`canWriteQuantizedFloat`).
         */
        [[nodiscard]] bool writeQuantizedFloat( float32 value, float32 minValue, float32 maxValue, float32 resolution );
        /** @brief x, y, z 순서로 축마다 `writeQuantizedFloat` 를 부릅니다. 범위는 축마다 따로, 간격은 셋이 같습니다. 한 축이라도 범위 밖이면 아무것도 쓰지 않고 false 입니다. */
        [[nodiscard]] bool writeQuantizedFloat3( const float3& value, const float3& minValue, const float3& maxValue, float32 resolution );
        /** @brief `writeQuantizedFloat` 가 @p value 를 쓸 수 있는가입니다. 범위 안의 단계로 반올림되는 값만 됩니다. 쓰기 전에 거를 때 씁니다. */
        static bool canWriteQuantizedFloat( float32 value, float32 minValue, float32 maxValue, float32 resolution );
        /** @brief 작은 수일수록 짧게(7 비트씩) 씁니다. */
        void writeVarUint( uint64 value );
        void writeVarInt( int64 value );
        // 부호 있는 값이 uint64 로 암시 변환되면 음수가 아주 큰 값으로 쓰이므로, 부호가 다른 형식은 지운 판이 받아 호출 줄에서 컴파일 오류가 난다.
        template <typename T, std::enable_if_t<std::is_signed_v<T> || std::is_same_v<T, bool>, int> = 0>
        void writeVarUint( T value ) = delete;
        template <typename T, std::enable_if_t<std::is_unsigned_v<T>, int> = 0>
        void writeVarInt( T value ) = delete;
        /** @brief @p byteCount 바이트를 씁니다. 음수 · 데이터 없음(`nullptr`) · 스트림 상한을 넘는 길이는 쓰지 않고 `hasFailed` 를 세웁니다. */
        void writeBytes( const uint8* pData, int32 byteCount );
        /** @brief 길이(가변 정수) + 바이트입니다. 받는 쪽은 `readBlob` 에 상한을 준다 — 쓰는 쪽도 그 상한을 지킨다. */
        void writeBlob( const uint8* pData, int32 byteCount );
        /** @brief 버퍼를 미리 잡아 둡니다(패킷 하나 = `kNetMaxPacketSize` — 쓰는 동안 다시 잡지 않게). */
        void reserve( int32 byteCount );
        /** @brief 다음 쓰기를 바이트 경계에서 시작합니다. */
        void alignToByte();
        /** @brief 비웁니다. 잡아 둔 버퍼는 남겨 다시 씁니다. */
        void clear();
        /**
         * @brief 앞서 잰 비트 수(`getBitCount`)까지 되돌립니다 — 써 본 뒤 예산을 넘으면 물린다(언리얼 `FBitWriterMark::Pop` 자리).
         * @details 크기를 따로 세는 함수(쓰기와 짝을 손으로 맞추는)를 두지 않으려는 것이다. 지금보다 큰 값이나 음수는 단언으로 멈추고 아무것도 하지 않습니다.
         */
        void truncate( int32 bitCount );
        /** @brief 이미 쓴 바이트 하나를 바꿉니다(보낼 때 정해지는 머리 칸). 쓰지 않은 자리면 쓰는 쪽 결함이라 바꾸지 않고 `hasFailed` 를 세웁니다. */
        void overwriteByte( int32 byteIndex, uint8 value );

        int32 getBitCount() const { return _bitCount; }
        int32 getByteCount() const { return ( _bitCount + 7 ) / 8; }
        /** @brief 쓸 수 없는 값(비트 수 · 스트림 상한 · 쓰지 않은 자리)을 받은 적이 있으면 true 입니다. `clear` · `releaseBytes` 가 지웁니다. */
        bool hasFailed() const { return _bFailed != SW_FALSE; }
        /** @brief 마지막 바이트의 남은 비트는 0 입니다. */
        const vector<uint8>& getBytes() const { return _buffer; }
        /** @brief 쓴 바이트를 복사 없이 넘겨주고 비웁니다(버퍼째 옮긴다). 비밀 쓰개(`makeSecret`)에는 쓸 수 없습니다. */
        [[nodiscard]] vector<uint8> releaseBytes();
        bool                        isSecret() const { return _bSecret != 0; }

    private:
        /** @brief 버퍼가 @p byteCount 바이트를 담게 합니다. 비밀 쓰개는 새 블록으로 옮기고 옛 블록을 지운 뒤 놓습니다. */
        void ensureCapacity( size_t byteCount );
        /** @brief 비밀 쓰개면 쓴 바이트를 지웁니다. */
        void wipeIfSecret();

    private:
        vector<uint8> _buffer;
        int32         _bitCount;
        uint8         _bFailed;
        uint8         _bSecret : 1;
    };
} // namespace sw

namespace sw
{
    /** @brief 비트를 이어 읽습니다. 데이터는 빌려 씁니다. */
    class SW_API BitReader
    {
    public:
        BitReader( const uint8* pData, int32 byteCount );

        /**
         * @brief @p bitCount 비트를 읽습니다. @p bitCount 는 0 ~ `BitMath::kMaxBitsPerCall` 입니다.
         * @details 범위 밖이면 32 로 잘라 읽지 않습니다 — 단언으로 멈추고, 단언이 없는 구성에서는 0 을 돌려주고 `hasFailed` 를 세웁니다.
         */
        uint32 readBits( int32 bitCount );
        /** @brief `writeBits64` 로 쓴 @p bitCount 비트(0 ~ 64)를 읽습니다. 범위 밖 비트 수는 `readBits` 가 `hasFailed` 로 막습니다. */
        [[nodiscard]] uint64 readBits64( int32 bitCount );
        [[nodiscard]] bool   readBool() { return readBits( 1 ) != 0; }
        /**
         * @brief `writeInt` 로 쓴 정수를 범위의 형식 @p T 로 읽습니다(int32 범위면 int32, int64 범위면 int64).
         * @return 비트가 모자라거나 읽은 단계가 범위를 넘으면 @p minValue 이고 `hasFailed` 가 섭니다(범위를 넘은 단계도 깨진 데이터다).
         * @details 한 값 읽기는 모두 값을 돌려준다 — 출력 인자 꼴은 반환 `bool` 을 버리면 실패를 잃었고 실패 때 출력 칸이 옛 값으로 남았다(`ByteReader` 와 같은 규칙).
         *          실패는 끈적한 `hasFailed()` 하나로 본다. 읽은 값은 [@p minValue, @p maxValue] 안이라 @p T 로 좁혀도 잘리지 않는다.
         */
        template <typename T>
        [[nodiscard]] T readInt( T minValue, T maxValue )
        {
            static_assert( std::is_integral_v<T> && std::is_signed_v<T>, "readInt reads a signed range; unsigned ranges above int64 max do not fit" );
            return static_cast<T>( readRangedInt64( minValue, maxValue ) );
        }
        uint32 readUint32() { return readBits( 32 ); }
        /**
         * @brief `writeFloat` 로 쓴 값을 읽습니다. 받은 데이터의 실수는 이것으로 읽습니다.
         * @return 비트가 모자라거나 값이 NaN · 무한대면 0 이고 `hasFailed` 가 섭니다. 유한하지 않은 값도 깨진 데이터다
         *         (NaN 은 비교가 모두 거짓이라 `x > 0` 같은 뒤의 검사를 빠져나가 상태에 퍼진다).
         */
        [[nodiscard]] float32 readFiniteFloat();
        /**
         * @brief `writeFloat` 로 쓴 32 비트를 검사 없이 그대로 읽습니다(NaN · 무한대 포함). 비트가 모자라면 0 이고 `hasFailed` 가 섭니다.
         * @details 쓴 비트와 같은 비트가 필요한 곳(범위 없는 `LayoutSerializer` 필드, 범위를 따로 보는 `LayoutFieldCodec::readBoundedFloat32`)만 씁니다.
         */
        [[nodiscard]] float32 readFloatBits();
        /** @brief `writeQuantizedFloat` 로 쓴 값을 읽습니다. 실패하면 @p minValue 이고 `hasFailed` 가 섭니다(`readInt` 와 같은 규칙). */
        [[nodiscard]] float32 readQuantizedFloat( float32 minValue, float32 maxValue, float32 resolution );
        /** @brief `writeQuantizedFloat3` 로 쓴 값을 x, y, z 순서로 읽습니다. 한 축이라도 실패하면 @p minValue 이고 `hasFailed` 가 섭니다. */
        [[nodiscard]] float3 readQuantizedFloat3( const float3& minValue, const float3& maxValue, float32 resolution );
        /**
         * @brief `writeVarUint` 로 쓴 값을 @p T 로 읽습니다. T 는 uint64 · uint32 · int32(0 ~ INT32_MAX — 번호 · 자리 · 개수) · int64(0 ~ INT64_MAX — 시간 ms)입니다.
         * @details 값이 T 를 넘으면 잘라 읽지 않고 0 을 돌려주며 `hasFailed` 를 세웁니다. `static_cast<uint32>( readVarUint() )` 는 2^32 + 5 를 5 로 받아들인다 —
         *          쓰는 쪽은 T 범위만 쓰므로 넘친 값은 깨진 데이터다. 바이트 꼴은 T 와 무관하다(형식은 읽는 쪽의 범위 검사만 정한다).
         */
        template <typename T = uint64>
        [[nodiscard]] T readVarUint();
        /** @brief `writeVarInt` 로 쓴 지그재그 값을 @p T(int64 · int32)로 읽습니다. T 범위 밖이면 잘라 읽지 않고 0 을 돌려주며 `hasFailed` 를 세웁니다. */
        template <typename T = int64>
        [[nodiscard]] T readVarInt();
        /** @brief @p byteCount 바이트를 읽습니다. 모자라면 false 이고 읽지 않습니다. */
        [[nodiscard]] bool readBytes( uint8* pOutData, int32 byteCount );
        /** @brief @p byteCount 바이트를 읽지 않고 넘깁니다(필요 없는 페이로드 — 받을 버퍼를 잡지 않는다). 모자라면 false 이고 움직이지 않습니다. */
        [[nodiscard]] bool skipBytes( int32 byteCount );
        /**
         * @brief `writeBlob` 으로 쓴 길이 + 바이트를 @p outBuffer 에 읽습니다. 길이가 @p maxSize 를 넘거나 모자라면 false 이고 넘침으로 표시합니다
         *        (깨진 길이를 다음 필드로 읽어 이어 가지 않는다).
         */
        [[nodiscard]] bool readBlob( vector<uint8>& outBuffer, int32 maxSize );
        /** @brief 같되 비밀(세션 토큰)을 읽습니다. @p outBuffer 의 옛 바이트는 지우고 시작합니다. */
        [[nodiscard]] bool readBlob( SecretBuffer& outBuffer, int32 maxSize );
        /** @brief `readBlob` 과 같은 검사로 길이 + 바이트를 읽지 않고 넘깁니다(필요 없는 페이로드 — 받을 버퍼를 잡지 않는다). */
        [[nodiscard]] bool skipBlob( int32 maxSize );
        void               alignToByte();
        /**
         * @brief 열거형 @p E 를 @p bitCount 비트로 읽습니다. `E::Count` 이상이거나 비트가 모자라면 0 번 열거자이고 `hasFailed` 가 섭니다(등록 밖 값은 깨진 데이터다).
         * @details 손으로 쓰는 넷 본문이 `static_cast<E>( readBits( n ) )` 로 범위 밖 열거자를 들이던 자리입니다.
         */
        template <typename E>
        [[nodiscard]] E readEnum( int32 bitCount )
        {
            const uint32 raw = readBits( bitCount );
            if ( hasFailed() )
                return E{};
            if ( raw >= static_cast<uint32>( E::Count ) )
            {
                _bOverflow = SW_TRUE;
                return E{};
            }
            return static_cast<E>( raw );
        }
        /** @brief `writeVarUint` 로 쓴 개수를 읽습니다. @p maxCount 를 넘으면 0 이고 `hasFailed` 가 섭니다(받은 수를 믿고 잡지 않는다). */
        [[nodiscard]] uint32 readCount( uint32 maxCount );
        /**
         * @brief 본문을 다 읽었는지 봅니다. 넘쳤거나, 8 비트 이상 남았거나, 마지막 채움 비트가 0 이 아니면 false 이고 `hasFailed` 를 세웁니다.
         * @details 스키마 결합형 본문의 남는 비트 규칙(`LayoutReadResult::TrailingData`)과 같다 — 손 본문도 끝에서 부른다.
         */
        [[nodiscard]] bool readEnd();

        bool  hasFailed() const { return _bOverflow != SW_FALSE; }
        int32 getBitsRemaining() const { return _bitCapacity - _bitPosition; }
        int32 getBitPosition() const { return _bitPosition; }

    private:
        /** @brief 남은 비트에 @p byteCount 바이트가 있는가입니다(음수 · 넘침은 false). */
        bool                hasBytes( int32 byteCount ) const;
        [[nodiscard]] bool  readBlobSize( int32 maxSize, int32& outSize );
        [[nodiscard]] int64 readRangedInt64( int64 minValue, int64 maxValue );

    private:
        const uint8* _pData;
        int32        _bitCapacity;
        int32        _bitPosition;
        uint8        _bOverflow;
    };

    // 몸통은 .cpp 에 있고 받는 형식만 구체화한다. 다른 형식은 몸통 없는 구체화(-Wundefined-func-template)로 컴파일에서 걸린다.
    // DLL 너머에서 부르므로 정의(.cpp 의 `template SW_API …`)는 내보내고 선언은 가져온다.
    extern template SW_API_EXTERN_TEMPLATE uint64 BitReader::readVarUint<uint64>();
    extern template SW_API_EXTERN_TEMPLATE uint32 BitReader::readVarUint<uint32>();
    extern template SW_API_EXTERN_TEMPLATE int32  BitReader::readVarUint<int32>();
    extern template SW_API_EXTERN_TEMPLATE int64  BitReader::readVarUint<int64>();
    extern template SW_API_EXTERN_TEMPLATE int64  BitReader::readVarInt<int64>();
    extern template SW_API_EXTERN_TEMPLATE int32  BitReader::readVarInt<int32>();
} // namespace sw
