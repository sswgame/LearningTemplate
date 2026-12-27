/**
 * @file Color.h
 * @brief RGBA 색 값 타입 `Color` 입니다 — 부동소수점(0~1) 4채널과 8비트 패킹(`toRGBA` · `toArgb` · `toAbgr`) · 16진 글자 · sRGB 변환을 한곳에 둡니다.
 * @details 엔진 · 에디터 · UI · 디버그 그리기가 `float4` 필드와 손으로 만든 `uint32` 패킹을 따로 들고 있던 것을 대신합니다.
 *          저장 값은 입력 그대로입니다(감마 · 선형 가정을 하지 않는다) — 이 값이 sRGB 인지 선형인지는 쓰는 쪽이 알고, `toLinear` · `toSRGB` 로 바꿉니다.
 *          패킹 이름은 가장 높은 바이트부터 채널 순서로 읽습니다: `toRGBA` 는 `0xRRGGBBAA`, `toArgb` 는 `0xAARRGGBB`, `toAbgr` 는 `0xAABBGGRR` 입니다.
 *          `toAbgr` 는 리틀엔디안 메모리에서 바이트가 R, G, B, A 순으로 놓이는 값이라 `DXGI_FORMAT_R8G8B8A8_UNORM` 텍스처 · ImGui `IM_COL32` 와 같습니다.
 *          적는 색 규칙: 에셋 · 컴포넌트에 적는 색은 sRGB 다. 리플렉션 칸은 `SRGBColor` 형식으로 적고 선형 값은 그 형식의 `toLinear` 로만 얻는다.
 *          HDR 로 적은 색(1 넘는 세기)은 선형이라 `float3` · `float4` 칸(`ColorHDR`)이고 풀지 않는다. UI(Canvas · ImGui)는 감마 공간 그대로라 풀지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /**
     * @struct Color
     * @brief 4채널(R · G · B · A) 부동소수점 색입니다. 채널은 보통 0~1 이지만 HDR 값(1 초과)도 담습니다 — 패킹할 때만 0~1 로 자릅니다.
     */
    struct SW_API Color final
    {
        static constexpr uint8   kOpaqueByte     = 255;     ///< 바이트 채널의 최댓값(불투명 알파)
        static constexpr uint32  kHexTextSize    = 10;      ///< `#RRGGBBAA` 와 끝 NUL
        static constexpr float32 kLuminanceRed   = 0.2126f; ///< 지각 밝기 가중치(Rec. 709)
        static constexpr float32 kLuminanceGreen = 0.7152f;
        static constexpr float32 kLuminanceBlue  = 0.0722f;

        float32 _r{ 1.0f };
        float32 _g{ 1.0f };
        float32 _b{ 1.0f };
        float32 _a{ 1.0f };

        constexpr Color() noexcept = default;
        constexpr Color( const float32 r, const float32 g, const float32 b, const float32 a = 1.0f ) noexcept
            : _r{ r }
            , _g{ g }
            , _b{ b }
            , _a{ a }
        {
        }

        // ------------------------------------------------------------------------------
        // 1) 만들기 — 8비트 패킹 · 바이트 · float4 · 16진 글자
        // ------------------------------------------------------------------------------
        /** @brief `0xRRGGBBAA` 에서 만듭니다. */
        [[nodiscard]] static Color fromRGBA( uint32 packed ) noexcept;
        /** @brief `0xAARRGGBB` 에서 만듭니다(D3D 의 `D3DCOLOR` · `DXGI_FORMAT_B8G8R8A8_UNORM` 의 정수 값). */
        [[nodiscard]] static Color fromArgb( uint32 packed ) noexcept;
        /** @brief 0~255 바이트 채널에서 만듭니다. */
        [[nodiscard]] static constexpr Color fromBytes( const uint8 r, const uint8 g, const uint8 b, const uint8 a = kOpaqueByte ) noexcept
        {
            return Color{ static_cast<float32>( r ) * kByteToUnit, static_cast<float32>( g ) * kByteToUnit, static_cast<float32>( b ) * kByteToUnit, static_cast<float32>( a ) * kByteToUnit };
        }
        /** @brief `float4`(x=R, y=G, z=B, w=A)에서 만듭니다. */
        [[nodiscard]] static constexpr Color fromFloat4( const float4& value ) noexcept { return Color{ value._x, value._y, value._z, value._w }; }
        /**
         * @brief `#RGB` · `#RGBA` · `#RRGGBB` · `#RRGGBBAA`(앞의 `#` 는 생략 가능, 대소문자 무관)에서 만듭니다.
         * @return 글자가 형식에 맞지 않으면 false 이고 @p outColor 는 바뀌지 않습니다.
         */
        [[nodiscard]] static bool fromHex( string_view text, Color& outColor ) noexcept;
        /**
         * @brief 색상(@p hue, 0~1 — 1 이 한 바퀴, 밖은 감는다) · 채도 · 명도(HSV)에서 만듭니다. ImGui `ColorConvertHSVtoRGB` · 유니티 `Color.HSVToRGB` 와 같은 범위입니다.
         */
        [[nodiscard]] static Color fromHueSaturationValue( float32 hue, float32 saturation, float32 value, float32 alpha = 1.0f ) noexcept;

        // ------------------------------------------------------------------------------
        // 2) 내보내기
        // ------------------------------------------------------------------------------
        /** @brief `0xRRGGBBAA` 로 패킹합니다. 채널은 0~1 로 자르고 가장 가까운 바이트로 반올림합니다. */
        [[nodiscard]] uint32 toRGBA() const noexcept;
        /** @brief `0xAARRGGBB` 로 패킹합니다. */
        [[nodiscard]] uint32 toArgb() const noexcept;
        /** @brief `0xAABBGGRR` 로 패킹합니다(ImGui `IM_COL32` 와 같은 값). */
        [[nodiscard]] uint32 toAbgr() const noexcept;
        /** @brief `float4`(x=R, y=G, z=B, w=A)로 바꿉니다. */
        [[nodiscard]] constexpr float4 toFloat4() const noexcept { return float4{ _r, _g, _b, _a }; }
        /** @brief `#RRGGBBAA` 글자를 @p outText 에 씁니다(끝의 NUL 까지 10 칸, `fromHex` 로 되돌릴 수 있다). */
        void toHex( utf8 ( &outText )[kHexTextSize] ) const noexcept;
        /** @brief HSV (색상 0~1, 채도, 명도)입니다. 무채색(채도 0)이면 색상은 0 입니다. `fromHueSaturationValue` 의 역이고 알파는 담지 않습니다(유니티 `Color.RGBToHSV`). */
        [[nodiscard]] float3 toHueSaturationValue() const noexcept;

        // ------------------------------------------------------------------------------
        // 3) 가공 — 알파 · 보간 · 밝기 · 색 공간
        // ------------------------------------------------------------------------------
        /** @brief 알파만 바꾼 색입니다. */
        [[nodiscard]] constexpr Color withAlpha( const float32 alpha ) const noexcept { return Color{ _r, _g, _b, alpha }; }
        /** @brief 알파를 @p factor 배한 색입니다(페이드). */
        [[nodiscard]] constexpr Color scaleAlpha( const float32 factor ) const noexcept { return Color{ _r, _g, _b, _a * factor }; }
        /** @brief 채널마다 @p from 에서 @p to 로 @p t 만큼 섞은 색입니다(t 는 자르지 않는다). */
        [[nodiscard]] static constexpr Color lerp( const Color& from, const Color& to, const float32 t ) noexcept
        {
            return Color{ MathUtil::lerpDelta( from._r, to._r, t ), MathUtil::lerpDelta( from._g, to._g, t ), MathUtil::lerpDelta( from._b, to._b, t ), MathUtil::lerpDelta( from._a, to._a, t ) };
        }
        /** @brief RGB 를 @p factor 배한 색입니다(알파는 그대로). 1 보다 작으면 어둡고 크면 밝습니다. */
        [[nodiscard]] constexpr Color scaleBrightness( const float32 factor ) const noexcept { return Color{ _r * factor, _g * factor, _b * factor, _a }; }
        /** @brief 네 채널을 모두 0~1 로 자른 색입니다(HDR 값 · 밝기를 키운 값을 화면 색으로 쓸 때). */
        [[nodiscard]] Color saturate() const noexcept;
        /** @brief 이 색을 sRGB 값으로 보고 선형 값으로 바꿉니다(알파는 그대로). */
        [[nodiscard]] Color toLinear() const noexcept;
        /** @brief 이 색을 선형 값으로 보고 sRGB 값으로 바꿉니다(알파는 그대로). */
        [[nodiscard]] Color toSRGB() const noexcept;
        /** @brief sRGB 로 적은 RGB 를 선형으로 풉니다. 적은 색을 렌더 설정 · 셰이더 상수로 넘기는 경계에서 부른다(파일 머리의 적는 색 규칙). */
        [[nodiscard]] static float3 decodeSRGB( const float3& srgb ) noexcept;
        /** @brief RGB 만 풀고 알파(불투명도)는 그대로입니다. */
        [[nodiscard]] static float4 decodeSRGB( const float4& srgb ) noexcept;
        /** @brief 채널 하나를 풉니다. 색을 채널마다 따로 적는 칸(파이프라인 패스 값 `RenderPassValue`)이 쓴다. */
        [[nodiscard]] static float32 decodeSRGB( float32 srgb ) noexcept;
        /** @brief 선형 채널 하나를 sRGB 로 부호화합니다(`decodeSRGB` 의 역). 자르지 않는다. */
        [[nodiscard]] static float32 encodeSRGB( float32 linear ) noexcept;
        /**
         * @brief 흑체 색온도 @p kelvin 의 선형 RGB(Rec.709 원색, 휘도 Y = 1)입니다. 1000 K ~ 15000 K 로 자르고 음수 채널은 0 입니다.
         * @details 언리얼 `FLinearColor::MakeFromColorTemperature` 와 같은 길이다. 플랑크 궤적을 CIE 1960 UCS 의 유리 근사(Krystek 1985)로 짚고 xyY → XYZ → 선형 RGB 로 바꾼다.
         *          휘도가 1 이라 빛에 곱해도 밝기는 그대로이고 색만 바뀐다. 6500 K 는 거의 흰색이다(D65 와 조금 다르다).
         */
        [[nodiscard]] static float3 fromTemperature( float32 kelvin ) noexcept;
        /** @brief 지각 밝기(Rec.709 가중치, RGB 가 같은 색 공간일 때)입니다. */
        [[nodiscard]] constexpr float32 getLuminance() const noexcept { return getLuminance( float3{ _r, _g, _b } ); }
        /** @brief RGB 를 담은 벡터(텍스처 표본 · 렌더 타깃 값)의 지각 밝기입니다. 가중치는 이 한 곳에만 둔다. */
        [[nodiscard]] static constexpr float32 getLuminance( const float3& rgb ) noexcept { return rgb._x * kLuminanceRed + rgb._y * kLuminanceGreen + rgb._z * kLuminanceBlue; }

        /** @brief 네 채널의 차이가 모두 @p tolerance 보다 작으면 true 입니다(언리얼 `FLinearColor::Equals`). `==` 는 정확히 같아야 한다. */
        [[nodiscard]] bool isNearlyEqual( const Color& other, float32 tolerance ) const noexcept;

        constexpr bool operator==( const Color& other ) const noexcept { return _r == other._r && _g == other._g && _b == other._b && _a == other._a; }
        constexpr bool operator!=( const Color& other ) const noexcept { return ( *this == other ) == false; }

        // ------------------------------------------------------------------------------
        // 4) 이름 있는 색 — 알파 1 입니다
        // ------------------------------------------------------------------------------
        static const Color kWhite;
        static const Color kBlack;
        static const Color kRed;
        static const Color kGreen;
        static const Color kBlue;
        static const Color kYellow;
        static const Color kCyan;
        static const Color kMagenta;
        static const Color kGray;
        static const Color kTransparent; ///< (0, 0, 0, 0)

    private:
        static constexpr float32 kByteToUnit = 1.0f / 255.0f;
    };

    /**
     * @struct SRGBColor
     * @brief 사람이 적는 색 하나입니다. RGB 는 sRGB 로 부호화한 0~1 값이고 알파는 선형 불투명도입니다.
     * @details 에셋 · 컴포넌트 칸에 적는 색의 형식이다. 리플렉션이 이 형식을 보고 색 선택기로 편집하고 글은 `r,g,b,a` 로 읽고 쓴다(`ReflectBuiltins.xxx`).
     *          `float4` 로 암시 변환되지 않으므로 적은 값을 셰이더 상수에 그대로 넘기는 코드는 컴파일되지 않는다. 선형 값은 `toLinear` 로 얻고,
     *          감마 공간 그대로 쓰는 곳(UI, 패킹이 스스로 푸는 머티리얼 Color 매개변수)만 `toEncoded` 로 꺼낸다.
     *          HDR 색(1 넘는 세기)은 선형이라 이 형식이 아니라 `float3` · `float4`(`ColorHDR`)다.
     *          상용 엔진 대조: 언리얼은 `FColor`(sRGB) 와 `FLinearColor` 를 형식으로 가르고, 유니티 `Color` 는 인스펙터가 sRGB 이고 `.linear` 로 풀며,
     *          Godot 는 `srgb_to_linear` 를 부른다. 언리얼처럼 형식을 가르되 성분은 8 비트가 아닌 float32 다(데이터 글 · 인스펙터가 0~1 실수라서).
     */
    struct SW_API SRGBColor final
    {
        // `ReflectBuiltins.xxx` 의 Layout 칸이 이 이름을 본다(레이아웃 스키마 · 상태가 메모리 그대로 싣는다).
        float32 _r{ 1.0f };
        float32 _g{ 1.0f };
        float32 _b{ 1.0f };
        float32 _a{ 1.0f };

        constexpr SRGBColor() noexcept = default;
        constexpr SRGBColor( const float32 r, const float32 g, const float32 b, const float32 a = 1.0f ) noexcept
            : _r{ r }
            , _g{ g }
            , _b{ b }
            , _a{ a }
        {
        }

        /** @brief 선형 RGB 와 알파입니다. 셰이더 상수 · 렌더 설정으로 넘기는 값입니다. */
        [[nodiscard]] float4 toLinear() const noexcept;
        /** @brief 선형 RGB 입니다(알파를 쓰지 않는 칸). */
        [[nodiscard]] float3 toLinearRGB() const noexcept;
        /** @brief 적은 sRGB 값 그대로입니다. 감마 공간에서 쓰는 곳(UI, 머티리얼 Color 매개변수)만 부른다. */
        [[nodiscard]] constexpr float4 toEncoded() const noexcept { return float4{ _r, _g, _b, _a }; }

        /** @brief 채널마다 적은 값끼리 섞습니다(값 트랙 · 보간이 쓴다, 유니티 `Color.Lerp` 와 같다). */
        [[nodiscard]] static constexpr SRGBColor lerp( const SRGBColor& from, const SRGBColor& to, const float32 t ) noexcept
        {
            return SRGBColor{ MathUtil::lerpDelta( from._r, to._r, t ), MathUtil::lerpDelta( from._g, to._g, t ), MathUtil::lerpDelta( from._b, to._b, t ), MathUtil::lerpDelta( from._a, to._a, t ) };
        }

        constexpr bool operator==( const SRGBColor& other ) const noexcept { return _r == other._r && _g == other._g && _b == other._b && _a == other._a; }
        constexpr bool operator!=( const SRGBColor& other ) const noexcept { return ( *this == other ) == false; }
    };

    struct PackedFloats;
    template <typename T>
    struct PackedValueTraits;

    /**
     * @brief 적는 색의 성분 규칙(`PackedValues.h` 의 `PackedValueTraits`)입니다. 성분은 적은 sRGB R · G · B 와 알파 그대로이고, sRGB 는 0~1 이라 범위 밖은 거절한다(HDR 색은 `float4` 칸이다).
     * @details 형식 곁에 두어 `SRGBColor` 가 완전한 곳이면 이 특수화도 보인다. 몸통은 `PackedFloats` 가 완전한 `Color.cpp` 에 있다.
     */
    template <>
    struct SW_API PackedValueTraits<SRGBColor>
    {
        static constexpr uint32  kComponentCount = 4;
        static constexpr float32 kRangeMin       = 0.0f;
        static constexpr float32 kRangeMax       = 1.0f;
        static constexpr float32 kDragSpeed      = 0.005f;

        [[nodiscard]] static PackedFloats toFloats( const SRGBColor& value ) noexcept;
        [[nodiscard]] static SRGBColor    fromFloats( const PackedFloats& floats ) noexcept;
    };
} // namespace sw
