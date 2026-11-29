#include "pch.h"

#include "DevTools/Cook/ShippedRenderLayer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/pair.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/PlatformConfigOverride.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    const bool* ShippedRenderLayer::findEnabledFlag( RenderPipelineFeature feature ) const
    {
        switch ( feature )
        {
            case RenderPipelineFeature::VolumetricClouds:
                return &_render._skyClouds._bVolumetric;
            case RenderPipelineFeature::VolumetricFog:
                return &_render._volumetricFog._bVolumetric;
            case RenderPipelineFeature::DepthOfField:
                return &_render._bDepthOfField;
            case RenderPipelineFeature::MotionBlur:
                return &_render._bMotionBlur;
            case RenderPipelineFeature::DBufferDecal: // 프로젝트 단위 요구다(언리얼 r.DBuffer 는 프로젝트 설정). 모바일도 프리패스 판으로 그리므로 층이 끄는 칸이 없다
            case RenderPipelineFeature::DepthPrepass:
            case RenderPipelineFeature::AmbientOcclusion: // 아래 화면 효과는 파이프라인 파일이 뺐다고 적는다(`RenderPipelineAsset::isDeclaredUnsupported`)
            case RenderPipelineFeature::ContactShadow:
            case RenderPipelineFeature::ScreenSpaceReflection:
            case RenderPipelineFeature::ScreenSpaceGI:
            case RenderPipelineFeature::TAA:
            case RenderPipelineFeature::Count:
                return nullptr;
        }
        return nullptr;
    }

    bool ShippedRenderLayer::isScaledOff( RenderPipelineFeature feature ) const
    {
        const bool* pEnabled = findEnabledFlag( feature );
        return pEnabled != nullptr && *pEnabled == false;
    }

    bool ShippedRenderLayer::collect( vector<ShippedRenderLayer>& outList )
    {
        const AbsolutePath projectRoot = ProcessRoots::get()._project;
        string             baseJSON;
        string             tiersJSON;
        JSONDocument       tiers;
        if ( FileUtil::readTextFile( projectRoot.join( config::kFileRuntimeEngineConfig ), baseJSON ).has_value() == false ||
             FileUtil::readTextFile( projectRoot.join( config::kFileRuntimeRenderQuality ), tiersJSON ).has_value() == false || tiers.parse( tiersJSON, config::kFileRuntimeRenderQuality ) == false )
        {
            SW_LOG_ERROR_ID( "ShippedRenderLayer.EngineConfigUnreadable", "Cook: '%#' or '%#' could not be read - the shipped render layers are unknown", config::kFileRuntimeEngineConfig,
                             config::kFileRuntimeRenderQuality );
            return false;
        }
        vector<pair<string, string>> listLayer{
            { string( config::kFileRuntimeEngineConfig ), baseJSON }
        }; // (출처 글, 합친 JSON)
        const AbsolutePath   platformRoot = projectRoot.join( config::kDirRuntimePlatformConfig );
        vector<AbsolutePath> listPlatformFolder;
        if ( FileUtil::isDirectory( platformRoot ) && FileUtil::collectFolders( platformRoot, listPlatformFolder, false ) == false )
            return false;
        for ( const AbsolutePath& folder : listPlatformFolder )
        {
            const string overridePath = PlatformConfigOverride::makeEngineConfigPath( PathText::getFileNamePart( folder.str() ) );
            string       overrideJSON;
            string       composedJSON;
            if ( FileUtil::isRegularFile( projectRoot.join( overridePath ) ) == false )
                continue; // 덮어쓰기는 선택 층이다
            if ( FileUtil::readTextFile( projectRoot.join( overridePath ), overrideJSON ).has_value() == false ||
                 PlatformConfigOverride::apply( baseJSON, overrideJSON, overridePath.c_str(), composedJSON ) == false )
                return false;
            listLayer.emplace_back( overridePath, std::move( composedJSON ) );
        }
        vector<string> listTier{ string() }; // 빈 이름 = 단계 없음
        for ( const string& tierName : tiers.getRoot().getMemberNames() )
            listTier.push_back( tierName );
        for ( const pair<string, string>& layer : listLayer )
        {
            for ( const string& tierName : listTier )
            {
                string composedJSON = layer.second;
                if ( tierName.empty() == false && RenderQualityOverride::apply( layer.second, tiersJSON, tierName, layer.first.c_str(), composedJSON ) == false )
                    return false;
                EngineConfig engineConfig{};
                if ( ConfigSubsystem::readConfigJSON( &engineConfig, *EngineConfig::StaticType(), composedJSON, layer.first.c_str() ) == false )
                    return false;
                StringBuilder<constant::buffer::kMax256> sourceName;
                if ( tierName.empty() )
                    sourceName.appendFormat( "%#", layer.first );
                else
                    sourceName.appendFormat( "%# [%#]", layer.first, tierName );
                outList.push_back( ShippedRenderLayer{ string( sourceName.view() ), std::move( engineConfig._render ) } );
            }
        }
        return true;
    }

    void ShippedRenderLayer::collectPipelinePaths( const vector<ShippedRenderLayer>& listLayer, vector<string>& outListPath )
    {
        for ( const ShippedRenderLayer& layer : listLayer )
        {
            for ( const DataPath& path : layer._render._listRenderPipeline )
            {
                if ( VectorUtil::contains( outListPath, path.get() ) == false )
                    outListPath.push_back( path.get() );
            }
        }
    }
} // namespace sw
