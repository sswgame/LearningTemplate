/**
 * @file MaterialDef.h
 * @brief 머티리얼 에셋의 디스크립터(셰이더 경로 · 프로퍼티 · 알파 · 표면 모델)와 런타임 프로퍼티 데이터입니다.
 */
#pragma once
#include "Core/Base/Constants.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/Core/ShaderScalarType.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/System/Config/MaterialQualityLevel.h"

#include "shared/surface/shading_model_ids.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 머티리얼의 알파 다루는 법입니다(glTF alphaMode · 언리얼 Blend Mode 자리). 배치 목록과 셰이더 변형이 여기서 정해진다.
     */
    ENUM()
    enum class MaterialAlphaMode : uint8
    {
        Opaque, ///< 불투명 배치 목록
        Mask,   ///< 불투명 배치 목록. `alphaCutoff` 보다 작은 알파를 버린다(`MATERIAL_ALPHA_CUTOFF` — 깊이 패스도 같은 모양으로 오린다)
        Blend,  ///< 반투명 배치 목록. 반투명 패스의 블렌드를 쓰고, 머티리얼이 프리셋으로 덮을 수 있다
    };

    /**
     * @brief 머티리얼의 표면 모델입니다 — 표면 값(알베도 · 노멀 · 거칠기 · 금속도 · 발광)을 빛과 어떻게 합치는지, 그래서 어느 패스가 그 값을 담을 수 있는지를 정한다.
     * @details 언리얼 Material Shading Model · 유니티 셰이더 그래프 Material(Lit · Unlit) · Godot `render_mode unshaded` 자리다. `.material` 의 필수 칸 `surfaceModel` 이고
     *          (`_base` 로 물려받는다), 셰이더 define `MATERIAL_SURFACE_MODEL_<이름>` 을 낸다(`MaterialPermutation::appendSurfaceModelDefines`). 셰이더 뼈대
     *          (material_shader.hlsli)가 그 define 과 셰이더가 고른 조명 훅이 맞는지 보고 어긋나면 쿠킹이 멈춘다 — 데이터와 셰이더가 다른 모델을 말할 수 없다.
     *          G버퍼에 칸이 없는 모델(`Toon` · `Hair` · `CustomLit`)은 `MATERIAL_FORWARD_ONLY` 를 모델이 낸다 — `.material` 에 그 define 을 적으면 읽기 오류다.
     */
    ENUM()
    enum class MaterialSurfaceModel : uint8
    {
        Lit,       ///< 기본 PBR(`SW_MATERIAL_DEFAULT_LIGHTING`), 또는 G버퍼 셰이딩 모델 번호를 스스로 고르는 겹 셰이딩(`SW_MATERIAL_CUSTOM_LIGHTING` + `SW_MATERIAL_CUSTOM_SHADING`)
        Unlit,     ///< 표면 색 그대로(`SW_MATERIAL_UNLIT`) — G버퍼에는 Unlit 번호로 간다
        Emissive,  ///< 기본 PBR + 자체 발광 훅(`SW_MATERIAL_EMISSIVE`) — G버퍼 발광 칸으로 디퍼드에서도 그린다
        Toon,      ///< 셀 셰이딩(toon.hlsl — 계단 · 그림자색 · 림 · 맷캡). 포워드 전용
        Hair,      ///< 머리카락 Marschner(hair.hlsl · 그래프 셰이딩 모델 Hair). 포워드 전용
        CustomLit, ///< 셰이더가 정한 그 밖의 조명 식(물 · 2D 빛). 포워드 전용
    };

    /**
     * @brief G버퍼 알베도 알파에 실리는 셰이딩 모델 번호입니다. 값은 셰이더와 같은 표(shading_model_ids.hlsli)에서 온다.
     * @details 머티리얼이 고르는 값이라 머티리얼 쪽에 둔다(언리얼 `EMaterialShadingModel` 자리) — 렌더러를 짓지 않는 전용 서버 구성의 머티리얼 그래프 컴파일도 읽는다.
     *          머티리얼 그래프 Output 의 설정 ShadingModel 도 이 형식이다(MaterialGraphCompileResult::_shadingModel). 번호 표를 두 벌 두지 않는다.
     *          열거자 옆 글(`Text`)은 G버퍼 디버그 표시의 값 줄 이름이다(에디터 `GBufferTexelDecoder::getShadingModelName`).
     */
    ENUM()
    enum class ShadingModelID : uint8
    {
        None                ENUMERATOR( Text = "Shading model: None" )                = SW_SHADING_MODEL_ID_NONE,
        Unlit               ENUMERATOR( Text = "Shading model: Unlit" )               = SW_SHADING_MODEL_ID_UNLIT,
        DefaultLit          ENUMERATOR( Text = "Shading model: DefaultLit" )          = SW_SHADING_MODEL_ID_DEFAULT_LIT,
        Subsurface          ENUMERATOR( Text = "Shading model: Subsurface" )          = SW_SHADING_MODEL_ID_SUBSURFACE,
        Cloth               ENUMERATOR( Text = "Shading model: Cloth" )               = SW_SHADING_MODEL_ID_CLOTH,
        ClearCoat           ENUMERATOR( Text = "Shading model: ClearCoat" )           = SW_SHADING_MODEL_ID_CLEAR_COAT,
        Hair                ENUMERATOR( Text = "Shading model: Hair" )                = SW_SHADING_MODEL_ID_HAIR,
        Eye                 ENUMERATOR( Text = "Shading model: Eye" )                 = SW_SHADING_MODEL_ID_EYE,
        ThinTranslucent     ENUMERATOR( Text = "Shading model: ThinTranslucent" )     = SW_SHADING_MODEL_ID_THIN_TRANSLUCENT,
        Anisotropic         ENUMERATOR( Text = "Shading model: Anisotropic" )         = SW_SHADING_MODEL_ID_ANISOTROPIC,
        SubsurfaceCoat      ENUMERATOR( Text = "Shading model: SubsurfaceCoat" )      = SW_SHADING_MODEL_ID_SUBSURFACE_COAT,
        ClothCoat           ENUMERATOR( Text = "Shading model: ClothCoat" )           = SW_SHADING_MODEL_ID_CLOTH_COAT,
        ThinTranslucentCoat ENUMERATOR( Text = "Shading model: ThinTranslucentCoat" ) = SW_SHADING_MODEL_ID_THIN_TRANSLUCENT_COAT,
        Count                                                                         = SW_SHADING_MODEL_ID_COUNT,
    };
    static_assert( SW_SHADING_MODEL_ID_COUNT <= ( 1u << SW_SHADING_MODEL_ID_BITS ), "shading model IDs must fit the low bits of the albedo alpha (the high bits carry the lighting channels)" );
    static_assert( SW_SHADING_MODEL_ID_BITS + SW_LIGHTING_CHANNEL_COUNT == 8u, "shading model ID bits plus lighting channel bits fill the 8-bit albedo alpha" );

    /** @brief 값 글을 CB 칸에 쓰는 방식입니다. 방식마다 쓰는 함수는 `MaterialPacking.cpp` 의 `kPackTable` 이 고른다. */
    ENUM()
    enum class MaterialPackType : uint8
    {
        None,        ///< 쓰지 않는다(CB 에 들어가지 않는 종류)
        Numeric,     ///< 글을 그대로 셰이더 타입의 수로 읽는다
        Bool,        ///< 불리언 글
        Range,       ///< float 로 읽어 [min, max] 로 자른다
        Enum,        ///< 열거자 이름 · 숫자
        BitFlag,     ///< 열거자 이름의 `|` 조합
        ChannelMask, ///< `RGBA` 글자 조합 · 0..15
        Texture,     ///< 붙은 텍스처의 bindless 인덱스
        Count,
    };

    /**
     * @brief 머티리얼 프로퍼티 타입 종류입니다. 이름이 `.material` 의 type 글이다.
     * @details 값은 `MaterialPropertyTypeInfo` 의 칸 차례(패킹 크기, 기본 셰이더 타입, 성분의 수 종류, 쓰기 방식)다 — 종류를 더하면 여기 한 줄이다.
     */
    ENUM( Data = "MaterialPropertyTypeInfo" )
    enum class MaterialPropertyType : uint8
    {
        Float          ENUMERATOR( Data = { 4, MaterialPropertyType::Float, ShaderScalarType::Float, MaterialPackType::Numeric } ),
        Float2         ENUMERATOR( Data = { 8, MaterialPropertyType::Float2, ShaderScalarType::Float, MaterialPackType::Numeric } ),
        Float3         ENUMERATOR( Data = { 12, MaterialPropertyType::Float3, ShaderScalarType::Float, MaterialPackType::Numeric } ),
        Float4         ENUMERATOR( Data = { 16, MaterialPropertyType::Float4, ShaderScalarType::Float, MaterialPackType::Numeric } ),
        Float4x4       ENUMERATOR( Data = { 64, MaterialPropertyType::Float4x4, ShaderScalarType::Float, MaterialPackType::Numeric } ),
        Uint           ENUMERATOR( Data = { 4, MaterialPropertyType::Uint, ShaderScalarType::Uint, MaterialPackType::Numeric } ),
        Uint2          ENUMERATOR( Data = { 8, MaterialPropertyType::Uint2, ShaderScalarType::Uint, MaterialPackType::Numeric } ),
        Uint3          ENUMERATOR( Data = { 12, MaterialPropertyType::Uint3, ShaderScalarType::Uint, MaterialPackType::Numeric } ),
        Uint4          ENUMERATOR( Data = { 16, MaterialPropertyType::Uint4, ShaderScalarType::Uint, MaterialPackType::Numeric } ),
        Int            ENUMERATOR( Data = { 4, MaterialPropertyType::Int, ShaderScalarType::Int, MaterialPackType::Numeric } ),
        Int2           ENUMERATOR( Data = { 8, MaterialPropertyType::Int2, ShaderScalarType::Int, MaterialPackType::Numeric } ),
        Int3           ENUMERATOR( Data = { 12, MaterialPropertyType::Int3, ShaderScalarType::Int, MaterialPackType::Numeric } ),
        Int4           ENUMERATOR( Data = { 16, MaterialPropertyType::Int4, ShaderScalarType::Int, MaterialPackType::Numeric } ),
        Bool           ENUMERATOR( Data = { 4, MaterialPropertyType::Uint, ShaderScalarType::Uint, MaterialPackType::Bool } ),
        Range          ENUMERATOR( Data = { 4, MaterialPropertyType::Float, ShaderScalarType::Float, MaterialPackType::Range } ),
        Color          ENUMERATOR( Data = { 16, MaterialPropertyType::Float4, ShaderScalarType::Float, MaterialPackType::Numeric } ),
        Enum           ENUMERATOR( Data = { 4, MaterialPropertyType::Uint, ShaderScalarType::Uint, MaterialPackType::Enum } ),
        BitFlag        ENUMERATOR( Data = { 4, MaterialPropertyType::Uint, ShaderScalarType::Uint, MaterialPackType::BitFlag } ),
        ChannelMask    ENUMERATOR( Data = { 4, MaterialPropertyType::Uint, ShaderScalarType::Uint, MaterialPackType::ChannelMask } ),
        Texture2D      ENUMERATOR( Data = { 4, MaterialPropertyType::Uint, ShaderScalarType::Uint, MaterialPackType::Texture } ),
        TextureCube    ENUMERATOR( Data = { 4, MaterialPropertyType::Uint, ShaderScalarType::Uint, MaterialPackType::Texture } ),
        Texture3D      ENUMERATOR( Data = { 4, MaterialPropertyType::Uint, ShaderScalarType::Uint, MaterialPackType::Texture } ),
        Texture2DArray ENUMERATOR( Data = { 4, MaterialPropertyType::Uint, ShaderScalarType::Uint, MaterialPackType::Texture } ),
        Keyword        ENUMERATOR( Data = { 0, MaterialPropertyType::Unknown, ShaderScalarType::Unknown, MaterialPackType::None } ),
        Unknown        ENUMERATOR( Data = { 0, MaterialPropertyType::Unknown, ShaderScalarType::Unknown, MaterialPackType::None } ),
        Count, ///< 종류 수. 파일에 적지 않는다
    };

    /** @brief 프로퍼티 종류 하나의 성질입니다. */
    struct MaterialPropertyTypeInfo
    {
        uint32               _size;              ///< 셰이더 · CB 칸으로 쓸 때의 패킹 크기(0 = CB 에 안 들어감)
        MaterialPropertyType _defaultShaderType; ///< 기본 셰이더 타입(리플렉션 전 `MaterialPacking::getDefaultShaderTypeFor`)
        ShaderScalarType     _scalar;            ///< 셰이더 타입으로 쓸 때 성분의 수 종류
        MaterialPackType     _packType;          ///< 값 글을 CB 칸에 쓰는 방식
    };

    /** @brief 머티리얼 enum 항목 하나(`<_enumEntries><item name value/>`)입니다. */
    REFLECT()
    struct SW_API MaterialEnumEntry
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY()
        uint32 _value{ 0 };
    };

    /// @brief 머티리얼 프로퍼티입니다(타입, 기본값, 패킹 오프셋).
    struct SW_API MaterialProperty
    {
        string _name;

        /** @brief 작성 기본값입니다. XML 의 `_defaultValue` 이며, 로드할 때 `_value` 의 기본으로 씁니다. */
        string _defaultValue;
        /** @brief 현재 패킹 값입니다(처음에는 `_defaultValue` 와 같습니다). */
        string _value;

        string                    _assetPath;
        string                    _enumType;
        vector<MaterialEnumEntry> _listEnumEntry;

        string _displayName;
        string _group;
        string _tooltip;
        string _shaderKeyword;
        /** @brief 값을 주는 머티리얼 파라미터 묶음(`MaterialParameterCollection`)입니다. 비면 묶지 않습니다. */
        string _collectionPath;
        /** @brief 묶음 안의 이름입니다. `_collectionPath` 와 함께 적습니다. */
        string _collectionParameter;

        float32              _min;
        float32              _max;
        uint32               _offset;
        uint32               _size;
        uint32               _textureIndex; ///< 셰이더가 읽는 텍스처 값 — 네이티브 bindless 는 SRV 번호, 에뮬(DX11 · GL · WebGPU)은 칸 서수. 없으면 `kInvalidDescriptorIndex` 와 같은 값
        MaterialPropertyType _type;

        MaterialPropertyType   _shaderType;
        uint8                  _bHDR      : 1;
        uint8                  _bSRGB     : 1;
        uint8                  _bHidden   : 1;
        uint8                  _bAdvanced : 1;
        [[maybe_unused]] uint8 _reserved  : 4;

        /** @brief 플래그와 범위를 끈 기본값으로 만듭니다. */
        MaterialProperty() noexcept;

        /** @brief 지금 값의 글입니다. `_value` 가 비었으면 `_defaultValue` 입니다. */
        const string& getValueText() const { return _value.empty() ? _defaultValue : _value; }
        /** @brief 값이 셰이더 키워드를 켜고 끄는 칸(`shaderKeyword` 를 적은 Bool · Keyword)이면 true 입니다. 값을 바꾸면 define 이 바뀌고 인스턴스는 덮지 못합니다. */
        bool usesShaderKeyword() const { return ( _type == MaterialPropertyType::Bool || _type == MaterialPropertyType::Keyword ) && _shaderKeyword.empty() == false; }
    };

    /**
     * @brief 스위치, 멀티 컴파일, 품질을 합친 퍼뮤테이션입니다. 품질 열거 값을 쓰므로 MaterialPermutation.h(패스 · 프레임 헤더가 끈다)가 아니라 여기 둔다.
     * @details PROPERTY 가 `.material` 의 `<_permutations quality shaderLOD usage>` 칸이다. 목록은 감싼 자식 원소(`<_alwaysDefines><item>…</item></_alwaysDefines>`)다.
     */
    REFLECT()
    struct SW_API MaterialPermutationDef
    {
        REFLECT_BODY();

        /** @brief 쿠킹 · 미리 만들기가 모든 조합을 다루는 런타임 스위치(`bShaderFeature="0"`) 수의 상한입니다. 조합이 2^n 이라 넘으면 에셋 상태만 쿠킹하고 오류로 알린다. */
        static constexpr uint32 kMaxRuntimeStaticSwitchCount = 4;

        PROPERTY()
        MaterialQualityLevel _quality{ MaterialQualityLevel::High };
        PROPERTY()
        MaterialUsageFlags _usage{ MaterialUsageFlags::StaticMesh };
        PROPERTY()
        uint32 _shaderLOD{ 300 }; ///< 에셋의 셰이더 LOD. define 은 이 값과 `RenderSettings::_maxShaderLOD` 중 낮은 쪽이다
        PROPERTY( ChildElement, Name = "_alwaysDefines" )
        vector<string> _listAlwaysDefine{};
        PROPERTY( Name = "_staticSwitches" )
        vector<MaterialStaticSwitch> _listStaticSwitch{};
        PROPERTY( Name = "_multiCompiles" )
        vector<MaterialMultiCompile> _listMultiCompile{};

        /** @brief 늘 켜는 define 에 @p define 이 있으면 true 입니다. */
        [[nodiscard]] bool hasAlwaysDefine( string_view define ) const;
        /** @brief `findSwitch` 의 고칠 수 있는 판입니다. */
        [[nodiscard]] MaterialStaticSwitch* findSwitch( const hashed_string& name, bool bMatchKeyword )
        {
            return const_cast<MaterialStaticSwitch*>( static_cast<const MaterialPermutationDef*>( this )->findSwitch( name, bMatchKeyword ) );
        }
        /**
         * @brief 런타임 스위치(`bShaderFeature="0"`)의 번호를 @p outListIndex 에 모읍니다. 수가 상한(`kMaxRuntimeStaticSwitchCount`)을 넘으면 false 입니다.
         * @details false 면 조합이 쿠킹되지 않아 에셋 상태만 쓴다 — 변형 모으기 · 기본 변형 · 장면의 기본 변형 판정이 이 한 판정을 따른다.
         */
        [[nodiscard]] bool collectCookedRuntimeSwitches( vector<size_t>& outListIndex ) const;
        /** @brief 쿠킹되는 런타임 스위치 중 켠 것이 있으면 true 입니다. 그런 머티리얼만 지금 조합과 다른 기본 변형(모두 끔)을 가진다. */
        [[nodiscard]] bool hasEnabledCookedRuntimeSwitch() const;

    private:
        /** @brief 정적 스위치를 이름으로 찾습니다. @p bMatchKeyword 면 켬 키워드도 이름으로 받습니다(`Material::setStaticSwitch` · 인스턴스 `setKeywordEnabled`). 없으면 nullptr 입니다. */
        [[nodiscard]] const MaterialStaticSwitch* findSwitch( const hashed_string& name, bool bMatchKeyword ) const;
    };

    /// @brief 머티리얼 에셋의 디스크립터입니다(셰이더 경로, 프로퍼티, 퍼뮤테이션).
    struct MaterialDef
    {
        /** @brief .material 리소스에서 채웁니다(팩별 C++ 기본값 없음). */
        string                 _name;
        string                 _shaderPath;
        MaterialAlphaMode      _alphaMode{ MaterialAlphaMode::Opaque };    ///< 어느 배치 목록으로 가고 알파를 어떻게 쓰는지입니다
        MaterialSurfaceModel   _surfaceModel{ MaterialSurfaceModel::Lit }; ///< 표면 값을 빛과 합치는 법입니다. `.material` 에서는 필수 칸이다(초기값은 코드로 만든 머티리얼의 형식일 뿐)
        uint8                  _bTwoSidedLighting{ SW_FALSE };             ///< 뒷면에서 노멀을 뒤집습니다(`MATERIAL_TWO_SIDED`). `cullMode="None"` 과 함께 적습니다
        float32                _alphaCutoff{ 0.5f };                       ///< `Mask` 의 문턱값입니다. 셰이더의 `_alphaCutoff` 프로퍼티로 간다
        string                 _blendPreset;                               ///< 블렌드 프리셋 이름입니다. 저장용 — 값은 `_renderStateOverride` 에 풀려 있다
        int32                  _renderQueue{ 0 };                          ///< 그리기 순서입니다. 작은 것부터 그립니다(유니티 renderQueue · 언리얼 Translucency Sort Priority 자리). 0 이 기본입니다
        RenderStateOverride    _renderStateOverride;                       ///< 패스의 렌더 상태 위에 덮는 칸입니다(표: `docs/agents/Rendering.md`). 프리셋이 없으면 블렌드 칸 `[0, _blendTargetCount)` 가 `.material` 의 `_listBlendTarget` 이다
        MaterialPermutationDef _permutations;
        /** @brief 부모 머티리얼(`.material` 루트의 `_base`)입니다. 비어 있지 않으면 위 칸은 부모를 펼친 값이고, 저장은 부모와 다른 칸만 적는다. */
        string _parentPath;
    };

    /**
     * @struct MaterialParameterHandle
     * @brief 이름으로 한 번 찾아 둔 머티리얼 프로퍼티의 자리입니다(`Material::findParameter`). 같은 배치 동안 이름을 다시 찾지 않습니다(유니티 `Shader.PropertyToID`, 언리얼 MID 의 파라미터 색인 자리).
     * @details 배치 세대를 함께 들어 프로퍼티 목록 · 오프셋이 바뀌면(다시 읽기 · 셰이더 레이아웃 맞춤) 저절로 낡는다 — 낡은 자리로는 `Material::findProperty( handle )` 가 아무것도 내지 않는다.
     *          오프셋 · 종류는 들지 않는다(프로퍼티가 정본이다).
     */
    struct MaterialParameterHandle
    {
        uint32 _index{ constant::InvalidIndex::kUint32 }; ///< 프로퍼티 번호. 그 이름이 없으면 무효다(없음도 한 번만 찾는다)
        uint32 _layoutGeneration{ 0 };                    ///< 찾을 때의 배치 세대(0 은 찾지 않음)
    };
} // namespace sw
