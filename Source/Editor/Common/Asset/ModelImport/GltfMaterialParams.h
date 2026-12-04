/**
 * @file GltfMaterialParams.h
 * @brief glTF 머티리얼과 VRM 0.x `materialProperties` 원소의 값 키를 읽는 리플렉션 구조체입니다(`JSONFields::overlayExternal`, `ToonMaterialDef`).
 * @details 키 이름이 칸 이름이다(`_bDoubleSided` → `doubleSided`). 텍스처 정보(`readTextureIndex`)와 하위 객체는 읽는 쪽이 손으로 읽는다.
 *          적지 않은 칸은 부르는 쪽이 넣어 둔 `ToonMaterialDef` 초기값(glTF 명세의 기본값)이라 칸 초기값은 형식일 뿐이다.
 *          VRM 0.x 의 `floatProperties` · `vectorProperties` · `textureProperties` 는 유니티 셰이더 프로퍼티 이름(`_Color`)이 키라 칸 이름으로 적을 수 없어 표로 읽는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief glTF `material` 의 값 키입니다. `alphaMode` 는 글을 읽은 뒤 `ToonAlphaMode` 로 바꾼다. */
    REFLECT()
    struct GltfMaterialParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _alphaMode{};
        PROPERTY()
        float32 _alphaCutoff{ 0.0f };
        PROPERTY()
        bool _bDoubleSided{ false };
        PROPERTY()
        float3 _emissiveFactor{};
    };

    /** @brief glTF `pbrMetallicRoughness` 에서 옮기는 값입니다. 금속 · 거칠기는 툰 머티리얼에 대응이 없다. */
    REFLECT()
    struct GltfPBRParams
    {
        REFLECT_BODY();

        PROPERTY()
        float4 _baseColorFactor{};
    };

    /** @brief 배율이 붙은 textureInfo(glTF `normalTexture`, MToon `shadingShiftTexture`)의 배율입니다. 번호 · texCoord 는 `readTextureIndex` 가 읽는다. */
    REFLECT()
    struct GltfTextureScaleParams
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _scale{ 0.0f };
    };

    /** @brief `KHR_materials_emissive_strength` 입니다. */
    REFLECT()
    struct GltfEmissiveStrengthParams
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _emissiveStrength{ 0.0f };
    };

    /** @brief VRM 0.x `materialProperties` 원소의 글 키입니다. 프로퍼티 표 셋과 렌더 큐 · 키워드 · 태그는 손 읽기 키다. */
    REFLECT()
    struct Vrm0MaterialPropertyParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        PROPERTY()
        string _shader{};
    };
} // namespace sw::editor
