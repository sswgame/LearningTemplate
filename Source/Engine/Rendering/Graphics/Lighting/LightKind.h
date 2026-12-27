/**
 * @file LightKind.h
 * @brief 빛 종류 열거입니다. 게임 코드가 빛을 종류로 찾을 때 쓰므로 GPU 계약 헤더(`GPULight.h`) 밖에 둔다(게임 층 가드가 Shader 폴더를 막는다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "shared/binding/binding_slots.hlsli"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @brief 빛 종류입니다(게임 코드가 GPU 칸 상수 `shaderslot::kLightType*` 를 모르고 빛을 종류별로 찾는다). 값은 셰이더의 종류 값(binding_slots.hlsli `SW_LIGHT_TYPE_*`)이다.
     * @details 컴포넌트 레지스트리의 칸 번호가 이 값이다(`LightComponent::getRegistryIndex`). 종류를 더하면 능력 표(`LightKindTable`)의 줄 수가 모자라 컴파일이 멈춘다.
     */
    ENUM()
    enum class LightKind : uint8
    {
        Directional = SW_LIGHT_TYPE_DIRECTIONAL,
        Point       = SW_LIGHT_TYPE_POINT,
        Spot        = SW_LIGHT_TYPE_SPOT,
        Point2D     = SW_LIGHT_TYPE_POINT2D,
        Global2D    = SW_LIGHT_TYPE_GLOBAL2D,
        Freeform2D  = SW_LIGHT_TYPE_FREEFORM2D,
        Rect        = SW_LIGHT_TYPE_RECT,
        Count       = SW_LIGHT_TYPE_COUNT,
    };
} // namespace sw
