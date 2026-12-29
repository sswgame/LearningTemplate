#include "pch.h"

#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialXML.h"
#include "Engine/System/Config/MaterialQualityLevel.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 기능 define 하나의 조건입니다. 조건이 없는 칸은 비운다. */
        struct MaterialFeatureRule
        {
            static constexpr uint32 kMaxConflictCount = 8;
            static constexpr uint32 kBlendOnly        = EnumUtil::bit<uint32>( MaterialAlphaMode::Blend );
            static constexpr uint32 kOpaqueOnly       = EnumUtil::bit<uint32>( MaterialAlphaMode::Opaque );
            static constexpr uint32 kAnyAlphaMode     = kOpaqueOnly | EnumUtil::bit<uint32>( MaterialAlphaMode::Mask ) | kBlendOnly;
            static constexpr uint32 kNotBlend         = kAnyAlphaMode & ~kBlendOnly;

            const utf8* _pDefine{ nullptr };
            uint32      _alphaModeMask{ kAnyAlphaMode };         ///< 받는 알파 모드(비트 = `MaterialAlphaMode`)
            const utf8* _pReason{ nullptr };                     ///< 다른 알파 모드가 안 되는 까닭
            const utf8* _pRequiredProperty{ nullptr };           ///< 셰이더가 읽는 필수 프로퍼티
            const utf8* _arrConflictDefine[kMaxConflictCount]{}; ///< 함께 쓸 수 없는 기능 define
            bool        _bNeedsBackCull{ false };                ///< `cullMode` 를 덮어 뒷면 말고 다른 면을 거르면 안 된다
            bool        _bNeedsPassBlend{ false };               ///< 블렌드(`blendPreset` · `_listBlendTarget`)를 덮으면 안 된다
        };

        /** @brief 기능 define 표입니다 — 새 기능은 여기 한 줄이다. */
        constexpr MaterialFeatureRule kArrFeatureRule[] = {
            { kMaterialRefractionDefine, MaterialFeatureRule::kBlendOnly, "refraction reads the scene colour copy, which exists only for the transparent pass", nullptr, {} },
            { kMaterialDistortionDefine, MaterialFeatureRule::kBlendOnly, "the distortion pass draws transparent batches only", nullptr, {} },
            { kMaterialOrderIndependentDefine,
             MaterialFeatureRule::kBlendOnly,
             "the weighted transparent pass draws transparent batches only",
             nullptr,
             { kMaterialRefractionDefine, kMaterialDistortionDefine },
             false,
             true },
            { kMaterialOutlineDefine, MaterialFeatureRule::kNotBlend, "the mesh outline pass draws opaque batches only", nullptr, {} },
            { kMaterialDisplacementDefine, MaterialFeatureRule::kAnyAlphaMode, nullptr, kMaterialDisplacementMapProperty, { kMaterialOutlineDefine } },
            { kMaterialDomainPostProcessDefine,
             MaterialFeatureRule::kOpaqueOnly,
             "a post process material is a fullscreen draw without alpha",
             nullptr,
             { kMaterialDomainSurfaceDefine, kMaterialDistortionDefine, kMaterialOutlineDefine, kMaterialVertexDeformDefine, kMaterialDisplacementDefine, kMaterialRefractionDefine, kMaterialTranslucentDefine, kMaterialOrderIndependentDefine } },
            { kMaterialMeshletCullingDefine,
             MaterialFeatureRule::kNotBlend,
             "meshlet culling draws opaque batches only",
             nullptr,
             { kMaterialVertexDeformDefine, kMaterialDisplacementDefine, kMaterialTwoSidedDefine, kMaterialDomainPostProcessDefine },
             true },
        };

        /** @brief 엔진 패스 · 렌더러가 읽는 표지입니다. 표지 머리를 붙이기 전의 이름을 거절하는 데 씁니다(`findRenamedTag`). */
        constexpr const utf8* kArrEngineTagDefine[] = { kMaterialOutlineDefine, kMaterialShadowCastOffDefine, kMaterialOrderIndependentDefine, kMaterialMeshletCullingDefine };
    } // namespace

    const utf8* MaterialPermutation::findRenamedTag( string_view define )
    {
        constexpr string_view kOldPrefix = "MATERIAL_";
        const string_view     name       = getDefineName( define );
        if ( name.substr( 0, kOldPrefix.size() ) != kOldPrefix )
            return nullptr;
        for ( const utf8* pTag : kArrEngineTagDefine )
        {
            if ( name.substr( kOldPrefix.size() ) == string_view( pTag ).substr( string_view( kMaterialTagPrefix ).size() ) )
                return pTag;
        }
        return nullptr;
    }

    bool MaterialPermutation::validateTagNames( const MaterialDef& desc, const vector<MaterialProperty>& listProperty, string_view sourceLabel )
    {
        bool       bValid = true;
        const auto check  = [&desc, sourceLabel, &bValid]( string_view define )
        {
            const utf8* const pTag = findRenamedTag( define );
            if ( pTag == nullptr )
                return;
            SW_LOG_ERROR_ID( "Material.RenamedTag", "머티리얼 '%#'(%#): %# 는 이름이 바뀌었다 - %# 로 적는다", desc._name, sourceLabel, define, pTag );
            bValid = false;
        };
        for ( const string& define : desc._permutations._listAlwaysDefine )
        {
            check( define );
        }
        for ( const MaterialStaticSwitch& entry : desc._permutations._listStaticSwitch )
        {
            check( entry._keyword );
            check( entry._keywordOff );
        }
        for ( const MaterialMultiCompile& multiCompile : desc._permutations._listMultiCompile )
        {
            check( multiCompile._selected );
            for ( const string& option : multiCompile._listChoice )
            {
                check( option );
            }
        }
        for ( const MaterialProperty& prop : listProperty )
        {
            check( prop._shaderKeyword );
        }
        return bValid;
    }

    bool MaterialPermutation::validateFeatures( const MaterialDef& desc, const vector<MaterialProperty>& listProperty, const vector<string>& listDefine, string_view sourceLabel )
    {
        const auto hasDefine = [&listDefine]( string_view define )
        { return hasDefineName( listDefine, define ); };
        bool bSupported = true;
        for ( const MaterialFeatureRule& rule : kArrFeatureRule )
        {
            if ( hasDefine( rule._pDefine ) == false )
                continue;
            if ( ( rule._alphaModeMask & EnumUtil::bit<uint32>( desc._alphaMode ) ) == 0u )
            {
                SW_LOG_ERROR_ID( "Material.UnsupportedFeature", "Material '%#' (%#): %# does not work with alphaMode %# - %#", desc._name, sourceLabel, rule._pDefine, EnumNameCache::getEnumName( desc._alphaMode ), rule._pReason );
                bSupported = false;
            }
            for ( const utf8* pConflict : rule._arrConflictDefine )
            {
                if ( pConflict == nullptr || hasDefine( pConflict ) == false )
                    continue;
                SW_LOG_ERROR_ID( "Material.UnsupportedFeature", "Material '%#' (%#): %# and %# cannot be drawn together", desc._name, sourceLabel, rule._pDefine, pConflict );
                bSupported = false;
            }
            const RenderStateOverride& state        = desc._renderStateOverride;
            const bool                 bNotBackCull = static_cast<uint8>( state._mask._cullMode ) != 0 && state._values._cullMode != CullMode::Back;
            if ( rule._bNeedsBackCull && bNotBackCull )
            {
                SW_LOG_ERROR_ID( "Material.UnsupportedFeature", "머티리얼 '%#'(%#): %# 는 뒷면 컬링이어야 한다 - meshlet 원뿔 판정이 뒤를 보는 삼각형을 뺀다", desc._name, sourceLabel, rule._pDefine );
                bSupported = false;
            }
            if ( rule._bNeedsPassBlend && state._blendTargetCount != 0 )
            {
                SW_LOG_ERROR_ID( "Material.UnsupportedFeature", "머티리얼 '%#'(%#): %# 는 블렌드를 덮을 수 없다 - 누적식은 패스가 정하고 곧은 알파만 섞는다", desc._name, sourceLabel, rule._pDefine );
                bSupported = false;
            }
            const bool bPropertyMissing = rule._pRequiredProperty != nullptr && ContainerUtil::containsIf( listProperty, [&rule]( const MaterialProperty& prop )
            { return string_view( prop._name ) == rule._pRequiredProperty; } ) == false;
            if ( bPropertyMissing )
            {
                SW_LOG_ERROR_ID( "Material.UnsupportedFeature", "Material '%#' (%#): %# needs the property '%#'", desc._name, sourceLabel, rule._pDefine, rule._pRequiredProperty );
                bSupported = false;
            }
        }
        return bSupported;
    }

    uint64 MaterialPermutation::getPermutationGeneration()
    {
        const MaterialCache* const pCache = AssetManager::findAssetCache<MaterialCache>( engine::EngineScopeUtil::findSubsystem<AssetManager>() );
        return pCache != nullptr ? pCache->getPermutationLog().getGeneration() : 0u; // 0 = 모름(세대는 1 부터)
    }

    void MaterialPermutation::recordPermutationChange( const void* pOwner )
    {
        MaterialCache* const pCache = AssetManager::findAssetCache<MaterialCache>( engine::EngineScopeUtil::findSubsystem<AssetManager>() );
        if ( pCache != nullptr )
            pCache->getPermutationLog().record( pOwner ); // 엔진 없이 만든 머티리얼은 읽는 쪽도 "모름" 이라 적을 곳이 없다
    }

    void MaterialPermutation::appendUniqueDefine( vector<string>& outListDefine, string_view define )
    {
        if ( define.empty() )
            return;
        VectorUtil::addUnique( outListDefine, define );
    }

    void MaterialPermutation::mergeDefine( vector<string>& inoutListDefine, string_view define )
    {
        if ( define.empty() )
            return;
        const string_view name = getDefineName( define );
        for ( string& existing : inoutListDefine )
        {
            if ( getDefineName( existing ) == name )
            {
                existing = string( define );
                return;
            }
        }
        inoutListDefine.push_back( string( define ) );
    }

    bool MaterialPermutation::hasDefineName( const vector<string>& listDefine, string_view name )
    {
        return name.empty() == false && ContainerUtil::containsIf( listDefine, [name]( const string& define )
        { return getDefineName( define ) == name; } );
    }

    bool MaterialPermutation::isMaterialTag( string_view define )
    {
        return StringUtil::startsWith( define, kMaterialTagPrefix );
    }

    vector<string> MaterialPermutation::makeShaderDefines( const vector<string>& listDefine )
    {
        vector<string> listShaderDefine;
        listShaderDefine.reserve( listDefine.size() );
        for ( const string& define : listDefine )
        {
            if ( isMaterialTag( define ) == false )
                listShaderDefine.push_back( define );
        }
        return listShaderDefine;
    }

    string MaterialPermutation::makeTextureCountDefine( uint32 count )
    {
        StringBuilder<constant::buffer::kMax64> builder;
        builder.appendFormat( "%#=%#", kMaterialTextureCountDefine, count );
        return builder.toString();
    }

    void MaterialPermutation::appendUsageDefines( MaterialUsageFlags usage, vector<string>& outListDefine )
    {
        // define 이름은 열거자 이름에서 만든다(`PostProcess` → `MATERIAL_USAGE_POST_PROCESS`). 셰이더 쪽 철자의 원본은 MaterialUsageFlags 하나다.
        for ( uint32 bit = 0; bit < sizeof( MaterialUsageFlags ) * 8; ++bit )
        {
            const MaterialUsageFlags usageBit = static_cast<MaterialUsageFlags>( 1u << bit );
            if ( EnumUtil::hasFlag( usage, usageBit ) == false )
                continue;
            const utf8* pName = EnumNameCache::getEnumName( usageBit );
            SW_ASSERT( StringUtil::equals( pName, "Unknown" ) == false ); // 비트마다 ENUM 이름이 있어야 define 이 생긴다
            StringBuilder<constant::buffer::kMax64> define;
            define.appendFormat( "MATERIAL_USAGE_%#", StringUtil::toSnakeCase( pName, true ) );
            MaterialPermutation::appendUniqueDefine( outListDefine, define.view() );
        }
    }

    void MaterialPermutation::appendQualityDefines( MaterialQualityLevel assetQuality, MaterialQualityLevel platformQuality, vector<string>& outListDefine )
    {
        const MaterialQualityLevel              quality = assetQuality < platformQuality ? assetQuality : platformQuality;
        StringBuilder<constant::buffer::kMax64> define;
        define.appendFormat( "MATERIAL_QUALITY=%#", static_cast<uint32>( quality ) );
        MaterialPermutation::appendUniqueDefine( outListDefine, define.view() );
        define.clear();
        define.appendFormat( "MATERIAL_QUALITY_%#", StringUtil::toUpper( EnumNameCache::getEnumName( quality ) ) );
        MaterialPermutation::appendUniqueDefine( outListDefine, define.view() );
    }

    void MaterialPermutation::appendShaderLODDefine( uint32 assetLOD, uint32 maxLOD, vector<string>& outListDefine )
    {
        StringBuilder<constant::buffer::kMax64> define;
        define.appendFormat( "SHADER_LOD=%#", assetLOD < maxLOD ? assetLOD : maxLOD );
        MaterialPermutation::appendUniqueDefine( outListDefine, define.view() );
    }

    void MaterialPermutation::appendSurfaceModelDefines( MaterialSurfaceModel model, vector<string>& outListDefine )
    {
        StringBuilder<constant::buffer::kMax64> define;
        define.appendFormat( "MATERIAL_SURFACE_MODEL_%#", StringUtil::toUpper( EnumNameCache::getEnumName( model ) ) );
        MaterialPermutation::appendUniqueDefine( outListDefine, define.view() );
        if ( isForwardOnlySurfaceModel( model ) )
            MaterialPermutation::appendUniqueDefine( outListDefine, kMaterialForwardOnlyDefine );
    }

    bool MaterialPermutation::isForwardOnlySurfaceModel( MaterialSurfaceModel model )
    {
        return model == MaterialSurfaceModel::Toon || model == MaterialSurfaceModel::Hair || model == MaterialSurfaceModel::CustomLit;
    }

    bool MaterialPassFilter::shouldDraw( const vector<string>* pListMaterialDefine ) const
    {
        const auto hasDefine = [pListMaterialDefine]( string_view define )
        { return pListMaterialDefine != nullptr && MaterialPermutation::hasDefineName( *pListMaterialDefine, define ); };
        if ( hasDefine( kMaterialDomainPostProcessDefine ) )
            return false; // 메시에 붙지 않는다 — 풀스크린 PSO 하나로만 그린다(`FramePostProcessMaterials`)
        if ( _excludedDefine.empty() == false && hasDefine( _excludedDefine ) )
            return false;
        return _requiredDefine.empty() || hasDefine( _requiredDefine );
    }
} // namespace sw
