#include "pch.h"

#include "Editor/Base/Asset/ModelImport/ToonMaterialDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/ModelImport/ModelImportJSON.h"
#include "Editor/Base/Asset/ModelImport/ModelImportUtil.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Material/MaterialXML.h"

#include "Foundation/Reflection/EnumNameCache.h"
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

        PROPERTY( Name = "_Cutoff" )
        float32 _cutoff{ 0.5f };
        PROPERTY( Name = "_BlendMode" )
        float32 _blendMode{ 0.0f };
        PROPERTY( Name = "_CullMode" )
        float32 _cullMode{ 2.0f };
        PROPERTY( Name = "_ShadeShift" )
        float32 _shadeShift{ 0.0f };
        PROPERTY( Name = "_ShadeToony" )
        float32 _shadeToony{ 0.9f };
        PROPERTY( Name = "_ReceiveShadowRate" )
        float32 _receiveShadowRate{ 1.0f };
        PROPERTY( Name = "_RimFresnelPower" )
        float32 _rimFresnelPower{ 1.0f };
        PROPERTY( Name = "_RimLift" )
        float32 _rimLift{ 0.0f };
        PROPERTY( Name = "_RimLightingMix" )
        float32 _rimLightingMix{ 0.0f };
        PROPERTY( Name = "_OutlineWidth" )
        float32 _outlineWidth{ 0.0f };
        PROPERTY( Name = "_OutlineWidthMode" )
        float32 _outlineWidthMode{ 0.0f };
        PROPERTY( Name = "_OutlineScaledMaxDistance" )
        float32 _outlineScaledMaxDistance{ 1.0f };
        PROPERTY( Name = "_OutlineColorMode" )
        float32 _outlineColorMode{ 0.0f };
        PROPERTY( Name = "_OutlineLightingMix" )
        float32 _outlineLightingMix{ 1.0f };
        PROPERTY( Name = "_BumpScale" )
        float32 _bumpScale{ 1.0f };
        PROPERTY( Name = "_UvAnimScrollX" )
        float32 _uvAnimScrollX{ 0.0f };
        PROPERTY( Name = "_UvAnimScrollY" )
        float32 _uvAnimScrollY{ 0.0f };
        PROPERTY( Name = "_UvAnimRotation" )
        float32 _uvAnimRotation{ 0.0f };
        PROPERTY( Name = "_LightColorAttenuation" )
        float32 _lightColorAttenuation{ 0.0f };
        PROPERTY( Name = "_OutlineCullMode" )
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

        PROPERTY( Name = "_Color" )
        float4 _color{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Name = "_ShadeColor" )
        float4 _shadeColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY( Name = "_EmissionColor" )
        float4 _emissionColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY( Name = "_RimColor" )
        float4 _rimColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY( Name = "_OutlineColor" )
        float4 _outlineColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY( Name = "_MainTex" )
        float4 _mainTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( Name = "_ShadeTexture" )
        float4 _shadeTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( Name = "_EmissionMap" )
        float4 _emissionMapTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( Name = "_SphereAdd" )
        float4 _sphereAddTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( Name = "_BumpMap" )
        float4 _bumpMapTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( Name = "_RimTexture" )
        float4 _rimTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( Name = "_OutlineWidthTexture" )
        float4 _outlineWidthTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( Name = "_UvAnimMaskTexture" )
        float4 _uvAnimMaskTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( Name = "_ReceiveShadowTexture" )
        float4 _receiveShadowTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY( Name = "_ShadingGradeTexture" )
        float4 _shadingGradeTextureTiling{ 0.0f, 0.0f, 1.0f, 1.0f };
    };

    /** @brief VRM 0.x MToon `textureProperties` 의 glTF 텍스처 번호입니다. 음수(칸 초기값)는 텍스처 없음이다. 옮기지 않는 텍스처 키는 모르는 키로 무시 목록에 간다. */
    REFLECT()
    struct Vrm0MtoonTextureParams
    {
        REFLECT_BODY();

        static constexpr int32 kNoTexture = -1;

        PROPERTY( Name = "_MainTex" )
        int32 _mainTexture{ kNoTexture };
        PROPERTY( Name = "_ShadeTexture" )
        int32 _shadeTexture{ kNoTexture };
        PROPERTY( Name = "_EmissionMap" )
        int32 _emissionMap{ kNoTexture };
        PROPERTY( Name = "_SphereAdd" )
        int32 _sphereAdd{ kNoTexture };
        PROPERTY( Name = "_BumpMap" )
        int32 _bumpMap{ kNoTexture };
        PROPERTY( Name = "_RimTexture" )
        int32 _rimTexture{ kNoTexture };
        PROPERTY( Name = "_OutlineWidthTexture" )
        int32 _outlineWidthTexture{ kNoTexture };
        PROPERTY( Name = "_UvAnimMaskTexture" )
        int32 _uvAnimMaskTexture{ kNoTexture };
    };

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

    namespace
    {
        /**
         * @struct ToonMaterialDefInternal
         * @brief 키 테이블, 값 읽기, 머티리얼 XML 채우기를 담당합니다.
         */
        struct ToonMaterialDefInternal
        {
            static constexpr float32 kScreenOutlineWidthScale = 0.005f; ///< MToon 외곽선 폭을 엔진 단위로 옮기는 배율
            static constexpr float32 kWorldOutlineWidthScale  = 0.01f;

            /** @brief 화면 외곽선이 아닐 때의 외곽선 최대 거리입니다(`ToonMaterialDef::_outlineMaxDistance` 의 초기값과 같은 "제한 없음"). */
            static constexpr float32 kUnlimitedOutlineDistance = 1000.0f;
            /** @brief 0.x 의 MToon 이 아닌 셰이더입니다. glTF 기본 머티리얼을 평면 툰으로 옮깁니다. */
            static constexpr string_view kArrVrm0FlatShader[] = { "VRM_USE_GLTFSHADER", "VRM/UnlitTexture", "VRM/UnlitCutout", "VRM/UnlitTransparent",
                                                                  "VRM/UnlitTransparentZWrite" };

            /** @brief VRM 0.x MToon 원소의 셰이더 프로퍼티 표 셋입니다(`floatProperties` · `vectorProperties` · `textureProperties`). */
            struct Vrm0MtoonProperties
            {
                Vrm0MtoonFloatParams   _float;
                Vrm0MtoonVectorParams  _vector;
                Vrm0MtoonTextureParams _texture;
            };

            /** @brief `VrmMtoon1Params` 색 칸과 `ToonMaterialDef` 색 칸의 짝입니다(스키마의 색은 숫자 셋이고 알파는 1). 읽기 전 초기값 복사와 읽은 뒤 되돌려 담기가 이 표 하나를 돈다. */
            struct Mtoon1ColorLink
            {
                float3 VrmMtoon1Params::* _pParam;
                float4 ToonMaterialDef::* _pDef;
            };
            /** @brief `VrmMtoon1Params` 실수 칸과 `ToonMaterialDef` 실수 칸의 짝입니다. */
            struct Mtoon1FloatLink
            {
                float32 VrmMtoon1Params::* _pParam;
                float32 ToonMaterialDef::* _pDef;
            };
            static constexpr Mtoon1ColorLink kArrMtoon1ColorLink[] = {
                {  &VrmMtoon1Params::_shadeColorFactor,   &ToonMaterialDef::_shadeColor},
                {      &VrmMtoon1Params::_matcapFactor,  &ToonMaterialDef::_matcapColor},
                {    &VrmMtoon1Params::_rimColorFactor,     &ToonMaterialDef::_rimColor},
                {&VrmMtoon1Params::_outlineColorFactor, &ToonMaterialDef::_outlineColor},
            };
            static constexpr Mtoon1FloatLink kArrMtoon1FloatLink[] = {
                {            &VrmMtoon1Params::_shadingShiftFactor,             &ToonMaterialDef::_shadingShift},
                {            &VrmMtoon1Params::_shadingToonyFactor,             &ToonMaterialDef::_shadingToony},
                {          &VrmMtoon1Params::_rimLightingMixFactor,           &ToonMaterialDef::_rimLightingMix},
                {         &VrmMtoon1Params::_rimFresnelPowerFactor,          &ToonMaterialDef::_rimFresnelPower},
                {                 &VrmMtoon1Params::_rimLiftFactor,                  &ToonMaterialDef::_rimLift},
                {            &VrmMtoon1Params::_outlineWidthFactor,             &ToonMaterialDef::_outlineWidth},
                {      &VrmMtoon1Params::_outlineLightingMixFactor,       &ToonMaterialDef::_outlineLightingMix},
                { &VrmMtoon1Params::_uvAnimationScrollXSpeedFactor,  &ToonMaterialDef::_uvAnimationScrollXSpeed},
                { &VrmMtoon1Params::_uvAnimationScrollYSpeedFactor,  &ToonMaterialDef::_uvAnimationScrollYSpeed},
                {&VrmMtoon1Params::_uvAnimationRotationSpeedFactor, &ToonMaterialDef::_uvAnimationRotationSpeed},
            };

            /** @brief 텍스처 칸 하나를 원본 어디에서 읽는지입니다. */
            struct TextureSource
            {
                string_view _mtoon1Key;                        ///< `VRMC_materials_mtoon` 의 키입니다. 비면 glTF 기본 머티리얼의 칸이다(`readGltfBase`)
                int32 Vrm0MtoonTextureParams::* _pVrm0Texture; ///< 0.x `textureProperties` 의 칸입니다. 0.x 에 없는 칸은 nullptr
            };
            static constexpr EnumArray<ToonTextureSlot, TextureSource> kArrTextureSource = EnumArray<ToonTextureSlot, TextureSource>::makeKeyed( {
                {      ToonTextureSlot::BaseColor,                                    { {}, &Vrm0MtoonTextureParams::_mainTexture }},
                {          ToonTextureSlot::Shade,               { "shadeMultiplyTexture", &Vrm0MtoonTextureParams::_shadeTexture }},
                {       ToonTextureSlot::Emissive,                                    { {}, &Vrm0MtoonTextureParams::_emissionMap }},
                {         ToonTextureSlot::Matcap,                         { "matcapTexture", &Vrm0MtoonTextureParams::_sphereAdd }},
                {         ToonTextureSlot::Normal,                                        { {}, &Vrm0MtoonTextureParams::_bumpMap }},
                {    ToonTextureSlot::RimMultiply,                   { "rimMultiplyTexture", &Vrm0MtoonTextureParams::_rimTexture }},
                {   ToonTextureSlot::ShadingShift,                                               { "shadingShiftTexture", nullptr }},
                {   ToonTextureSlot::OutlineWidth, { "outlineWidthMultiplyTexture", &Vrm0MtoonTextureParams::_outlineWidthTexture }},
                {ToonTextureSlot::UVAnimationMask,        { "uvAnimationMaskTexture", &Vrm0MtoonTextureParams::_uvAnimMaskTexture }},
            } );

            /** @brief 텍스처 칸을 툰 견본에 담는 표입니다(`ToonTextureSlotInfo::get`). 마스크는 압축하지 않는 선형 데이터다 — 서로 무관한 채널 셋을 BC1 로 묶으면 번진다. */
            static constexpr EnumArray<ToonTextureSlot, ToonTextureSlotInfo> kArrSlotInfo = EnumArray<ToonTextureSlot, ToonTextureSlotInfo>::makeKeyed( {
                {      ToonTextureSlot::BaseColor, { kMaterialStandardProperties._baseColorMap._name, TextureType::Color, {}, 0 }},
                {          ToonTextureSlot::Shade,                                     { "_shadeMap", TextureType::Color, {}, 0 }},
                {       ToonTextureSlot::Emissive,  { kMaterialStandardProperties._emissiveMap._name, TextureType::Color, {}, 0 }},
                {         ToonTextureSlot::Matcap,                                    { "_matcapMap", TextureType::Color, {}, 0 }},
                {         ToonTextureSlot::Normal,   { kMaterialStandardProperties._normalMap._name, TextureType::Normal, {}, 0 }},
                {    ToonTextureSlot::RimMultiply,                               { "_rimMultiplyMap", TextureType::Color, {}, 0 }},
                {   ToonTextureSlot::ShadingShift,              { "_maskMap", TextureType::Data, "_shadingShiftTextureScale", 0 }},
                {   ToonTextureSlot::OutlineWidth,              { "_maskMap", TextureType::Data, "_outlineWidthMaskStrength", 1 }},
                {ToonTextureSlot::UVAnimationMask,               { "_maskMap", TextureType::Data, "_uvAnimationMaskStrength", 2 }},
            } );

            /** @brief 칸 @p pField(@p params 안)의 키를 `<source>.<키><suffix>` 로 무시 목록에 올립니다. 읽었지만 옮기지 않는 값이 효과를 낼 때 부른다. */
            template <typename TParams>
            static void appendFieldKey( const TParams& params, const void* pField, string_view source, string_view suffix, vector<string>* pOutListIgnored )
            {
                StringBuilder<constant::buffer::kMax128> keyBuilder;
                keyBuilder.appendFormat( "%#.%#%#", source, XMLFields::getFieldAttributeName( &params, *TParams::StaticType(), pField ), suffix );
                ModelImportJSON::addIgnored( pOutListIgnored, keyBuilder.view() );
            }

            /**
             * @brief glTF textureInfo 의 텍스처 번호를 @p inoutTexture 에 읽습니다. textureInfo 가 없으면 그대로 둡니다(텍스처 없음).
             *        지원하지 않는 텍스처 확장(KHR_texture_transform)이나 0 이 아닌 textureCoord 는 무시 목록에 남깁니다.
             * @return index 가 0 이상의 정수가 아니거나 textureCoord 가 정수가 아니면 그 칸이 대상인 오류입니다.
             */
            [[nodiscard]] static expected<void> readTextureIndex( const JSONValue& textureInfo, string_view what, optional<uint32>& inoutTexture, vector<string>* pOutListIgnored )
            {
                if ( textureInfo.isObject() == false )
                    return {};
                const optional<int32> index = textureInfo.get( "index" ).read<int32>();
                if ( index.has_value() == false || *index < 0 )
                    return unexpected( Error{ ErrorType::InvalidArgument, "the texture index is not a texture number", what }.appendDetail( ".index " ).appendDetail( textureInfo.get( "index" ).describe() ) );
                const JSONValue extensions = textureInfo.get( "extensions" );
                if ( extensions.isObject() )
                {
                    for ( const string& extension : extensions.getMemberNames() )
                    {
                        ModelImportJSON::addIgnored( pOutListIgnored, extension );
                    }
                }
                const JSONValue textureCoord = textureInfo.get( "texCoord" );
                if ( textureCoord.isValid() )
                {
                    const optional<int32> textureCoordIndex = textureCoord.read<int32>();
                    if ( textureCoordIndex.has_value() == false )
                        return unexpected( Error{ ErrorType::InvalidArgument, "the texCoord is not a number", what }.appendDetail( ".texCoord " ).appendDetail( textureCoord.describe() ) );
                    if ( *textureCoordIndex != 0 )
                        ModelImportJSON::addIgnored( pOutListIgnored, "texCoord" );
                }
                inoutTexture = static_cast<uint32>( *index );
                return {};
            }

            /**
             * @brief glTF 기본 머티리얼(baseColor, alphaMode, alphaCutoff, doubleSided, emissive)을 읽습니다. 1.0 의 MToon 과 0.x 의 평면 셰이더가 함께 씁니다.
             * @return alphaMode 를 모르거나 칸의 형식이 틀리면 그 이유입니다.
             */
            [[nodiscard]] static expected<void> readGltfBase( const JSONValue& gltfMaterial, ToonMaterialDef& inoutDesc, vector<string>* pOutListIgnored )
            {
                if ( gltfMaterial.isObject() == false )
                    return {};
                // 적지 않은 칸은 `ToonMaterialDef` 의 초기값(glTF 명세의 기본값)이다. 금속 · 거칠기 · 차폐는 툰 머티리얼에 대응이 없어 옮기지 않는다.
                GltfMaterialParams materialParams;
                materialParams._alphaMode      = "OPAQUE";
                materialParams._alphaCutoff    = inoutDesc._alphaCutoff;
                materialParams._bDoubleSided   = inoutDesc._bTwoSided != SW_FALSE;
                materialParams._emissiveFactor = float3{ inoutDesc._emissiveColor._x, inoutDesc._emissiveColor._y, inoutDesc._emissiveColor._z };
                GltfPBRParams pbrParams;
                pbrParams._baseColorFactor = inoutDesc._baseColor;
                GltfTextureScaleParams normalParams;
                normalParams._scale = inoutDesc._normalScale;
                GltfEmissiveStrengthParams strengthParams;
                strengthParams._emissiveStrength = inoutDesc._emissiveStrength;
                // 노멀 맵(glTF normalTextureInfo) — 배율은 xy 에 곱한다(셰이더 applyNormalMap).
                const JSONValue pbr           = gltfMaterial.get( "pbrMetallicRoughness" );
                const JSONValue normalTexture = gltfMaterial.get( "normalTexture" );
                const JSONValue extensions    = gltfMaterial.get( "extensions" );
                const JSONValue strength      = extensions.isObject() ? extensions.get( "KHR_materials_emissive_strength" ) : JSONValue{};
                expected<void>  read =
                    ModelImportJSON::overlayExternal( gltfMaterial, "material", "glTF material", materialParams, pOutListIgnored,
                                                      { "name", "pbrMetallicRoughness", "normalTexture", "occlusionTexture", "emissiveTexture" } )
                        .and_then( [&]
                {
                    return ModelImportJSON::overlayExternal( pbr, "material.pbrMetallicRoughness", "glTF material", pbrParams, pOutListIgnored,
                                                             { "baseColorTexture", "metallicFactor", "roughnessFactor", "metallicRoughnessTexture" } );
                } ).and_then( [&]
                { return ModelImportJSON::overlayExternal( normalTexture, "material.normalTexture", "glTF material", normalParams, pOutListIgnored, { "index", "texCoord" } ); } )
                        .and_then( [&]
                { return ModelImportJSON::overlayExternal( strength, "KHR_materials_emissive_strength", "glTF material", strengthParams, pOutListIgnored ); } );
                if ( read.has_value() == false )
                    return read;
                inoutDesc._baseColor        = pbrParams._baseColorFactor;
                inoutDesc._alphaCutoff      = materialParams._alphaCutoff;
                inoutDesc._bTwoSided        = materialParams._bDoubleSided ? SW_TRUE : SW_FALSE;
                inoutDesc._emissiveColor    = float4{ materialParams._emissiveFactor, 1.0f };
                inoutDesc._normalScale      = normalParams._scale;
                inoutDesc._emissiveStrength = strengthParams._emissiveStrength;
                const string& alphaMode     = materialParams._alphaMode;
                if ( alphaMode == "OPAQUE" )
                    inoutDesc._alphaMode = MaterialAlphaMode::Opaque;
                else if ( alphaMode == "MASK" )
                    inoutDesc._alphaMode = MaterialAlphaMode::Mask;
                else if ( alphaMode == "BLEND" )
                    inoutDesc._alphaMode = MaterialAlphaMode::Blend;
                else
                    return unexpected( Error{ ErrorType::InvalidArgument, "unknown alphaMode", alphaMode } );
                return readTextureIndex( pbr.get( "baseColorTexture" ), "baseColorTexture", inoutDesc._arrTexture[ToonTextureSlot::BaseColor], pOutListIgnored )
                    .and_then( [&]
                { return readTextureIndex( gltfMaterial.get( "emissiveTexture" ), "emissiveTexture", inoutDesc._arrTexture[ToonTextureSlot::Emissive], pOutListIgnored ); } )
                    .and_then( [&]
                { return readTextureIndex( normalTexture, "normalTexture", inoutDesc._arrTexture[ToonTextureSlot::Normal], pOutListIgnored ); } );
            }

            /** @brief 그림자 없이 기본색 하나로 칠하는 평면 툰입니다. 언릿과 glTF 셰이더가 해당합니다. */
            static void makeFlat( ToonMaterialDef& inoutDesc )
            {
                inoutDesc._shadeColor                         = inoutDesc._baseColor;
                inoutDesc._arrTexture[ToonTextureSlot::Shade] = inoutDesc._arrTexture[ToonTextureSlot::BaseColor];
                inoutDesc._shadingToony                       = 1.0f;
                inoutDesc._outlineMode                        = ToonOutlineMode::None;
            }

            /**
             * @brief VRM 0.x 셰이더 프로퍼티 표 셋을 읽습니다. 적지 않은 키는 칸 초기값(UniVRM 셰이더 기본값)이다.
             * @details 모르는 키 · 옮기지 않는 텍스처는 무시 목록에 간다. 옮기지 않는 실수는 효과 없는 값에서 벗어났을 때만, 텍스처 타일링은 항등이 아닐 때만 올린다.
             */
            [[nodiscard]] static expected<void> readVrm0Properties( const JSONValue& materialProperty, string_view context, vector<string>* pOutListIgnored, Vrm0MtoonProperties& outProperties )
            {
                static constexpr string_view kFloatSource   = "VRM.materialProperties.floatProperties";
                static constexpr string_view kVectorSource  = "VRM.materialProperties.vectorProperties";
                static constexpr string_view kTextureSource = "VRM.materialProperties.textureProperties";
                expected<void>               read =
                    ModelImportJSON::overlayExternal( materialProperty.get( "floatProperties" ), kFloatSource, context, outProperties._float, pOutListIgnored,
                                                      // 늘 조용히 넘기는 키: 블렌드 상태는 `_BlendMode` 가 정하고 디버그 · 판 번호는 렌더링과 무관하다. 셰이딩 그레이드는 텍스처가 없으면, 간접광 세기는 환경광이 균일해 효과가 없다
                                                      { "_SrcBlend", "_DstBlend", "_ZWrite", "_AlphaToMask", "_DebugMode", "_MToonVersion", "_ShadingGradeRate", "_IndirectLightIntensity" } )
                        .and_then( [&]
                { return ModelImportJSON::overlayExternal( materialProperty.get( "vectorProperties" ), kVectorSource, context, outProperties._vector, pOutListIgnored ); } )
                        .and_then( [&]
                { return ModelImportJSON::overlayExternal( materialProperty.get( "textureProperties" ), kTextureSource, context, outProperties._texture, pOutListIgnored ); } );
                if ( read.has_value() == false )
                    return read;

                // 칸 초기값이 효과 없는 값이다.
                const Vrm0MtoonFloatParams& floats       = outProperties._float;
                const Vrm0MtoonFloatParams  neutral      = {};
                const float32* const        arrRead[]    = { &floats._lightColorAttenuation, &floats._outlineCullMode };
                const float32* const        arrNeutral[] = { &neutral._lightColorAttenuation, &neutral._outlineCullMode };
                for ( size_t index = 0; index < SW_COUNT_OF( arrRead ); ++index )
                {
                    if ( MathUtil::abs( *arrRead[index] - *arrNeutral[index] ) > MathUtil::kLooseEpsilon )
                        appendFieldKey( floats, arrRead[index], kFloatSource, {}, pOutListIgnored );
                }
                // 텍스처 타일링 [x, y, 크기 x, 크기 y] 는 [0, 0, 1, 1] 이어야 한다. 다르면 지원하지 않는 타일링이다.
                const Vrm0MtoonVectorParams& vectors     = outProperties._vector;
                const float4* const          arrTiling[] = { &vectors._mainTextureTiling, &vectors._shadeTextureTiling, &vectors._emissionMapTiling,
                                                             &vectors._sphereAddTiling, &vectors._bumpMapTiling, &vectors._rimTextureTiling,
                                                             &vectors._outlineWidthTextureTiling, &vectors._uvAnimMaskTextureTiling, &vectors._receiveShadowTextureTiling,
                                                             &vectors._shadingGradeTextureTiling };
                const float4                 identity{ 0.0f, 0.0f, 1.0f, 1.0f };
                for ( const float4* pTiling : arrTiling )
                {
                    if ( ( *pTiling == identity ) == false )
                        appendFieldKey( vectors, pTiling, kVectorSource, " tiling", pOutListIgnored );
                }
                return {};
            }

            /** @brief glTF 텍스처 번호 칸(음수면 없음)을 `ToonMaterialDef` 의 텍스처 칸 꼴로 바꿉니다. */
            static optional<uint32> toTexture( const int32 textureIndex ) { return textureIndex >= 0 ? optional<uint32>{ static_cast<uint32>( textureIndex ) } : nullopt; }

            /** @brief 블렌드 모드와 컬 모드를 알파 모드 · 양면으로 옮깁니다. 지원하지 않는 값이면 그 값이 대상인 오류입니다. */
            [[nodiscard]] static expected<void> applyVrm0BlendAndCull( const Vrm0MtoonFloatParams& floats, ToonMaterialDef& inoutDesc )
            {
                const int32 blendMode = MathUtil::roundToInt<int32>( floats._blendMode );
                if ( blendMode == 0 )
                    inoutDesc._alphaMode = MaterialAlphaMode::Opaque;
                else if ( blendMode == 1 )
                    inoutDesc._alphaMode = MaterialAlphaMode::Mask;
                else if ( blendMode == 2 || blendMode == 3 ) // 3 은 깊이를 쓰는 반투명이다. 엔진의 반투명 패스는 깊이를 쓰지 않는다
                    inoutDesc._alphaMode = MaterialAlphaMode::Blend;
                else
                    return unexpected( Error{ ErrorType::Unsupported, "unknown _BlendMode", to_string( blendMode ) } );
                inoutDesc._alphaCutoff = floats._cutoff;
                const int32 cullMode   = MathUtil::roundToInt<int32>( floats._cullMode );
                if ( cullMode != 0 && cullMode != 2 )
                    return unexpected( Error{ ErrorType::Unsupported, "unsupported _CullMode (only Off = 0 and Back = 2)", to_string( cullMode ) } );
                inoutDesc._bTwoSided = ( cullMode == 0 ) ? SW_TRUE : SW_FALSE;
                return {};
            }

            /** @brief 외곽선 모드 · 두께 · 최대 거리 · 빛 섞기를 옮깁니다. 지원하지 않는 모드면 그 값이 대상인 오류입니다. */
            [[nodiscard]] static expected<void> applyVrm0Outline( const Vrm0MtoonFloatParams& floats, ToonMaterialDef& inoutDesc )
            {
                // 외곽선에서 0.x 의 월드 두께는 cm 단위이고, 화면 두께는 NDC 의 1 % 단위이다(NDC 높이 2 가 화면 높이). 그래서 화면 높이 비율은 × 0.005 다.
                const int32 outlineMode = MathUtil::roundToInt<int32>( floats._outlineWidthMode );
                if ( outlineMode == 0 )
                    inoutDesc._outlineMode = ToonOutlineMode::None;
                else if ( outlineMode == 1 )
                    inoutDesc._outlineMode = ToonOutlineMode::World;
                else if ( outlineMode == 2 )
                    inoutDesc._outlineMode = ToonOutlineMode::Screen;
                else
                    return unexpected( Error{ ErrorType::Unsupported, "unknown _OutlineWidthMode", to_string( outlineMode ) } );
                inoutDesc._outlineWidth         = floats._outlineWidth * ( inoutDesc._outlineMode == ToonOutlineMode::Screen ? kScreenOutlineWidthScale : kWorldOutlineWidthScale );
                const float32 scaledMaxDistance = floats._outlineScaledMaxDistance;
                inoutDesc._outlineMaxDistance   = scaledMaxDistance > 0.0f && inoutDesc._outlineMode == ToonOutlineMode::Screen ? scaledMaxDistance : kUnlimitedOutlineDistance;
                // _OutlineColorMode 가 0 이면 고정 색이고 빛을 섞지 않는다. 1 이면 섞는다.
                inoutDesc._outlineLightingMix = MathUtil::roundToInt<int32>( floats._outlineColorMode ) == 0 ? 0.0f : floats._outlineLightingMix;
                return {};
            }

            /** @brief 읽은 색 · 텍스처 · 실수를 `ToonMaterialDef` 에 옮깁니다. 색 · 텍스처 칸, UV 애니메이션, 블렌드 · 컬, 음영 계단, 림, 외곽선 차례다. */
            [[nodiscard]] static expected<void> applyVrm0Mtoon( const Vrm0MtoonProperties& properties, ToonMaterialDef& inoutDesc )
            {
                const Vrm0MtoonFloatParams&   floats   = properties._float;
                const Vrm0MtoonVectorParams&  vectors  = properties._vector;
                const Vrm0MtoonTextureParams& textures = properties._texture;
                inoutDesc._baseColor                   = Color::decodeSRGB( vectors._color );
                inoutDesc._shadeColor                  = Color::decodeSRGB( vectors._shadeColor );
                inoutDesc._emissiveColor               = Color::decodeSRGB( vectors._emissionColor );
                inoutDesc._rimColor                    = Color::decodeSRGB( vectors._rimColor );
                inoutDesc._outlineColor                = Color::decodeSRGB( vectors._outlineColor );
                for ( const ToonTextureSlot slot : EnumRange<ToonTextureSlot>{} )
                {
                    int32 Vrm0MtoonTextureParams::* const pTexture = kArrTextureSource[slot]._pVrm0Texture;
                    inoutDesc._arrTexture[slot]                    = pTexture != nullptr ? toTexture( textures.*pTexture ) : nullopt;
                }
                // 0.x 셰이더는 두께 · UV 마스크를 모두 r 에서 읽는다(1.0 은 g · b).
                // 출처: https://github.com/Santarh/MToon/blob/master/MToon/Resources/Shaders/MToonCore.cginc
                inoutDesc._bMaskInRed  = SW_TRUE;
                inoutDesc._normalScale = floats._bumpScale;
                // UV 애니메이션 — UniVRM 의 0.x → 1.0 이관(VRM10 MigrationMToonMaterial)과 같다: 스크롤 y 는 부호를 뒤집고, 회전은 초당 바퀴 수 × 2π(라디안)이며
                // 방향은 그대로다. three-vrm 의 VRMMaterialsV0CompatPlugin 도 스크롤 y 만 뒤집는다(회전 배율은 UniVRM 을 따른다).
                inoutDesc._uvAnimationScrollXSpeed  = floats._uvAnimScrollX;
                inoutDesc._uvAnimationScrollYSpeed  = -floats._uvAnimScrollY;
                inoutDesc._uvAnimationRotationSpeed = floats._uvAnimRotation * MathUtil::kTwoPi;

                expected<void> blend = applyVrm0BlendAndCull( floats, inoutDesc );
                if ( blend.has_value() == false )
                    return blend;

                // 계단은 0.x 에서 [shift, lerp( 1, shift, toony )] 를 [0, 1] 로 편다(N·L 기준). 1.0 은 [-1 + toony, 1 - toony] 를 N·L + shift 에 적용한다.
                // 같은 경계가 되도록 1.0 의 shift 는 -(아래 + 위) / 2, toony 는 1 - (위 - 아래) / 2 로 정한다.
                const float32 lower      = floats._shadeShift;
                const float32 upper      = MathUtil::lerp( 1.0f, floats._shadeShift, floats._shadeToony );
                inoutDesc._shadingShift  = -( lower + upper ) * 0.5f;
                inoutDesc._shadingToony  = MathUtil::clamp( 1.0f - ( upper - lower ) * 0.5f, 0.0f, 1.0f );
                inoutDesc._shadowReceive = floats._receiveShadowRate;

                inoutDesc._rimFresnelPower = floats._rimFresnelPower;
                inoutDesc._rimLift         = floats._rimLift;
                inoutDesc._rimLightingMix  = floats._rimLightingMix;
                inoutDesc._matcapColor     = float4{ 1.0f, 1.0f, 1.0f, 1.0f };

                return applyVrm0Outline( floats, inoutDesc );
            }

            /** @brief 안쪽 오류의 대상 앞에 어느 머티리얼인지(@p context)를 붙입니다. */
            [[nodiscard]] static Error withContext( Error error, string_view context )
            {
                error.prependDetail( ": " ).prependDetail( context );
                return error;
            }
        };
    } // namespace

    expected<ToonMaterialDef> ToonMaterialDef::readVrm0Material( const JSONValue& materialProperty, const JSONValue& gltfMaterial, vector<string>* pOutListIgnored )
    {
        using Internal = ToonMaterialDefInternal;
        if ( materialProperty.isObject() == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "materialProperties element is not an object" } );
        Vrm0MaterialPropertyParams propertyParams;
        const expected<void>       keys = ModelImportJSON::overlayExternal( materialProperty, "VRM.materialProperties", "VRM 0.x material", propertyParams, pOutListIgnored,
                                                                            { "renderQueue", "floatProperties", "vectorProperties", "textureProperties", "keywordMap", "tagMap" } );
        if ( keys.has_value() == false )
            return unexpected( keys.error() );
        ToonMaterialDef desc;
        desc._name = propertyParams._name;
        StringBuilder<constant::buffer::kMax256> contextBuilder;
        contextBuilder.appendFormat( "VRM 0.x material '%#'", desc._name );
        const string_view context = contextBuilder.view();
        const string&     shader  = propertyParams._shader;

        // MToon 이 아닌 셰이더(언릿, glTF 셰이더)는 glTF 머티리얼을 평면 툰으로 옮긴다.
        if ( VectorUtil::contains( Internal::kArrVrm0FlatShader, shader ) )
        {
            const expected<void> base = Internal::readGltfBase( gltfMaterial, desc, pOutListIgnored );
            if ( base.has_value() == false )
                return unexpected( Internal::withContext( base.error(), context ) );
            Internal::makeFlat( desc );
            return desc;
        }
        if ( shader != "VRM/MToon" )
            return unexpected( Internal::withContext( Error{ ErrorType::Unsupported, "unsupported shader", shader }, context ) );

        Internal::Vrm0MtoonProperties properties;
        const expected<void>          read = Internal::readVrm0Properties( materialProperty, context, pOutListIgnored, properties );
        if ( read.has_value() == false )
            return unexpected( read.error() );
        const expected<void> applied = Internal::applyVrm0Mtoon( properties, desc );
        if ( applied.has_value() == false )
            return unexpected( Internal::withContext( applied.error(), context ) );
        return desc;
    }

    expected<ToonMaterialDef> ToonMaterialDef::readMtoon1Material( const JSONValue& gltfMaterial, vector<string>* pOutListIgnored )
    {
        using Internal = ToonMaterialDefInternal;
        ToonMaterialDef desc;
        desc._name = gltfMaterial.get( "name" ).asString();
        StringBuilder<constant::buffer::kMax256> contextBuilder;
        contextBuilder.appendFormat( "VRM 1.0 material '%#'", desc._name );
        const string_view    context = contextBuilder.view();
        const expected<void> base    = Internal::readGltfBase( gltfMaterial, desc, pOutListIgnored );
        if ( base.has_value() == false )
            return unexpected( Internal::withContext( base.error(), context ) );
        const JSONValue extensions = gltfMaterial.get( "extensions" );
        const JSONValue mtoon      = extensions.isObject() ? extensions.get( "VRMC_materials_mtoon" ) : JSONValue{};
        if ( mtoon.isObject() == false )
        {
            // MToon 이 없는 머티리얼(KHR_materials_unlit, PBR)은 평면 툰으로 처리한다.
            Internal::makeFlat( desc );
            return desc;
        }
        // 키가 없으면 `ToonMaterialDef` 의 초기값이다(그 값이 VRMC_materials_mtoon 스키마의 기본값). 틀린 값은 `JSONFields` 가 키 이름과 함께 알리고, 모르는 키는 무시 목록에 간다.
        VrmMtoon1Params params;
        for ( const Internal::Mtoon1ColorLink& link : Internal::kArrMtoon1ColorLink )
        {
            const float4& color  = desc.*link._pDef;
            params.*link._pParam = float3{ color._x, color._y, color._z };
        }
        for ( const Internal::Mtoon1FloatLink& link : Internal::kArrMtoon1FloatLink )
        {
            params.*link._pParam = desc.*link._pDef;
        }
        const expected<void> paramsRead =
            ModelImportJSON::overlayExternal( mtoon, "VRMC_materials_mtoon", context, params, pOutListIgnored,
                                              { "specVersion", "transparentWithZWrite", "renderQueueOffsetNumber", "giEqualizationFactor", "outlineWidthMode", "shadeMultiplyTexture",
                                                "matcapTexture", "shadingShiftTexture", "rimMultiplyTexture", "outlineWidthMultiplyTexture", "uvAnimationMaskTexture" } );
        if ( paramsRead.has_value() == false )
            return unexpected( paramsRead.error() );
        for ( const Internal::Mtoon1ColorLink& link : Internal::kArrMtoon1ColorLink )
        {
            desc.*link._pDef = float4{ params.*link._pParam, 1.0f };
        }
        for ( const Internal::Mtoon1FloatLink& link : Internal::kArrMtoon1FloatLink )
        {
            desc.*link._pDef = params.*link._pParam;
        }
        // 셰이딩 시프트 텍스처는 shadingShiftTextureInfo(index · textureCoord · scale)다.
        const JSONValue shiftTexture = mtoon.get( "shadingShiftTexture" );
        for ( const ToonTextureSlot slot : EnumRange<ToonTextureSlot>{} )
        {
            const string_view key = Internal::kArrTextureSource[slot]._mtoon1Key;
            if ( key.empty() )
                continue; // glTF 기본 머티리얼의 칸은 위 readGltfBase 가 읽었다
            const expected<void> textureRead = Internal::readTextureIndex( mtoon.get( key ), key, desc._arrTexture[slot], pOutListIgnored );
            if ( textureRead.has_value() == false )
                return unexpected( Internal::withContext( textureRead.error(), context ) );
        }
        GltfTextureScaleParams shiftParams;
        shiftParams._scale              = desc._shadingShiftTextureScale;
        const expected<void> shiftScale = ModelImportJSON::overlayExternal( shiftTexture, "VRMC_materials_mtoon.shadingShiftTexture", context, shiftParams, pOutListIgnored,
                                                                            { "index", "texCoord" } );
        if ( shiftScale.has_value() == false )
            return unexpected( shiftScale.error() );
        desc._shadingShiftTextureScale = shiftParams._scale;

        const string outlineMode = mtoon.has( "outlineWidthMode" ) ? mtoon.get( "outlineWidthMode" ).asString() : string( "none" );
        if ( outlineMode == "none" )
            desc._outlineMode = ToonOutlineMode::None;
        else if ( outlineMode == "worldCoordinates" )
            desc._outlineMode = ToonOutlineMode::World;
        else if ( outlineMode == "screenCoordinates" )
            desc._outlineMode = ToonOutlineMode::Screen;
        else
            return unexpected( Internal::withContext( Error{ ErrorType::InvalidArgument, "unknown outlineWidthMode", outlineMode }, context ) );
        return desc;
    }

    const ToonTextureSlotInfo& ToonTextureSlotInfo::get( ToonTextureSlot slot )
    {
        return ToonMaterialDefInternal::kArrSlotInfo[slot];
    }

    bool MaterialTemplateWriter::parse( XMLDocument& document, string_view templateText )
    {
        const MaterialRootParams rootShape{};
        _root       = document.parse( templateText ) ? document.getRoot( "MaterialDef" ) : XMLNode{};
        _properties = _root.isValid() ? XMLFields::findFieldChild( _root, rootShape, rootShape._listProperty ) : XMLNode{};
        return _properties.isValid();
    }

    void MaterialTemplateWriter::setDefaultValue( string_view name, string_view value )
    {
        const MaterialPropertyParams shape{};
        setProperty( name, XMLFields::getFieldAttributeName( shape, shape._defaultValue ), value );
    }

    void MaterialTemplateWriter::setAssetPath( string_view name, string_view path )
    {
        const MaterialPropertyParams shape{};
        setProperty( name, XMLFields::getFieldAttributeName( shape, shape._assetPath ), path );
    }

    void MaterialTemplateWriter::setProperty( string_view name, const string& attributeName, string_view value )
    {
        const MaterialPropertyParams shape{};
        const string                 nameAttribute = XMLFields::getFieldAttributeName( shape, shape._name );
        for ( const XMLNode item : _properties.children( kXMLItemTag ) )
        {
            if ( item.getAttributeText( nameAttribute.c_str() ) != name )
                continue;
            if ( value.empty() == false )
                item.setAttribute( attributeName.c_str(), value );
            return;
        }
        _bMissingProperty = true;
    }

    void MaterialTemplateWriter::setRenderState( MaterialAlphaMode alphaMode, bool bTwoSided ) const
    {
        const MaterialRootParams rootShape{};
        const FixedRenderState   stateShape{};
        XMLFields::writeFieldText( _root, rootShape, rootShape._alphaMode, EnumNameCache::getEnumName( alphaMode ) );
        if ( bTwoSided == false )
            return;
        XMLFields::writeFieldText( _root, stateShape, stateShape._cullMode, EnumNameCache::getEnumName( CullMode::None ) );
        XMLFields::writeFieldText( _root, rootShape, rootShape._bTwoSidedLighting, "true" );
    }

    string ToonMaterialDef::makeMaterialXML( const ToonMaterialDef& desc, const EnumArray<ToonTextureSlot, string>& arrTexturePath, string_view templateText )
    {
        XMLDocument            document;
        MaterialTemplateWriter editor;
        if ( editor.parse( document, templateText ) == false )
            return {};
        const XMLNode root = editor._root;
        MaterialXML::writeName( root, desc._name.empty() ? string_view{ "Toon" } : string_view{ desc._name } );
        editor.setRenderState( desc._alphaMode, desc._bTwoSided == SW_TRUE );

        auto setValue = [&]( string_view name, const string& value )
        { editor.setDefaultValue( name, value ); };
        // 다른 머티리얼과 같은 이름의 칸(발광 · 노멀 · 알파 컷)은 표준 칸 표에서 이름을 얻는다 — 복셀러 · 미리보기가 같은 이름으로 읽는다.
        setValue( kMaterialStandardProperties._baseColor._name, ModelImportUtil::formatMaterialColor( desc._baseColor ) );
        setValue( "_shadeColor", ModelImportUtil::formatMaterialColor( desc._shadeColor ) );
        setValue( kMaterialStandardProperties._emissiveColor._name, ModelImportUtil::formatMaterialColor( desc._emissiveColor ) );
        setValue( "_rimColor", ModelImportUtil::formatMaterialColor( desc._rimColor ) );
        setValue( "_matcapColor", ModelImportUtil::formatMaterialColor( desc._matcapColor ) );
        setValue( "_outlineColor", ModelImportUtil::formatMaterialColor( desc._outlineColor ) );
        setValue( "_shadingShift", ModelImportUtil::formatMaterialNumber( desc._shadingShift ) );
        setValue( "_shadingToony", ModelImportUtil::formatMaterialNumber( desc._shadingToony ) );
        setValue( "_shadowReceive", ModelImportUtil::formatMaterialNumber( desc._shadowReceive ) );
        setValue( kMaterialStandardProperties._emissiveStrength._name, ModelImportUtil::formatMaterialNumber( desc._emissiveStrength ) );
        setValue( "_rimFresnelPower", ModelImportUtil::formatMaterialNumber( desc._rimFresnelPower ) );
        setValue( "_rimLift", ModelImportUtil::formatMaterialNumber( desc._rimLift ) );
        setValue( "_rimLightingMix", ModelImportUtil::formatMaterialNumber( desc._rimLightingMix ) );
        setValue( "_outlineWidth", ModelImportUtil::formatMaterialNumber( desc._outlineWidth ) );
        setValue( "_outlineWidthMode", desc._outlineMode == ToonOutlineMode::Screen ? "1" : "0" );
        setValue( "_outlineLightingMix", ModelImportUtil::formatMaterialNumber( desc._outlineLightingMix ) );
        setValue( "_outlineMaxDistance", ModelImportUtil::formatMaterialNumber( desc._outlineMaxDistance ) );
        setValue( kMaterialStandardProperties._alphaCutoff._name, ModelImportUtil::formatMaterialNumber( desc._alphaCutoff ) );
        setValue( kMaterialStandardProperties._normalScale._name, ModelImportUtil::formatMaterialNumber( desc._normalScale ) );
        setValue( "_uvAnimationScrollSpeedX", ModelImportUtil::formatMaterialNumber( desc._uvAnimationScrollXSpeed ) );
        setValue( "_uvAnimationScrollSpeedY", ModelImportUtil::formatMaterialNumber( desc._uvAnimationScrollYSpeed ) );
        setValue( "_uvAnimationRotationSpeed", ModelImportUtil::formatMaterialNumber( desc._uvAnimationRotationSpeed ) );
        for ( const ToonTextureSlot slot : EnumRange<ToonTextureSlot>{} )
        {
            const ToonTextureSlotInfo& info = ToonTextureSlotInfo::get( slot );
            const string&              path = arrTexturePath[slot];
            editor.setAssetPath( info._propertyName, path );
            if ( info.isMask() == false )
                continue;
            // 텍스처가 없는 채널은 세기 0 이다(묶은 그림의 그 채널 값은 뜻이 없다). MToon 에서 배율이 있는 마스크는 시프트뿐이다.
            const float32 strength = slot == ToonTextureSlot::ShadingShift ? desc._shadingShiftTextureScale : 1.0f;
            setValue( info._maskStrengthName, ModelImportUtil::formatMaterialNumber( path.empty() ? 0.0f : strength ) );
        }
        if ( editor._bMissingProperty )
            return {};

        const MaterialRootParams         rootShape{};
        const MaterialPermutationParams& permutationShape = rootShape._permutations;
        const MaterialStaticSwitch       switchShape{};
        const string                     nameAttribute          = XMLFields::getFieldAttributeName( switchShape, switchShape._name );
        const string                     enabledAttribute       = XMLFields::getFieldAttributeName( switchShape, switchShape._bEnabled );
        const string                     shaderFeatureAttribute = XMLFields::getFieldAttributeName( switchShape, switchShape._bShaderFeature );
        const XMLNode                    permutations           = XMLFields::findFieldChild( root, rootShape, permutationShape );
        for ( const XMLNode item : XMLFields::findFieldChild( permutations, permutationShape, permutationShape._listStaticSwitch ).children( kXMLItemTag ) )
        {
            const string_view name     = item.getAttributeText( nameAttribute.c_str() );
            bool              bEnabled = false;
            if ( name == "Outline" )
                bEnabled = desc._outlineMode != ToonOutlineMode::None && desc._outlineWidth > 0.0f && desc._alphaMode != MaterialAlphaMode::Blend;
            item.setAttribute( enabledAttribute.c_str(), bEnabled ? "1" : "0" );
            // 임포트한 머티리얼의 스위치는 에셋이 정한 값이다. 템플릿(engine toon)이 런타임 스위치로 둔 것도 그 상태만 쿠킹한다.
            item.setAttribute( shaderFeatureAttribute.c_str(), "1" );
        }
        if ( desc._alphaMode == MaterialAlphaMode::Blend )
            XMLFields::findFieldChild( permutations, permutationShape, permutationShape._listAlwaysDefine ).appendChild( kXMLItemTag ).setValue( kMaterialTranslucentDefine );
        return document.saveToString();
    }
} // namespace sw::editor

#include "ToonMaterialDef.cpp.gen.inl"
