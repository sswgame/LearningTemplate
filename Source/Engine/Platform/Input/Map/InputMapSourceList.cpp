#include "pch.h"

#include "Engine/Platform/Input/Map/InputMapSourceList.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetReadOrigin.h"
#include "Engine/Data/Content/IAssetTypeSource.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Platform/Input/Map/InputMap.h"

namespace sw
{
    bool InputMapSourceList::isSettingsFile( string_view settingsAssetID )
    {
        // 게임 설정인지는 팩 매니페스트가 답한다(파일 이름 글자로 가르지 않는다).
        AssetTypeDeclaration declaration;
        return engine::getSubsystem<IAssetTypeSource>().tryGetDeclaration( settingsAssetID, declaration ) && declaration._kind == constant::path::kGameSettingsKind;
    }

    bool InputMapSourceList::collectAssets( const AssetID& settingsAssetID, vector<AssetID>& outListAsset )
    {
        outListAsset.clear();
        XMLDocument     doc;
        AssetReadOrigin origin;
        if ( doc.loadAsset( settingsAssetID, &origin ) == false )
        {
            SW_LOG_ERROR_ID( "InputMapSourceList.SettingsUnreadable", "Input map bundle: could not read %#", settingsAssetID.c_str() );
            return false;
        }
        return collectAssets( doc.getRoot( "GameSettings" ), origin.toString(), outListAsset );
    }

    bool InputMapSourceList::collectAssets( const XMLNode& root, string_view sourceName, vector<AssetID>& outListAsset )
    {
        outListAsset.clear();
        // 적은 줄 차례다. 게임 차이가 맨 뒤라 공통 액션을 덮을 수 있다. 첫 줄에 따로 뜻을 두지 않는다(맵 전체 값은 맵 파일의 칸이 아니다).
        for ( const XMLNode line : root.children( kSettingsElement ) )
        {
            auto [params, bParamsRead] = XMLFields::readPropertiesAndReport<InputMapSourceLine>( line, sourceName );
            if ( bParamsRead == false || params._path.isSet() == false )
            {
                SW_LOG_ERROR_ID( "InputMapSourceList.LineInvalid", "Input map bundle %#: an <%#> line needs path=\"<input map>\" and nothing else", sourceName, kSettingsElement );
                outListAsset.clear();
                return false;
            }
            outListAsset.push_back( AssetID{ params._path.get() } );
        }
        return true;
    }

    bool InputMapSourceList::loadFromSettings( InputMap& map, const AssetID& settingsAssetID )
    {
        vector<AssetID> listAsset;
        if ( collectAssets( settingsAssetID, listAsset ) == false )
            return false;
        return listAsset.empty() || map.loadSources( listAsset );
    }

    bool InputMapSourceList::validateSettings( const AssetID& settingsAssetID )
    {
        InputMap scratch; // 입력 장치에 붙이지 않는다 — 읽기와 겹침 검사만 한다
        return loadFromSettings( scratch, settingsAssetID );
    }

    bool InputMapSourceList::validatePack( string_view packRoot )
    {
        const expected<string> found = ContentPackManifest::resolveType( packRoot, constant::path::kGameSettingsKind, {} );
        if ( found.has_value() == false )
        {
            SW_LOG_ERROR_ID( "InputMapSourceList.SettingsNotDeclared", "Input map bundle: pack '%#' has no settings file in its manifest: %#", packRoot, found.error() );
            return false;
        }
        return validateSettings( AssetID{ *found } );
    }
} // namespace sw
