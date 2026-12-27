#include "pch.h"

#include "Dev/Tools/Cook/ShippedRenderLayer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/pair.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/Serialization/PlatformConfigOverride.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    bool ShippedRenderLayer::collect( vector<ShippedRenderLayer>& outList )
    {
        const AbsolutePath projectRoot = ProcessRoots::get()._project;
        string             baseJSON;
        string             tiersJSON;
        const bool         bConfigRead = FileUtil::readTextFile( projectRoot.join( config::kFileRuntimeEngineConfig ), baseJSON ).has_value() &&
                                         FileUtil::readTextFile( projectRoot.join( config::kFileRuntimeRenderQuality ), tiersJSON ).has_value();
        if ( bConfigRead == false )
        {
            SW_LOG_ERROR_ID( "ShippedRenderLayer.EngineConfigUnreadable", "Cook: '%#' or '%#' could not be read - the shipped render layers are unknown", config::kFileRuntimeEngineConfig,
                             config::kFileRuntimeRenderQuality );
            return false;
        }
        const optional<vector<string>> tierNames = RenderQualityOverride::readTierNames( tiersJSON, config::kFileRuntimeRenderQuality );
        if ( tierNames.has_value() == false )
            return false;
        vector<pair<string, string>> layers{
            { string( config::kFileRuntimeEngineConfig ), baseJSON }
        }; // (출처 글, 합친 JSON)
        const AbsolutePath   platformRoot = projectRoot.join( config::kDirRuntimePlatformConfig );
        vector<AbsolutePath> platformFolders;
        if ( FileUtil::isFolder( platformRoot ) && FileUtil::collectFolders( platformRoot, platformFolders, ScanDepth::TopOnly ) == false )
            return false;
        for ( const AbsolutePath& folder : platformFolders )
        {
            const string overridePath = PlatformConfigOverride::makeEngineConfigPath( PathUtil::getFileNamePart( folder.str() ) );
            string       overrideJSON;
            string       composedJSON;
            if ( FileUtil::isRegularFile( projectRoot.join( overridePath ) ) == false )
                continue; // 덮어쓰기는 선택 층이다
            if ( FileUtil::readTextFile( projectRoot.join( overridePath ), overrideJSON ).has_value() == false ||
                 PlatformConfigOverride::apply( baseJSON, overrideJSON, overridePath.c_str(), composedJSON ) == false )
                return false;
            layers.emplace_back( overridePath, std::move( composedJSON ) );
        }
        vector<string> tiers{ string() }; // 빈 이름 = 단계 없음
        tiers.insert( tiers.end(), tierNames->begin(), tierNames->end() );
        for ( const pair<string, string>& layer : layers )
        {
            for ( const string& tierName : tiers )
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
                outList.push_back( ShippedRenderLayer{ sourceName.toString(), std::move( engineConfig._render ) } );
            }
        }
        return true;
    }

    void ShippedRenderLayer::collectPipelinePaths( const vector<ShippedRenderLayer>& layers, vector<string>& outPaths )
    {
        for ( const ShippedRenderLayer& layer : layers )
        {
            for ( const DataPath& path : layer._render._renderPipelines )
            {
                VectorUtil::addUnique( outPaths, path.get() );
            }
        }
    }

    void ShippedRenderLayer::collectShaderLODCaps( const vector<ShippedRenderLayer>& layers, vector<uint32>& outCaps )
    {
        for ( const ShippedRenderLayer& layer : layers )
        {
            VectorUtil::addUnique( outCaps, layer._render._maxShaderLOD );
        }
    }
} // namespace sw
