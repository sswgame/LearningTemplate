#include "pch.h"

#include "Engine/System/Config/DefaultAssetTable.h"

#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Rendering/Graphics/Core/ShaderSourceAsset.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    bool DefaultAssetTable::isMissingForHost( const string& path )
    {
        const bool bNotInThisPackage = engine::EngineScopeUtil::getSubsystem<AssetPaths>().isExcludedForHost( path ) || ( AssetIO::getContentSource() == ContentSource::Cooked && ShaderSourceAsset::isRawSource( path ) );
        return bNotInThisPackage == false && AssetIO::hasAsset( AssetID{ path } ) == false;
    }

    bool DefaultAssetTable::validateRead( const bool bRead, const AssetID& assetID, const void* pTable, const TypeInfo& typeInfo )
    {
        const string_view path  = assetID.view();
        const utf8*       pType = typeInfo._name.c_str();
        // 파일에 없는 선택 칸은 멤버 초기값(스키마 기본값)이 그대로 남는다. 필수 칸은 초기값이 없으므로 아래에서 막는다.
        if ( bRead == false )
        {
            SW_LOG_ERROR_ID( "DefaultAssetTable.CouldNotRead", "%# could not be read or has mismatched fields: %#", pType, path );
            return false;
        }
        bool bComplete = true;
        for ( const PropertyInfo& prop : typeInfo.getProperties() )
        {
            if ( prop._metadata->hasFlag( PropertyMetadataFlag::Required ) == false )
                continue;
            const DataPath* pValue = prop.getValuePointer<DataPath>( pTable );
            if ( pValue == nullptr || pValue->isSet() == false )
            {
                SW_LOG_ERROR_ID( "DefaultAssetTable.RequiredFieldMissing", "%#: required field <%#> is missing", path, prop._name.c_str() );
                bComplete = false;
                continue;
            }
            if ( isMissingForHost( pValue->get() ) )
            {
                SW_LOG_ERROR_ID( "DefaultAssetTable.PointsWhichDoesNot", "%#: <%#> points to '%#', which does not exist", path, prop._name.c_str(), pValue->c_str() );
                bComplete = false;
            }
        }
        if ( bComplete )
            SW_LOG_INFO_ID( "DefaultAssetTable.Loaded", "%#: loaded from %#", pType, path );
        return bComplete;
    }
} // namespace sw
