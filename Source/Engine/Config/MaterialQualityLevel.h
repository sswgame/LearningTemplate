/**
 * @file MaterialQualityLevel.h
 * @brief 머티리얼 품질 단계입니다(에셋의 `_permutations quality` 와 플랫폼 · 품질 단계 상한 `RenderSettings::_materialQualityLevel`).
 * @details 설정 헤더(층 1)가 이름 하나를 쓰려고 머티리얼 헤더(층 4)를 끌 수 없어 Config 에 둔다(`RHIBackend.h` 와 같은 까닭). 의존 방향은 Graphics → Config 다.
 *          값은 JSON · 머티리얼 XML 에 이름으로 쓰이고 셰이더 define `MATERIAL_QUALITY` 에 숫자로 들어간다 — 값을 다시 매기면 셰이더 비교(`MATERIAL_QUALITY <= 1`)가 뜻을 바꾼다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionMacros.h"

namespace sw
{
    /// @brief 머티리얼 품질 레벨 종류입니다(언리얼 EMaterialQualityLevel 의 Low · Medium · High · Epic).
    ENUM()
    enum class MaterialQualityLevel : uint8
    {
        Low    = 0,
        Medium = 1,
        High   = 2,
        Epic   = 3,
        Count
    };
} // namespace sw
