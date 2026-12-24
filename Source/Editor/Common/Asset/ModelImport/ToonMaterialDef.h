/**
 * @file ToonMaterialDef.h
 * @brief VRM 의 MToon 머티리얼(0.x 는 `extensions.VRM.materialProperties`, 1.0 은 `VRMC_materials_mtoon`)을 엔진 툰 머티리얼(`engine/materials/toon.material`)로 변환합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"

namespace sw
{
    class DataPath;
    class JSONValue;
} // namespace sw

namespace sw::editor
{
    struct RawImageData;
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 외곽선 두께 모드입니다. MToon 의 outlineWidthMode 에 해당합니다. */
    enum class ToonOutlineMode : uint8
    {
        None,
        World,  ///< 두께가 미터 단위다
        Screen, ///< 두께가 화면 높이에 대한 비율이다. 거리와 무관하다
    };

    /** @brief 알파를 쓰는 방식입니다. glTF 의 alphaMode 와 0.x 의 _BlendMode 에 해당합니다. */
    enum class ToonAlphaMode : uint8
    {
        Opaque,
        Cutout,      ///< 알파 컷오프(alphaMode Mask)
        Transparent, ///< 반투명(alphaMode Blend + MATERIAL_BLEND_TRANSLUCENT)
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct ToonMaterialDef
     * @brief 툰 머티리얼 하나의 값입니다. 이름과 의미는 `toon.hlsl` 의 머티리얼 구조체(MToon 1.0 이름)와 같습니다. 색은 선형입니다.
     * @details 텍스처는 glTF `textures[]` 번호이며 -1 이면 없다. 파일 경로는 머티리얼을 만들 때(`makeMaterialXML`) 정한다.
     */
    struct ToonMaterialDef
    {
        string           _name;
        float4           _baseColor{ 1.0f, 1.0f, 1.0f, 1.0f };
        float4           _shadeColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        float4           _emissiveColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        float4           _rimColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        float4           _matcapColor{ 1.0f, 1.0f, 1.0f, 1.0f };
        float4           _outlineColor{ 0.0f, 0.0f, 0.0f, 1.0f };
        float32          _shadingShift{ 0.0f };
        float32          _shadingToony{ 0.9f };
        float32          _shadowReceive{ 1.0f };
        float32          _emissiveStrength{ 1.0f };
        float32          _rimFresnelPower{ 5.0f };
        float32          _rimLift{ 0.0f };
        float32          _rimLightingMix{ 1.0f };
        float32          _outlineWidth{ 0.0f };
        float32          _outlineLightingMix{ 1.0f };
        float32          _outlineMaxDistance{ 1000.0f };
        float32          _alphaCutoff{ 0.5f };
        float32          _normalScale{ 1.0f };              ///< glTF normalTexture.scale · 0.x _BumpScale
        float32          _shadingShiftTextureScale{ 1.0f }; ///< MToon shadingShiftTexture.scale
        float32          _uvAnimationScrollXSpeed{ 0.0f };  ///< MToon uvAnimationScrollXSpeedFactor(glTF UV / 초)
        float32          _uvAnimationScrollYSpeed{ 0.0f };  ///< MToon uvAnimationScrollYSpeedFactor(glTF UV / 초, v 는 아래가 +)
        float32          _uvAnimationRotationSpeed{ 0.0f }; ///< MToon uvAnimationRotationSpeedFactor(라디안 / 초, UV 중심 (0.5, 0.5) 기준)
        optional<uint32> _baseColorTexture;
        optional<uint32> _shadeTexture;
        optional<uint32> _emissiveTexture;
        optional<uint32> _matcapTexture;
        optional<uint32> _normalTexture;          ///< glTF normalTexture · 0.x _BumpMap
        optional<uint32> _shadingShiftTexture;    ///< MToon shadingShiftTexture
        optional<uint32> _rimMultiplyTexture;     ///< MToon rimMultiplyTexture · 0.x _RimTexture
        optional<uint32> _outlineWidthTexture;    ///< MToon outlineWidthMultiplyTexture · 0.x _OutlineWidthTexture
        optional<uint32> _uvAnimationMaskTexture; ///< MToon uvAnimationMaskTexture · 0.x _UvAnimMaskTexture(b 채널)
        ToonOutlineMode  _outlineMode{ ToonOutlineMode::None };
        ToonAlphaMode    _alphaMode{ ToonAlphaMode::Opaque };
        uint8            _bTwoSided{ SW_FALSE };

        // VRM 머티리얼 읽기와 엔진 툰 머티리얼 쓰기를 담당합니다. 모든 함수가 static 입니다. 지원하는 키의 기준은 리플렉션 구조체(`GltfMaterialParams.h` · `VrmMtoon1Params.h`)이고,
        // 0.x 셰이더 프로퍼티 표도 `Vrm0Mtoon*Params` 칸이다. 원본은 바깥 도구(UniVRM)가 쓴 파일이라 모르는 키 · 지원하지 않는 값
        // (텍스처 확장 · 0 이 아닌 texCoord 등)은 오류로 멈추지 않고 무시 목록에 남긴다(`JSONFields::readExternal` 규칙). 틀린 값은 오류다.
        /**
         * @brief VRM 0.x 의 `materialProperties[]` 원소 하나를 읽습니다. @p gltfMaterial 은 같은 번호의 glTF 머티리얼이며, 셰이더가 `VRM_USE_GLTFSHADER` 일 때 씁니다.
         * @details 0.x 의 색은 감마 공간(유니티 색)이므로 선형으로 바꾼다. 계단은 0.x 의 [ShadeShift, lerp(1, ShadeShift, ShadeToony)] 구간을 1.0 의
         *          (shadingShift, shadingToony) 로 옮겨 같은 경계가 되게 한다. 외곽선 두께는 월드에서는 cm 를 m 로, 화면에서는 NDC 의 1 % 단위를 화면 높이 비율(× 0.005)로 바꾼다.
         * @return 읽은 정의. 지원하지 않는 셰이더나 읽지 못한 값이 있으면 그 이유(대상 앞에 어느 머티리얼인지)입니다.
         */
        [[nodiscard]] static expected<ToonMaterialDef> readVrm0Material( const JSONValue& materialProperty, const JSONValue& gltfMaterial, vector<string>* pOutListIgnored );

        /**
         * @brief VRM 1.0 의 glTF 머티리얼 하나를 읽습니다. `extensions.VRMC_materials_mtoon` 이 있으면 MToon 으로, 없으면 glTF 기본 머티리얼을 평면 툰으로 읽습니다.
         * @details 1.0 의 값은 선형이고 이름이 엔진과 같으므로 그대로 옮긴다. `KHR_materials_emissive_strength` 를 받는다.
         * @return 읽은 정의. 읽지 못한 값이 있으면 그 이유(대상 앞에 어느 머티리얼인지)입니다.
         */
        [[nodiscard]] static expected<ToonMaterialDef> readMtoon1Material( const JSONValue& gltfMaterial, vector<string>* pOutListIgnored );

        /**
         * @brief 엔진 툰 머티리얼을 템플릿으로 @p desc 의 값을 넣은 `.material` 문자열을 만듭니다. 템플릿을 파싱하지 못하거나 템플릿에 쓸 프로퍼티가 없으면 빈 문자열입니다.
         * @param listTexturePath glTF 텍스처 번호에서 색 텍스처 에셋 경로(DDS)로의 대응입니다. 비어 있는 항목은 그 텍스처가 없는 것으로 씁니다.
         * @param listNormalPath 같은 번호의 노멀 쓰임 경로입니다.
         * @param maskPath `packMaskImage` 로 합친 마스크의 경로입니다. 비면 마스크가 없는 머티리얼입니다.
         * @param templateText 툰 머티리얼 템플릿의 글입니다(`EngineDefaultAssets::_toonMaterialTemplate`). 부르는 쪽이 모델마다 한 번 읽어 머티리얼마다 넘긴다 — 머티리얼마다 읽으면 같은 파일을 머티리얼 수만큼 연다.
         */
        static string makeMaterialXML( const ToonMaterialDef& desc, const vector<string>& listTexturePath, const vector<string>& listNormalPath, string_view maskPath,
                                       string_view templateText );

        /**
         * @brief 마스크 셋을 `toon.hlsl` 의 `_toonMaskMap` 한 장으로 합칩니다 — r = 셰이딩 시프트의 r, g = 외곽선 두께의 g, b = UV 애니메이션의 b, a = 255.
         * @details 없는 원본의 채널은 셰이더가 마스크 없이 내던 값(r 0 · g 1 · b 1)입니다. 크기는 가장 큰 원본이고 작은 원본은 최근접으로 늘립니다.
         * @return 셋 다 없으면 false 입니다(@p outMask 는 빕니다).
         */
        [[nodiscard]] static bool packMaskImage( const RawImageData* pShift, const RawImageData* pOutline, const RawImageData* pUVMask, RawImageData& outMask );
    };

    /**
     * @struct MaterialTemplateEditor
     * @brief 머티리얼 견본(`.material` XML)에 임포트한 값을 채웁니다. 툰 · PBR 머티리얼 임포트가 함께 씁니다.
     * @details 견본에 없는 프로퍼티는 조용히 건너뛰지 않고 `_bMissingProperty` 에 남긴다. 견본과 채우는 표가 어긋나면 값이 기본값으로 남은 머티리얼이 나온다.
     */
    struct MaterialTemplateEditor
    {
        XMLNode _root;
        XMLNode _properties;
        bool    _bMissingProperty{ false };

        /** @brief @p templateText 를 @p document 에 읽고 루트 `MaterialDef` 와 `_properties` 를 잡습니다. 둘 중 하나라도 없으면 false 입니다. */
        bool parse( XMLDocument& document, string_view templateText );
        /** @brief 이름이 @p name 인 프로퍼티의 @p pAttribute 를 @p value 로 씁니다. 빈 값은 견본 값을 그대로 둡니다. */
        void setProperty( string_view name, const utf8* pAttribute, string_view value );
        /** @brief 알파 모드(`Opaque` · `Mask` · `Blend`)와 양면(컬 없음 + 양면 조명)을 루트에 씁니다. */
        void setRenderState( const utf8* pAlphaMode, bool bTwoSided ) const;
    };
} // namespace sw::editor
