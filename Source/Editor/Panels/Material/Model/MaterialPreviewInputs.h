/**
 * @file MaterialPreviewInputs.h
 * @brief 머티리얼 패널의 구 미리보기 셰이딩입니다 — 머티리얼 값(기본색 · 거칠기 · 금속성 · 방출)으로 구의 한 점 색을 CPU 에서 셈합니다(ImGui 없음).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    struct MaterialProperty;
} // namespace sw

namespace sw::editor
{
    /** @brief 미리보기가 읽는 머티리얼 값입니다. 머티리얼에 없는 값은 기본값입니다. */
    struct MaterialPreviewInputs
    {
        float3  _baseColor{ 1.0f, 1.0f, 1.0f }; ///< 선형 색(sRGB 로 적힌 값은 선형으로 변환해 둔다)
        float3  _emissive{ 0.0f, 0.0f, 0.0f };  ///< 선형 색
        float32 _roughness{ 0.5f };
        float32 _metallic{ 0.0f };

        /** @brief 같은 입력이면 true 입니다(셰이딩 결과를 다시 셈할지 가르는 열쇠 — 같은 글에서 읽은 값이라 정확히 같다). */
        bool operator==( const MaterialPreviewInputs& other ) const
        {
            return _baseColor == other._baseColor && _emissive == other._emissive && _roughness == other._roughness && _metallic == other._metallic;
        }
        bool operator!=( const MaterialPreviewInputs& other ) const { return ( *this == other ) == false; }

        /** @brief 값 글의 실수를 가르는 글자입니다(`"1 0 0 1"` · `"1,0,0,1"`). */
        static constexpr string_view kSeparators{ ", \t" };

        // 머티리얼 패널의 구 미리보기를 셈합니다.
        // GPU 미리보기 창(로드맵 9 의 다중 월드 툴 창)이 오기 전까지 임시로 쓰는 것입니다. 셰이더 코드는 보지 않고 관례 이름의 값만 읽어
        /**
         * @brief 글(`"1 0 0 1"` · `"1,0,0,1"`)에서 실수를 정확히 @p N 개 읽습니다. 개수는 배열 형식이 정한다.
         * @details 모자라거나 남거나 숫자가 아닌 토큰이 있으면 false 이고 @p outArrValue 은 그대로다 — 빠진 칸을 0 으로 메우지 않는다.
         *          값을 못 읽은 행은 패널이 원문 칸으로 보여 사용자가 고치게 한다.
         */
        template <uint32 N>
        [[nodiscard]] static bool parseFloats( string_view text, float32 ( &outArrValue )[N] )
        {
            return StringUtil::parseExactFloats( text, kSeparators, outArrValue, N );
        }
        /** @brief 값 글을 실수 @p count 개(1..4)로 읽습니다. @p bColor 면 `parseColor` 처럼 알파를 적지 않은 RGB 도 읽는다. 못 읽으면 false 이고 @p outArrValue 은 그대로다. */
        [[nodiscard]] static bool parseValue( string_view text, uint32 count, bool bColor, float32 ( &outArrValue )[4] );
        /**
         * @brief 색 값(RGB 또는 RGBA)을 읽습니다. 알파를 적지 않은 글은 알파 1 이다 — 엔진이 색을 묶는 규칙(`MaterialPacking`)과 같은 형식이다.
         * @details 셋도 넷도 아니거나 숫자가 아닌 토큰이 있으면 false 이고 @p outArrValue 은 그대로다.
         */
        [[nodiscard]] static bool parseColor( string_view text, float32 ( &outArrValue )[4] );
        /** @brief 머티리얼 값 목록에서 미리보기 값을 모읍니다(지금 값, 비었으면 기본값). */
        static MaterialPreviewInputs makeFromProperties( const vector<MaterialProperty>& listProperty );
        /**
         * @brief 구 위의 한 점의 화면 색(sRGB, 0..1)입니다.
         * @param nx 구를 정면에서 본 단위 원 안의 가로 위치(오른쪽이 +). 원 밖이면 검정입니다.
         * @param ny 세로 위치(아래가 +)
         */
        static float3 shadePoint( const MaterialPreviewInputs& inputs, float32 nx, float32 ny );
        /** @brief 원 안을 고르게 짚은 점들의 평균 (R - B) 입니다(0..255 — 감시 값이 머티리얼 색을 따르는지 본다). */
        static float32 computeMeanRedMinusBlue( const MaterialPreviewInputs& inputs );
    };
} // namespace sw::editor
