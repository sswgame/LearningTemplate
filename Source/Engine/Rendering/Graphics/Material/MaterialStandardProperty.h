/**
 * @file MaterialStandardProperty.h
 * @brief 엔진 셰이더 여럿이 같은 이름으로 선언하고 코드가 이름으로 읽고 쓰는 머티리얼 칸(표준 칸)의 이름 표입니다.
 * @details 코드가 칸 이름 글을 곳곳에 따로 적으면 셰이더 쪽 이름이 바뀔 때 쓰기가 말없이 빗나간다(없는 칸에 쓴 값은 버려진다). 이름은 이 표 하나에 두고,
 *          엔진 견본 머티리얼이 표의 칸을 선언하는지는 단위 테스트(`MaterialStandardPropertyTest`)가 대조한다. 머티리얼 하나만의 칸(지형 스플랫 · 툰 그림자 색)은 그 코드 곁에 둔다.
 *          언리얼의 Material Attributes(BaseColor · Normal · Emissive …) 자리지만, 여기서는 셰이더가 칸을 선언하고 표는 그 이름만 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    /** @brief 표준 머티리얼 칸 하나입니다. */
    struct MaterialStandardProperty
    {
        string_view _name; ///< 셰이더 · `.material` 이름

        /** @brief 이름을 머티리얼 API(`findProperty` · `setTextureParameter` …)가 받는 꼴로 돌려줍니다. */
        [[nodiscard]] hashed_string makeName() const { return hashed_string( _name ); }
    };

    /** @brief 표준 머티리얼 칸들입니다. 칸을 더하면 멤버 한 줄을 둔다. */
    struct MaterialStandardProperties
    {
        MaterialStandardProperty _color{ "_color" };                         ///< 기본색(`pbr_lit` 계열)
        MaterialStandardProperty _baseColor{ "_baseColor" };                 ///< 기본색(툰 · 표면 계열)
        MaterialStandardProperty _albedoMap{ "_albedoMap" };                 ///< 기본색 텍스처(`pbr_lit` 계열)
        MaterialStandardProperty _baseColorMap{ "_baseColorMap" };           ///< 기본색 텍스처(툰)
        MaterialStandardProperty _normalMap{ "_normalMap" };                 ///< 탄젠트 공간 노멀 텍스처
        MaterialStandardProperty _ormMap{ "_ormMap" };                       ///< 가림 · 거칠기 · 금속도 텍스처(glTF 배치)
        MaterialStandardProperty _roughness{ "_roughness" };                 ///< 거칠기 값
        MaterialStandardProperty _metallic{ "_metallic" };                   ///< 금속도 값
        MaterialStandardProperty _normalScale{ "_normalScale" };             ///< 노멀 세기
        MaterialStandardProperty _occlusionStrength{ "_occlusionStrength" }; ///< 가림 세기
        MaterialStandardProperty _alphaCutoff{ "_alphaCutoff" };             ///< 알파 컷 문턱
        MaterialStandardProperty _emissiveColor{ "_emissiveColor" };         ///< 발광 색
        MaterialStandardProperty _emissiveStrength{ "_emissiveStrength" };   ///< 발광 세기
        MaterialStandardProperty _emissiveMap{ "_emissiveMap" };             ///< 발광 텍스처
        MaterialStandardProperty _tint{ "_tint" };                           ///< 기본색에 곱하는 색(식생 · 임포스터 — 식생 레이어의 색)
    };

    inline constexpr MaterialStandardProperties kMaterialStandardProperties{};
} // namespace sw
