#include "pch.h"

#include "Core/Math/Color.h"

#include "Core/Base/CharUtil.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"

namespace sw
{
    namespace
    {
        struct ColorInternal
        {
            /** @brief 색상환의 구간 수입니다(빨강 → 노랑 → 초록 → 청록 → 파랑 → 자홍). */
            static constexpr float32 kHueSectorCount = 6.0f;
            /** @brief 초록 · 파랑이 가장 큰 채널일 때 색상이 시작하는 구간입니다. */
            static constexpr float32 kGreenSector = 2.0f;
            static constexpr float32 kBlueSector  = 4.0f;

            /** @brief 0~1 로 자르고 가장 가까운 바이트로 바꿉니다. NaN 은 0 입니다 — `clamp` 는 NaN 을 그대로 넘겨 정수 변환이 정의되지 않았다. */
            static uint32 toByte( const float32 channel ) noexcept
            {
                return static_cast<uint32>( unorm8::fromFloat( channel ).getRaw() );
            }

            /** @brief 바이트 값(0~255)을 0~1 로 바꿉니다. */
            static float32 fromByte( const uint32 byte ) noexcept
            {
                return unorm8::fromRaw( static_cast<uint8>( byte ) ).toFloat();
            }

            static float32 srgbToLinear( const float32 value ) noexcept
            {
                if ( value <= 0.04045f )
                    return value / 12.92f;
                return std::pow( ( value + 0.055f ) / 1.055f, 2.4f );
            }

            /** @brief 색상환 구간 하나에서 폭을 받는 채널과 구간 안 위치를 받는 채널(0 빨강 · 1 초록 · 2 파랑)입니다. */
            struct HueSectorChannel
            {
                uint8 _spanChannel;
                uint8 _secondChannel;
            };

            /** @brief 구간마다의 채널입니다. 줄 수가 구간 수와 다르면 아래 static_assert 가 멈춘다. */
            static constexpr HueSectorChannel kArrHueSectorChannel[] = {
                {0, 1}, // 빨강 → 노랑
                {1, 0}, // 노랑 → 초록
                {1, 2}, // 초록 → 청록
                {2, 1}, // 청록 → 파랑
                {2, 0}, // 파랑 → 자홍
                {0, 2}, // 자홍 → 빨강
            };
            static_assert( SW_COUNT_OF( kArrHueSectorChannel ) == static_cast<size_t>( kHueSectorCount ), "a channel row per hue sector" );

            /**
             * @brief 색상(0~1) · 채도 폭(span: 가장 큰 채널 − 가장 작은 채널) · 밝기 바닥(@p minimum)에서 RGB 를 만듭니다. HSV 는 폭 = 명도 × 채도, 바닥 = 명도 − 폭이다.
             * @details 색상환은 여섯 구간(빨강 → 노랑 → 초록 → 청록 → 파랑 → 자홍)이고, 구간마다 가장 큰 채널이 폭, 둘째 채널이 구간 안 위치만큼이다.
             */
            static Color makeFromHueSpan( const float32 hue, const float32 span, const float32 minimum, const float32 alpha ) noexcept
            {
                const float32 sector = MathUtil::repeat( hue, 1.0f ) * kHueSectorCount;
                const float32 second = span * ( 1.0f - MathUtil::abs( MathUtil::fmod( sector, 2.0f ) - 1.0f ) );
                // repeat 가 1 에 아주 가까운 값을 내면 sector 가 6 이 될 수 있어 마지막 구간으로 접는다. NaN 색상은 첫 구간이다(정수 변환 전에 접는다)
                const HueSectorChannel& row       = kArrHueSectorChannel[MathUtil::floorToIntClamped<size_t>( sector, 0, SW_COUNT_OF( kArrHueSectorChannel ) - 1 )];
                float32                 arrRGB[3] = {};
                arrRGB[row._spanChannel]          = span;
                arrRGB[row._secondChannel]        = second;
                return Color{ arrRGB[0] + minimum, arrRGB[1] + minimum, arrRGB[2] + minimum, alpha };
            }

            /** @brief RGB 의 색상(0~1)입니다. @p maximum · @p span 는 세 채널의 최댓값과 (최댓값 − 최솟값)이고, 폭이 0 이면 0 입니다. */
            static float32 computeHue( const Color& color, const float32 maximum, const float32 span ) noexcept
            {
                if ( span <= 0.0f )
                    return 0.0f;
                float32 sector = 0.0f;
                if ( maximum == color._r )
                    sector = ( color._g - color._b ) / span;
                else if ( maximum == color._g )
                    sector = ( color._b - color._r ) / span + kGreenSector;
                else
                    sector = ( color._r - color._g ) / span + kBlueSector;
                return MathUtil::repeat( sector / kHueSectorCount, 1.0f );
            }

            /// @brief 색온도 범위(K)입니다. 언리얼 `MakeFromColorTemperature` 와 같다.
            static constexpr float32 kMinTemperature = 1000.0f;
            static constexpr float32 kMaxTemperature = 15000.0f;
            /// @brief CIE 1960 UCS 흑체 궤적 근사(Krystek 1985)의 계수입니다. u · v 가 각각 (1, T, T²) 와 분자 계수의 내적 ÷ 분모 계수의 내적이다.
            static constexpr float3 kBlackBodyUNumerator{ 0.860117757f, 1.54118254e-4f, 1.28641212e-7f };
            static constexpr float3 kBlackBodyUDenominator{ 1.0f, 8.42420235e-4f, 7.08145163e-7f };
            static constexpr float3 kBlackBodyVNumerator{ 0.317398726f, 4.22806245e-5f, 4.20481691e-8f };
            static constexpr float3 kBlackBodyVDenominator{ 1.0f, -2.89741816e-5f, 1.61456053e-7f };
            /// @brief (u, v) → (x, y) 의 계수 — x = 3u / (2u - 8v + 4), y = 2v / (같은 분모).
            static constexpr float3 kUVToXY{ 3.0f, 8.0f, 4.0f };
            /// @brief XYZ → 선형 Rec.709 RGB 행렬의 세 행(sRGB 원색 · D65)입니다.
            static constexpr float3 kXYZToRed{ 3.2404542f, -1.5371385f, -0.4985314f };
            static constexpr float3 kXYZToGreen{ -0.9692660f, 1.8760108f, 0.0415560f };
            static constexpr float3 kXYZToBlue{ 0.0556434f, -0.2040259f, 1.0572252f };

            /** @brief 온도 @p temperature 에서 흑체 궤적 근사의 좌표 하나(u 또는 v)를 냅니다. */
            static float32 computeBlackBodyCoordinate( const float3& numerator, const float3& denominator, const float32 temperature ) noexcept
            {
                const float3 terms{ 1.0f, temperature, temperature * temperature };
                return terms.dot( numerator ) / terms.dot( denominator );
            }

            static float32 linearToSRGB( const float32 value ) noexcept
            {
                if ( value <= 0.0031308f )
                    return value * 12.92f;
                return 1.055f * std::pow( value, 1.0f / 2.4f ) - 0.055f;
            }
        };
    } // namespace

    const Color Color::kWhite{ 1.0f, 1.0f, 1.0f, 1.0f };
    const Color Color::kBlack{ 0.0f, 0.0f, 0.0f, 1.0f };
    const Color Color::kRed{ 1.0f, 0.0f, 0.0f, 1.0f };
    const Color Color::kGreen{ 0.0f, 1.0f, 0.0f, 1.0f };
    const Color Color::kBlue{ 0.0f, 0.0f, 1.0f, 1.0f };
    const Color Color::kYellow{ 1.0f, 1.0f, 0.0f, 1.0f };
    const Color Color::kCyan{ 0.0f, 1.0f, 1.0f, 1.0f };
    const Color Color::kMagenta{ 1.0f, 0.0f, 1.0f, 1.0f };
    const Color Color::kGray{ 0.5f, 0.5f, 0.5f, 1.0f };
    const Color Color::kTransparent{ 0.0f, 0.0f, 0.0f, 0.0f };

    Color Color::fromRGBA( const uint32 packed ) noexcept
    {
        return Color{ ColorInternal::fromByte( BitUtil::getByte( packed, 3 ) ), ColorInternal::fromByte( BitUtil::getByte( packed, 2 ) ), ColorInternal::fromByte( BitUtil::getByte( packed, 1 ) ), ColorInternal::fromByte( BitUtil::getByte( packed, 0 ) ) };
    }

    Color Color::fromArgb( const uint32 packed ) noexcept
    {
        return Color{ ColorInternal::fromByte( BitUtil::getByte( packed, 2 ) ), ColorInternal::fromByte( BitUtil::getByte( packed, 1 ) ), ColorInternal::fromByte( BitUtil::getByte( packed, 0 ) ), ColorInternal::fromByte( BitUtil::getByte( packed, 3 ) ) };
    }

    Color Color::fromAbgr( const uint32 packed ) noexcept
    {
        return Color{ ColorInternal::fromByte( BitUtil::getByte( packed, 0 ) ), ColorInternal::fromByte( BitUtil::getByte( packed, 1 ) ), ColorInternal::fromByte( BitUtil::getByte( packed, 2 ) ), ColorInternal::fromByte( BitUtil::getByte( packed, 3 ) ) };
    }

    bool Color::fromHex( string_view text, Color& outColor ) noexcept
    {
        if ( text.empty() == false && text.front() == '#' )
            text.remove_prefix( 1 );
        const size_t digitCount            = text.size();
        const bool   bInvalidHexDigitCount = digitCount != 3 && digitCount != 4 && digitCount != 6 && digitCount != 8;
        if ( bInvalidHexDigitCount )
            return false;

        uint32       arrChannel[4]{ 0, 0, 0, 255 };
        const bool   bShort       = digitCount <= 4;
        const size_t channelCount = bShort ? digitCount : digitCount / 2;
        for ( size_t channelIndex = 0; channelIndex < channelCount; ++channelIndex )
        {
            uint32 high    = 0;
            uint32 low     = 0;
            bool   bParsed = false;
            if ( bShort )
            {
                bParsed = CharUtil::tryParseHexDigit( text[channelIndex], high );
                low     = high;
            }
            else
            {
                bParsed = CharUtil::tryParseHexDigit( text[channelIndex * 2], high ) && CharUtil::tryParseHexDigit( text[channelIndex * 2 + 1], low );
            }
            if ( bParsed == false )
                return false;
            arrChannel[channelIndex] = high * 16 + low;
        }
        outColor = Color{ ColorInternal::fromByte( arrChannel[0] ), ColorInternal::fromByte( arrChannel[1] ), ColorInternal::fromByte( arrChannel[2] ), ColorInternal::fromByte( arrChannel[3] ) };
        return true;
    }

    uint32 Color::toRGBA() const noexcept
    {
        return BitUtil::packBytes( ColorInternal::toByte( _r ), ColorInternal::toByte( _g ), ColorInternal::toByte( _b ), ColorInternal::toByte( _a ) );
    }

    uint32 Color::toArgb() const noexcept
    {
        return BitUtil::packBytes( ColorInternal::toByte( _a ), ColorInternal::toByte( _r ), ColorInternal::toByte( _g ), ColorInternal::toByte( _b ) );
    }

    uint32 Color::toAbgr() const noexcept
    {
        return BitUtil::packBytes( ColorInternal::toByte( _a ), ColorInternal::toByte( _b ), ColorInternal::toByte( _g ), ColorInternal::toByte( _r ) );
    }

    Color Color::fromHueSaturationValue( const float32 hue, const float32 saturation, const float32 value, const float32 alpha ) noexcept
    {
        const float32 span = value * saturation;
        return ColorInternal::makeFromHueSpan( hue, span, value - span, alpha );
    }

    float3 Color::toHueSaturationValue() const noexcept
    {
        const float32 maximum = MathUtil::max( _r, MathUtil::max( _g, _b ) );
        const float32 span    = maximum - MathUtil::min( _r, MathUtil::min( _g, _b ) );
        return float3{ ColorInternal::computeHue( *this, maximum, span ), maximum > 0.0f ? span / maximum : 0.0f, maximum };
    }

    bool Color::nearEqual( const Color& other, const float32 tolerance ) const noexcept
    {
        return MathUtil::nearEqual( _r, other._r, tolerance ) && MathUtil::nearEqual( _g, other._g, tolerance ) && MathUtil::nearEqual( _b, other._b, tolerance ) &&
               MathUtil::nearEqual( _a, other._a, tolerance );
    }

    void Color::toHex( utf8 ( &outText )[10] ) const noexcept
    {
        outText[0] = '#';
        CharUtil::writeHexDigits( outText + 1, toRGBA(), 8, HexCase::Upper );
        outText[9] = '\0';
    }

    Color Color::saturate() const noexcept
    {
        return Color{ MathUtil::clamp( _r, 0.0f, 1.0f ), MathUtil::clamp( _g, 0.0f, 1.0f ), MathUtil::clamp( _b, 0.0f, 1.0f ), MathUtil::clamp( _a, 0.0f, 1.0f ) };
    }

    Color Color::toLinear() const noexcept
    {
        return Color{ ColorInternal::srgbToLinear( _r ), ColorInternal::srgbToLinear( _g ), ColorInternal::srgbToLinear( _b ), _a };
    }

    Color Color::toSRGB() const noexcept
    {
        return Color{ ColorInternal::linearToSRGB( _r ), ColorInternal::linearToSRGB( _g ), ColorInternal::linearToSRGB( _b ), _a };
    }

    float3 Color::decodeSRGB( const float3& srgb ) noexcept
    {
        return float3{ ColorInternal::srgbToLinear( srgb._x ), ColorInternal::srgbToLinear( srgb._y ), ColorInternal::srgbToLinear( srgb._z ) };
    }

    float4 Color::decodeSRGB( const float4& srgb ) noexcept
    {
        return float4{ ColorInternal::srgbToLinear( srgb._x ), ColorInternal::srgbToLinear( srgb._y ), ColorInternal::srgbToLinear( srgb._z ), srgb._w };
    }

    float32 Color::decodeSRGB( const float32 srgb ) noexcept
    {
        return ColorInternal::srgbToLinear( srgb );
    }

    float32 Color::encodeSRGB( const float32 linear ) noexcept
    {
        return ColorInternal::linearToSRGB( linear );
    }

    float4 SRGBColor::toLinear() const noexcept
    {
        return float4{ ColorInternal::srgbToLinear( _r ), ColorInternal::srgbToLinear( _g ), ColorInternal::srgbToLinear( _b ), _a };
    }

    float3 SRGBColor::toLinearRGB() const noexcept
    {
        return float3{ ColorInternal::srgbToLinear( _r ), ColorInternal::srgbToLinear( _g ), ColorInternal::srgbToLinear( _b ) };
    }

    PackedFloats PackedValueTraits<SRGBColor>::toFloats( const SRGBColor& value ) noexcept
    {
        PackedFloats result{};
        result._arrValue[0] = value._r;
        result._arrValue[1] = value._g;
        result._arrValue[2] = value._b;
        result._arrValue[3] = value._a;
        return result;
    }

    SRGBColor PackedValueTraits<SRGBColor>::fromFloats( const PackedFloats& floats ) noexcept
    {
        return SRGBColor{ floats._arrValue[0], floats._arrValue[1], floats._arrValue[2], floats._arrValue[3] };
    }

    float3 Color::fromTemperature( const float32 kelvin ) noexcept
    {
        using Internal            = ColorInternal;
        const float32 temperature = MathUtil::clamp( kelvin, Internal::kMinTemperature, Internal::kMaxTemperature );
        const float32 u           = Internal::computeBlackBodyCoordinate( Internal::kBlackBodyUNumerator, Internal::kBlackBodyUDenominator, temperature );
        const float32 v           = Internal::computeBlackBodyCoordinate( Internal::kBlackBodyVNumerator, Internal::kBlackBodyVDenominator, temperature );
        // CIE 1960 (u, v) → CIE 1931 (x, y), 그리고 Y = 1 인 XYZ.
        const float32 denominator = 2.0f * u - Internal::kUVToXY._y * v + Internal::kUVToXY._z;
        const float32 x           = Internal::kUVToXY._x * u / denominator;
        const float32 y           = 2.0f * v / denominator;
        const float3  xyz{ x / y, 1.0f, ( 1.0f - x - y ) / y };
        return float3{ MathUtil::max( xyz.dot( Internal::kXYZToRed ), 0.0f ), MathUtil::max( xyz.dot( Internal::kXYZToGreen ), 0.0f ), MathUtil::max( xyz.dot( Internal::kXYZToBlue ), 0.0f ) };
    }
} // namespace sw
