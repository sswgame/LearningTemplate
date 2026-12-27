/**
 * @file VrmMtoon1Params.h
 * @brief VRM 1.0 `VRMC_materials_mtoon` 의 색 · 실수 키를 읽는 리플렉션 구조체입니다(`JSONFields`, `ToonMaterialDef::readMtoon1Material`).
 * @details 키 이름이 칸 이름이다(`_shadeColorFactor` → `shadeColorFactor`). 텍스처 정보 · `outlineWidthMode` · 옮기지 않는 키는 손 읽기 키다.
 *          색 칸은 스키마대로 숫자 셋이다(알파는 1).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief `VRMC_materials_mtoon` 의 색 · 실수 키입니다. 적지 않은 칸은 `ToonMaterialDef` 의 초기값(1.0 스키마의 기본값)을 둔다(`JSONFields::overlayProperties`). */
    REFLECT()
    struct VrmMtoon1Params
    {
        REFLECT_BODY();

        PROPERTY()
        float3 _shadeColorFactor{};
        PROPERTY()
        float3 _matcapFactor{};
        PROPERTY( Name = "parametricRimColorFactor" )
        float3 _rimColorFactor{};
        PROPERTY()
        float3 _outlineColorFactor{};
        PROPERTY()
        float32 _shadingShiftFactor{ 0.0f };
        PROPERTY()
        float32 _shadingToonyFactor{ 0.0f };
        PROPERTY()
        float32 _rimLightingMixFactor{ 0.0f };
        PROPERTY( Name = "parametricRimFresnelPowerFactor" )
        float32 _rimFresnelPowerFactor{ 0.0f };
        PROPERTY( Name = "parametricRimLiftFactor" )
        float32 _rimLiftFactor{ 0.0f };
        PROPERTY()
        float32 _outlineWidthFactor{ 0.0f };
        PROPERTY()
        float32 _outlineLightingMixFactor{ 0.0f };
        PROPERTY()
        float32 _uvAnimationScrollXSpeedFactor{ 0.0f };
        PROPERTY()
        float32 _uvAnimationScrollYSpeedFactor{ 0.0f };
        PROPERTY()
        float32 _uvAnimationRotationSpeedFactor{ 0.0f };
    };
} // namespace sw::editor
