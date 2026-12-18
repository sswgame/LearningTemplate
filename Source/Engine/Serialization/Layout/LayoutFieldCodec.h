/**
 * @file LayoutFieldCodec.h
 * @brief 스키마 결합형 직렬화(`LayoutSerializer`)의 칸 인코딩 도우미입니다. 해석기(`LayoutSerializer.cpp`)와 그 테스트만 읽는다 — 널리 읽는 진입점 헤더에 두지 않는다.
 */
#pragma once
#include "Core/Serialization/BitWriter.h"

#include "Engine/Serialization/Layout/LayoutSerializer.h"

#include <limits>
#include <type_traits>

namespace sw
{
    /**
     * @brief 해석기가 필드마다 부르는 인코딩 도우미입니다. 사용자 코드는 `LayoutSerializer` 을 씁니다.
     * @details 범위 밖 정수, `MaxCount` 초과, 등록되지 않은 열거자, 허용 범위 밖 실수는 쓰기 실패입니다. `BitWriter::writeInt` 처럼 잘라 쓰지 않습니다.
     *          `Step` 을 적은 실수만 손실 인코딩이므로 쓸 때 경계로 자릅니다. 읽을 때는 무엇도 자르지 않고 범위를 벗어나면 OutOfRange 입니다.
     */
    struct SW_API LayoutFieldCodec
    {
        /** @brief 정수 경계를 적지 않은 쪽입니다. */
        static constexpr int64 kNoLowerBound = std::numeric_limits<int64>::min();
        static constexpr int64 kNoUpperBound = std::numeric_limits<int64>::max();
        /** @brief 실수 경계를 적지 않은 쪽입니다. */
        static constexpr float64 kNoLowerFloatBound = -std::numeric_limits<float64>::infinity();
        static constexpr float64 kNoUpperFloatBound = std::numeric_limits<float64>::infinity();

        // ------------------------------------------------------------------------------
        // 1) 정수
        // ------------------------------------------------------------------------------
        /** @brief @p value 가 [@p minValue, @p maxValue] 안인지 봅니다. 부호 없는 64 비트의 큰 값도 맞게 비교합니다. */
        template <typename T>
        static bool isIntegerInRange( const T value, const int64 minValue, const int64 maxValue ) noexcept
        {
            if constexpr ( std::is_signed_v<T> )
            {
                const int64 signedValue = static_cast<int64>( value );
                return minValue <= signedValue && signedValue <= maxValue;
            }
            else
            {
                const uint64 unsignedValue = static_cast<uint64>( value );
                if ( unsignedValue > static_cast<uint64>( kNoUpperBound ) )
                    return maxValue == kNoUpperBound;
                const int64 signedValue = static_cast<int64>( unsignedValue );
                return minValue <= signedValue && signedValue <= maxValue;
            }
        }

        /** @brief [@p minValue, @p maxValue] 범위 정수를 범위 비트 수로 씁니다. 범위 밖이면 쓰지 않고 false 입니다. */
        template <typename T>
        [[nodiscard]] static bool writeRangedInteger( BitWriter& writer, const T value, const int64 minValue, const int64 maxValue )
        {
            if ( isRangeEncodable( minValue, maxValue ) == false || isIntegerInRange( value, minValue, maxValue ) == false )
                return false;
            writeRangedOffset( writer, static_cast<uint64>( value ) - static_cast<uint64>( minValue ), minValue, maxValue ); // 부호 없는 뺄셈이라 64 비트 폭에서도 넘치지 않는다
            return true;
        }

        /** @brief `writeRangedInteger` 로 쓴 값을 읽습니다. 범위나 @p T 를 넘으면 OutOfRange 입니다. */
        template <typename T>
        static LayoutReadResult readRangedInteger( BitReader& reader, const int64 minValue, const int64 maxValue, T& outValue )
        {
            if ( isRangeEncodable( minValue, maxValue ) == false )
                return LayoutReadResult::OutOfRange;
            const uint64 offset = readRangedOffset( reader, minValue, maxValue );
            if ( offset > static_cast<uint64>( maxValue ) - static_cast<uint64>( minValue ) )
                return LayoutReadResult::OutOfRange;
            const int64 value = static_cast<int64>( static_cast<uint64>( minValue ) + offset );
            if ( isRepresentable<T>( value ) == false )
                return LayoutReadResult::OutOfRange;
            outValue = static_cast<T>( value );
            return LayoutReadResult::Ok;
        }

        /** @brief 범위가 없거나 한쪽만 있는 정수를 가변 길이로 씁니다. 부호가 있으면 지그재그입니다. 경계 밖이면 false 입니다. */
        template <typename T>
        [[nodiscard]] static bool writeVarInteger( BitWriter& writer, const T value, const int64 minValue, const int64 maxValue )
        {
            if ( isIntegerInRange( value, minValue, maxValue ) == false )
                return false;
            if constexpr ( std::is_signed_v<T> )
                writer.writeVarInt( static_cast<int64>( value ) );
            else
                writer.writeVarUint( static_cast<uint64>( value ) );
            return true;
        }

        /** @brief `writeVarInteger` 로 쓴 값을 읽습니다. @p T 나 경계를 넘으면 OutOfRange 입니다. */
        template <typename T>
        static LayoutReadResult readVarInteger( BitReader& reader, const int64 minValue, const int64 maxValue, T& outValue )
        {
            T value{};
            if constexpr ( std::is_signed_v<T> )
            {
                const int64 raw = reader.readVarInt();
                if ( isRepresentable<T>( raw ) == false )
                    return LayoutReadResult::OutOfRange;
                value = static_cast<T>( raw );
            }
            else
            {
                const uint64 raw = reader.readVarUint();
                if ( raw > static_cast<uint64>( std::numeric_limits<T>::max() ) )
                    return LayoutReadResult::OutOfRange;
                value = static_cast<T>( raw );
            }
            if ( isIntegerInRange( value, minValue, maxValue ) == false )
                return LayoutReadResult::OutOfRange;
            outValue = value;
            return LayoutReadResult::Ok;
        }

        // ------------------------------------------------------------------------------
        // 2) 실수
        // ------------------------------------------------------------------------------
        /** @brief 32 비트 원본 비트를 씁니다. 경계가 있으면 그 안이어야 합니다(NaN 은 실패입니다). */
        [[nodiscard]] static bool writeBoundedFloat32( BitWriter& writer, float32 value, float64 minValue, float64 maxValue );
        static LayoutReadResult   readBoundedFloat32( BitReader& reader, float64 minValue, float64 maxValue, float32& outValue );
        /** @brief 64 비트 원본 비트입니다. 경계 없는 칸의 유한 검사는 부르는 쪽(`LayoutSerializer` 의 칸 읽기 · 쓰기)이 합니다. */
        static void                  writeFloat64( BitWriter& writer, float64 value );
        [[nodiscard]] static float64 readFloat64( BitReader& reader );
        [[nodiscard]] static bool    writeBoundedFloat64( BitWriter& writer, float64 value, float64 minValue, float64 maxValue );
        static LayoutReadResult      readBoundedFloat64( BitReader& reader, float64 minValue, float64 maxValue, float64& outValue );
        /**
         * @brief `Step` 양자화입니다. 범위 밖 값은 경계로 자릅니다. `Step` 을 적은 필드만 이 손실이 있습니다.
         * @details 칸 번호 [0, 칸 수] 를 범위 비트 수로 씁니다. 칸 수와 칸 값은 `readQuantizedFloat32` 와 같은 함수로 구해 두 쪽이 어긋나지 않습니다.
         * @return NaN · 무한대 값, 비거나 뒤집힌 범위, 0 이하 간격, 32 비트를 넘는 칸 수이면 false
         */
        [[nodiscard]] static bool writeQuantizedFloat32( BitWriter& writer, float32 value, float32 minValue, float32 maxValue, float32 step );
        /** @brief 칸 번호가 칸 수를 넘으면 자르지 않고 OutOfRange 입니다. 범위가 쓸 수 없는 모양이어도 OutOfRange 입니다. */
        static LayoutReadResult readQuantizedFloat32( BitReader& reader, float32 minValue, float32 maxValue, float32 step, float32& outValue );
        /** @brief 비트 패턴 비교입니다. `NaN == NaN` 은 참이고 `-0 == +0` 은 거짓입니다(같은 바이트를 만드는지와 같은 뜻입니다). */
        static bool isBitEqual( float32 a, float32 b ) noexcept;
        static bool isBitEqual( float64 a, float64 b ) noexcept;

        // ------------------------------------------------------------------------------
        // 3) 개수 · 문자열 · 열거형 비트
        // ------------------------------------------------------------------------------
        /** @brief [0, @p maxCount] 개수를 씁니다. 넘으면 잘라 쓰지 않고 false 입니다. */
        [[nodiscard]] static bool writeCount( BitWriter& writer, size_t count, uint32 maxCount );
        /**
         * @brief [0, @p maxCount] 개수를 읽습니다. 넘으면 OutOfRange 입니다.
         * @param minElementBits 원소 하나가 스트림에서 적어도 차지하는 비트입니다. 0 이 아니면 남은 비트에 담길 수 없는 개수를 할당 전에 Truncated 로 거릅니다
         *        (`ReadLimits::canHoldCount` — 위조된 개수가 `maxCount` 까지 자리를 잡지 않게). 0 이면(원소가 0 비트일 수 있으면) 상한만 봅니다.
         */
        static LayoutReadResult readCount( BitReader& reader, uint32 maxCount, uint32 minElementBits, uint32& outCount );
        /** @brief 길이(개수 규칙)와 문자마다 8 비트입니다. */
        [[nodiscard]] static bool writeString( BitWriter& writer, const string& value, uint32 maxCount );
        static LayoutReadResult   readString( BitReader& reader, uint32 maxCount, string& outValue );
        /** @brief 비트 수(개수 규칙)와 비트마다 1 비트입니다. 원소 주소 없이 값으로 읽고 씁니다(`DynamicBitset`). */
        [[nodiscard]] static bool writeBitset( BitWriter& writer, const DynamicBitset& value, uint32 maxCount );
        static LayoutReadResult   readBitset( BitReader& reader, uint32 maxCount, DynamicBitset& outValue );

    private:
        /** @brief 범위 비트 수로 쓸 수 있는 범위인지(뒤집히지 않았는지) 봅니다. 폭은 64 비트까지다. 필드 이름 범위는 실행 시간에 정해지므로 매번 봅니다. */
        static bool                 isRangeEncodable( int64 minValue, int64 maxValue ) noexcept;
        static void                 writeRangedOffset( BitWriter& writer, uint64 offset, int64 minValue, int64 maxValue );
        [[nodiscard]] static uint64 readRangedOffset( BitReader& reader, int64 minValue, int64 maxValue );
        /** @brief 양자화 칸 수(가장 큰 칸 번호)입니다. 쓰기와 읽기가 이 함수 하나로 구합니다. 쓸 수 없는 범위이면 false 입니다. */
        [[nodiscard]] static bool tryComputeQuantizedIndexCount( float32 minValue, float32 maxValue, float32 step, uint32& outIndexCount );

        template <typename T>
        static bool isRepresentable( const int64 value ) noexcept
        {
            if constexpr ( std::is_signed_v<T> )
                return static_cast<int64>( std::numeric_limits<T>::min() ) <= value && value <= static_cast<int64>( std::numeric_limits<T>::max() );
            else
                return 0 <= value && static_cast<uint64>( value ) <= static_cast<uint64>( std::numeric_limits<T>::max() );
        }
    };
} // namespace sw
