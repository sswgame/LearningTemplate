/**
 * @file GltfMaterialParams.h
 * @brief glTF 머티리얼과 VRM 0.x `materialProperties` 원소의 값 키를 읽는 리플렉션 구조체입니다(`JSONFields::overlayExternal`, `ToonMaterialDef`).
 * @details 키 이름이 칸 이름이다(`_bDoubleSided` → `doubleSided`). 텍스처 정보(`readTextureIndex`)와 하위 객체는 읽는 쪽이 손으로 읽는다.
 *          적지 않은 칸은 부르는 쪽이 넣어 둔 `ToonMaterialDef` 초기값(glTF 명세의 기본값)이라 칸 초기값은 형식일 뿐이다.
 *          VRM 0.x 의 `floatProperties` · `vectorProperties` · `textureProperties` 는 유니티 셰이더 프로퍼티 이름(`_Color`)이 키라 `PROPERTY( ExternalKey = … )` 로 적는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief glTF `material` 의 값 키입니다. `alphaMode` 는 글을 읽은 뒤 `MaterialAlphaMode` 로 바꾼다. */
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

    /**
     * @brief VRM 0.x MToon `floatProperties` 입니다. 칸 초기값은 키가 없을 때의 값(UniVRM 0.x MToon 셰이더의 기본값)이다.
     * @details 옮기지 않는 키 가운데 값에 따라 보이는 차이가 나는 둘(`_LightColorAttenuation` · `_OutlineCullMode`)도 칸으로 읽고, 초기값(효과 없는 값)과 다르면 무시 목록에 올린다.
     *          늘 조용히 넘기는 키(블렌드 상태 · 디버그 · 판 번호 · 효과 없는 계수)는 `ToonMaterialDef.cpp` 의 손 읽기 목록이다.
     */
    REFLECT()
    struct Vrm0MtoonFloatParams
    {
        REFLECT_BODY();

        PROPERTY( ExternalKey = "_Cutoff" )
        float32 _cutoff{ 0.5f };
        PROPERTY( ExternalKey = "_BlendMode" )
        float32 _blendMode{ 0.0f };
        PROPERTY( ExternalKey = "_CullMode" )
        float32 _cullMode{ 2.0f };
        PROPERTY( ExternalKey = "_ShadeShift" )
        float32 _shadeShift{ 0.0f };
        PROPERTY( ExternalKey = "_ShadeToony" )
        float32 _shadeToony{ 0.9f };
        PROPERTY( ExternalKey = "_ReceiveShadowRate" )
        float32 _receiveShadowRate{ 1.0f };
        PROPERTY( ExternalKey = "_RimFresnelPower" )
        float32 _rimFresnelPower{ 1.0f };
        PROPERTY( ExternalKey = "_RimLift" )
        float32 _rimLift{ 0.0f };
        PROPERTY( ExternalKey = "_RimLightingMix" )
        float32 _rimLightingMix{ 0.0f };
        PROPERTY( ExternalKey = "_OutlineWidth" )
        float32 _outlineWidth{ 0.0f };
        PROPERTY( ExternalKey = "_OutlineWidthMode" )
        float32 _outlineWidthMode{ 0.0f };
        PROPERTY( ExternalKey = "_OutlineScaledMaxDistance" )
        float32 _outlineScaledMaxDistance{ 1.0f };
        PROPERTY( ExternalKey = "_OutlineColorMode" )
        float32 _outlineColorMode{ 0.0f };
        PROPERTY( ExternalKey = "_OutlineLightingMix" )
        float32 _outlineLightingMix{ 1.0f };
        PROPERTY( ExternalKey = "_BumpScale" )
        float32 _bumpScale{ 1.0f };
        PROPERTY( ExternalKey = "_UvAnimScrollX" )
        float32 _uvAnimScrollX{ 0.0f };
        PROPERTY( ExternalKey = "_UvAnimScrollY" )
        float32 _uvAnimScrollY{ 0.0f };
        PROPERTY( ExternalKey = "_UvAnimRotation" )
        float32 _uvAnimRotation{ 0.0f };
        PROPERTY( ExternalKey = "_LightColorAttenuation" )
        float32 _lightColorAttenuation{ 0.0f };
        PROPERTY( ExternalKey = "_OutlineCullMode" )
        float32 _outlineCullMode{ 1.0f }; ///< 외곽선은 늘 앞면을 컬링한다
    };

    /**
     * @brief VRM 0.x MToon `vectorProperties` 입니다. 색은 감마 공간이고, 텍스처 이름의 키는 타일링 `[x, y, 크기 x, 크기 y]` 다.
     * @details 타일링은 옮기지 않아 항등(`[0, 0, 1, 1]`, 칸 초기값)이 아니면 무시 목록에 올린다. `_ReceiveShadowTexture` · `_ShadingGradeTexture` 는 텍스처도 옮기지 않는 키다.
     */
    REFLECT()
    struct Vrm0MtoonVectorParams
    {
        REFLECT_BODY();

        PROPERTY( ExternalKey = "_Color" )
        float4 _color{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( ExternalKey = "_ShadeColor" )
        float4 _shadeColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY( ExternalKey = "_EmissionColor" )
        float4 _emissionColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY( ExternalKey = "_RimColor" )
        float4 _rimColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY( ExternalKey = "_OutlineColor" )
        float4 _outlineColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY( ExternalKey = "_MainTex" )
        float4 _mainTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( ExternalKey = "_ShadeTexture" )
        float4 _shadeTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( ExternalKey = "_EmissionMap" )
        float4 _emissionMapTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( ExternalKey = "_SphereAdd" )
        float4 _sphereAddTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( ExternalKey = "_BumpMap" )
        float4 _bumpMapTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( ExternalKey = "_RimTexture" )
        float4 _rimTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( ExternalKey = "_OutlineWidthTexture" )
        float4 _outlineWidthTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( ExternalKey = "_UvAnimMaskTexture" )
        float4 _uvAnimMaskTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( ExternalKey = "_ReceiveShadowTexture" )
        float4 _receiveShadowTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( ExternalKey = "_ShadingGradeTexture" )
        float4 _shadingGradeTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
    };

    /** @brief VRM 0.x MToon `textureProperties` 의 glTF 텍스처 번호입니다. 음수(칸 초기값)는 텍스처 없음이다. 옮기지 않는 텍스처 키는 모르는 키로 무시 목록에 간다. */
    REFLECT()
    struct Vrm0MtoonTextureParams
    {
        REFLECT_BODY();

        static constexpr int32 kNoTexture = -1;

        PROPERTY( ExternalKey = "_MainTex" )
        int32 _mainTexture{ kNoTexture };
        PROPERTY( ExternalKey = "_ShadeTexture" )
        int32 _shadeTexture{ kNoTexture };
        PROPERTY( ExternalKey = "_EmissionMap" )
        int32 _emissionMap{ kNoTexture };
        PROPERTY( ExternalKey = "_SphereAdd" )
        int32 _sphereAdd{ kNoTexture };
        PROPERTY( ExternalKey = "_BumpMap" )
        int32 _bumpMap{ kNoTexture };
        PROPERTY( ExternalKey = "_RimTexture" )
        int32 _rimTexture{ kNoTexture };
        PROPERTY( ExternalKey = "_OutlineWidthTexture" )
        int32 _outlineWidthTexture{ kNoTexture };
        PROPERTY( ExternalKey = "_UvAnimMaskTexture" )
        int32 _uvAnimMaskTexture{ kNoTexture };
    };
} // namespace sw::editor
