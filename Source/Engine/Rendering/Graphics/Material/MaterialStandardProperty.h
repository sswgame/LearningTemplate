/**
 * @file MaterialStandardProperty.h
 * @brief 엔진 셰이더 여럿이 같은 이름으로 선언하고 코드가 이름으로 읽고 쓰는 머티리얼 칸(표준 칸)의 열거와 이름 표입니다.
 * @details 코드가 칸 이름 글을 곳곳에 따로 적으면 셰이더 쪽 이름이 바뀔 때 쓰기가 말없이 빗나간다(없는 칸에 쓴 값은 버려진다). 이름은 이 표 하나에 두고,
 *          엔진 견본 머티리얼이 표의 칸을 선언하는지는 단위 테스트(`MaterialStandardPropertyTest`)가 대조한다. 머티리얼 하나만의 칸(지형 스플랫 · 툰 그림자 색)은 그 코드 곁에 둔다.
 *          언리얼의 Material Attributes(BaseColor · Normal · Emissive …) 자리지만, 여기서는 셰이더가 칸을 선언하고 표는 그 이름만 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 표준 머티리얼 칸입니다. 값은 이름 표(`MaterialStandardPropertyInfo`)의 차례다. */
    ENUM()
    enum class MaterialStandardProperty : uint8
    {
        Color = 0,         ///< 기본색(`pbr_lit` 계열 — `_color`)
        BaseColor,         ///< 기본색(툰 · 표면 계열 — `_baseColor`)
        AlbedoMap,         ///< 기본색 텍스처(`pbr_lit` 계열 — `_albedoMap`)
        BaseColorMap,      ///< 기본색 텍스처(툰 — `_baseColorMap`)
        NormalMap,         ///< 탄젠트 공간 노멀 텍스처
        OrmMap,            ///< 가림 · 거칠기 · 금속도 텍스처(glTF 배치)
        Roughness,         ///< 거칠기 값
        Metallic,          ///< 금속도 값
        NormalScale,       ///< 노멀 세기
        OcclusionStrength, ///< 가림 세기
        AlphaCutoff,       ///< 알파 컷 문턱
        EmissiveColor,     ///< 발광 색
        EmissiveStrength,  ///< 발광 세기
        EmissiveMap,       ///< 발광 텍스처
        Tint,              ///< 기본색에 곱하는 색(식생 · 임포스터 — 식생 레이어의 색)
        Count,
    };

    /** @brief 표준 머티리얼 칸의 이름 표입니다. */
    struct MaterialStandardPropertyInfo
    {
        /** @brief 칸 @p property 의 셰이더 · `.material` 이름입니다. */
        [[nodiscard]] static constexpr string_view getName( MaterialStandardProperty property ) { return kArrName[property]; }
        /** @brief 칸 @p property 의 이름을 머티리얼 API(`findProperty` · `setTextureParameter` …)가 받는 꼴로 돌려줍니다. */
        [[nodiscard]] static hashed_string makeName( MaterialStandardProperty property ) { return hashed_string( getName( property ) ); }

    private:
        static constexpr EnumArray<MaterialStandardProperty, string_view> kArrName = EnumArray<MaterialStandardProperty, string_view>::makeKeyed( {
            {            MaterialStandardProperty::Color,             "_color"},
            {        MaterialStandardProperty::BaseColor,         "_baseColor"},
            {        MaterialStandardProperty::AlbedoMap,         "_albedoMap"},
            {     MaterialStandardProperty::BaseColorMap,      "_baseColorMap"},
            {        MaterialStandardProperty::NormalMap,         "_normalMap"},
            {           MaterialStandardProperty::OrmMap,            "_ormMap"},
            {        MaterialStandardProperty::Roughness,         "_roughness"},
            {         MaterialStandardProperty::Metallic,          "_metallic"},
            {      MaterialStandardProperty::NormalScale,       "_normalScale"},
            {MaterialStandardProperty::OcclusionStrength, "_occlusionStrength"},
            {      MaterialStandardProperty::AlphaCutoff,       "_alphaCutoff"},
            {    MaterialStandardProperty::EmissiveColor,     "_emissiveColor"},
            { MaterialStandardProperty::EmissiveStrength,  "_emissiveStrength"},
            {      MaterialStandardProperty::EmissiveMap,       "_emissiveMap"},
            {             MaterialStandardProperty::Tint,              "_tint"},
        } );
    };
} // namespace sw
