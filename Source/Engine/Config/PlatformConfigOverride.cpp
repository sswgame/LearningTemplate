#include "pch.h"

#include "Engine/Config/PlatformConfigOverride.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathText.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "sw/config/ConfigConstants.h"
#include "sw/config/ShippingHostDefaults.h"

namespace sw
{
    namespace
    {
        constexpr string_view kBaseKey = "_base";

        /** @brief @p source 의 키마다 @p target 에 덮습니다. 둘 다 객체인 칸만 안으로 들어간다. @p skipKey 는 맨 위에서 옮기지 않는다. */
        void mergeMembers( const JSONValue& target, const JSONValue& source, string_view skipKey = {} )
        {
            for ( const string& key : source.getMemberNames() )
            {
                if ( skipKey.empty() == false && source.matchesKey( key, skipKey ) )
                    continue;
                const JSONValue sourceValue   = source.get( key );
                const JSONValue targetValue   = target.get( key );
                const bool      bTargetObject = targetValue.isValid() && targetValue.isObject();
                if ( sourceValue.isObject() && bTargetObject )
                {
                    mergeMembers( targetValue, sourceValue );
                    continue;
                }
                target.set( key ).assignFrom( sourceValue );
            }
        }
    } // namespace

    string PlatformConfigOverride::makeEngineConfigPath( string_view platformName )
    {
        const string folder = PathText::joinPath( config::kDirRuntimePlatformConfig, platformName );
        return PathText::joinPath( folder, PathText::getFileNamePart( config::kFileRuntimeEngineConfig ) );
    }

    string PlatformConfigOverride::makeEngineConfigPath()
    {
        return makeEngineConfigPath( build::kPlatformName );
    }

    bool PlatformConfigOverride::apply( string_view baseJSON, string_view overrideJSON, const utf8* pOverrideLabel, string& outJSON )
    {
        JSONDocument baseDocument;
        JSONDocument overrideDocument;
        if ( baseDocument.parse( baseJSON ) == false || baseDocument.getRoot().isObject() == false )
        {
            SW_LOG_ERROR_ID( "Config.OverrideBaseNotObject", "Config override %#: the base layer is not a JSON object", pOverrideLabel );
            return false;
        }
        if ( overrideDocument.parse( overrideJSON, pOverrideLabel ) == false || overrideDocument.getRoot().isObject() == false )
        {
            SW_LOG_ERROR_ID( "Config.OverrideNotObject", "Config override %#: not a JSON object", pOverrideLabel );
            return false;
        }
        mergeMembers( baseDocument.getRoot(), overrideDocument.getRoot() );
        expected<string> merged = baseDocument.dump();
        if ( merged.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Config.OverrideNotWritable", "Config override %#: the merged config could not be written: %# (%#)", pOverrideLabel, merged.error().message(),
                             merged.error().detail() );
            return false;
        }
        outJSON = std::move( *merged );
        return true;
    }

    bool PlatformConfigOverride::applyBaseFile( string_view layerJSON, const DiskPath& layerPath, string& outJSON )
    {
        vector<JSONDocument> listLayer; // 자식부터
        vector<DiskPath>     listPath;
        string               text{ layerJSON };
        DiskPath             path = layerPath;
        while ( true )
        {
            JSONDocument& document = listLayer.emplace_back();
            if ( document.parse( text, path.c_str() ) == false || document.getRoot().isObject() == false )
            {
                SW_LOG_ERROR_ID( "Config.BaseLayerNotObject", "Config %#: not a JSON object", path.c_str() );
                return false;
            }
            listPath.push_back( path );
            const JSONValue baseValue = document.getRoot().get( kBaseKey );
            if ( baseValue.isValid() == false )
                break;
            optional<AbsolutePath> basePath;
            if ( baseValue.isString() )
                basePath = AbsolutePath::tryResolve( baseValue.asString(), path.getParent() );
            if ( basePath.has_value() == false )
            {
                SW_LOG_ERROR_ID( "Config.BaseNotPath", "Config %#: _base must be a file path relative to this file's folder", path.c_str() );
                return false;
            }
            // 깊이 상한은 따로 두지 않는다. 같은 파일을 두 번 지나면 순환 오류라 사슬은 파일 수를 넘지 못한다.
            // 상한을 설정 값(`_dataInheritanceMaxDepth`)으로 잡으면 그 값을 든 EngineConfig 도 이 길로 읽으므로 읽기가 자기 결과에 기댄다.
            for ( const DiskPath& visited : listPath )
            {
                if ( PathText::isSameDiskPath( visited.str(), basePath->str() ) )
                {
                    SW_LOG_ERROR_ID( "Config.BaseCycle", "Config %#: the _base chain returns to '%#' (cycle)", layerPath.c_str(), basePath->c_str() );
                    return false;
                }
            }
            if ( FileUtil::readOptionalTextFile( *basePath, text ) != ReadResult::Read )
            {
                SW_LOG_ERROR_ID( "Config.BaseMissing", "Config %#: the _base file '%#' could not be read", path.c_str(), basePath->c_str() );
                return false;
            }
            path = *basePath;
        }
        if ( listLayer.size() == 1 )
        {
            outJSON = string( layerJSON );
            return true;
        }
        // 맨 위 조상에서 자식 쪽으로 덮는다. 객체 칸은 키마다 안으로 들어가고 그 밖은 자식이 이긴다(`apply` 와 같은 합치기).
        const JSONValue mergedRoot = listLayer.back().getRoot();
        for ( size_t index = listLayer.size() - 1; index-- > 0; )
        {
            mergeMembers( mergedRoot, listLayer[index].getRoot(), kBaseKey );
        }
        expected<string> merged = listLayer.back().dump();
        if ( merged.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Config.BaseNotWritable", "Config %#: the merged config could not be written: %# (%#)", layerPath.c_str(), merged.error().message(), merged.error().detail() );
            return false;
        }
        outJSON = std::move( *merged );
        return true;
    }

    bool PlatformConfigOverride::composeBakedEngineConfig( string& outJSON )
    {
        if ( shipping_host::kEngineConfigPlatformOverrideJSON == nullptr )
        {
            outJSON = shipping_host::kEngineConfigJSON;
            return true;
        }
        StringBuilder<constant::buffer::kMax256> label;
        label.appendFormat( "%# (configure-time copy)", makeEngineConfigPath() );
        return apply( shipping_host::kEngineConfigJSON, shipping_host::kEngineConfigPlatformOverrideJSON, label.c_str(), outJSON );
    }
} // namespace sw

namespace sw
{
    bool RenderQualityOverride::makeOverrideJSON( string_view tiersJSON, string_view tierName, const utf8* pLabel, string& outOverrideJSON )
    {
        JSONDocument document;
        if ( document.parse( tiersJSON, pLabel ) == false || document.getRoot().isObject() == false )
        {
            SW_LOG_ERROR_ID( "Config.RenderQualityNotObject", "Render quality %#: not a JSON object of tier name -> _render override", pLabel );
            return false;
        }
        const JSONValue tier = document.getRoot().get( tierName );
        if ( tier.isValid() == false )
        {
            string listName;
            for ( const string& name : document.getRoot().getMemberNames() )
            {
                if ( listName.empty() == false )
                    listName += ", ";
                listName += name;
            }
            SW_LOG_ERROR_ID( "Config.RenderQualityUnknownTier", "Render quality %#: no tier '%#' (tiers: %#)", pLabel, tierName, listName );
            return false;
        }
        if ( tier.isObject() == false )
        {
            SW_LOG_ERROR_ID( "Config.RenderQualityTierNotObject", "Render quality %#: tier '%#' is not a JSON object", pLabel, tierName );
            return false;
        }
        const expected<string> tierText = tier.dump();
        if ( tierText.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Config.RenderQualityNotWritable", "Render quality %#: tier '%#' could not be written: %# (%#)", pLabel, tierName, tierText.error().message(),
                             tierText.error().detail() );
            return false;
        }
        outOverrideJSON = "{\"_render\":";
        outOverrideJSON += *tierText;
        outOverrideJSON += "}";
        return true;
    }

    bool RenderQualityOverride::apply( string_view baseJSON, string_view tiersJSON, string_view tierName, const utf8* pLabel, string& outJSON )
    {
        string overrideJSON;
        return makeOverrideJSON( tiersJSON, tierName, pLabel, overrideJSON ) && PlatformConfigOverride::apply( baseJSON, overrideJSON, pLabel, outJSON );
    }
} // namespace sw
