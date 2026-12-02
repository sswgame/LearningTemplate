#include "pch.h"

#include "Engine/Input/Map/InputMapSourceList.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetReadOrigin.h"
#include "Engine/Foundation/EngineConstants.h"
#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Input/Map/InputMap.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

namespace sw
{
    InputMapExtensionRegistrySubsystem::InputMapExtensionRegistrySubsystem()
        : _registration{ "InputMapExtensionRegistrySubsystem", RegistrationOrder::ByOrderThenName, true }
    {
    }

    bool InputMapExtensionRegistrySubsystem::registerEntry( const InputMapExtension* pExtension )
    {
        return _registration.addLogged( pExtension, "Input map extension", pExtension != nullptr ? string_view{ pExtension->_pID } : string_view{} ) == RegistrationResult::Added;
    }

    void InputMapExtensionRegistrySubsystem::unregisterEntry( const InputMapExtension* pExtension )
    {
        (void)_registration.remove( pExtension ); // 없으면 뺄 것이 없다
    }

    void InputMapExtensionRegistrySubsystem::appendAssets( vector<AssetID>& inoutListAsset ) const
    {
        _registration.withLock( [&inoutListAsset]( const RegistrationList<const InputMapExtension>& list )
        {
            for ( const InputMapExtension* pExtension : list.getItems() )
            {
                inoutListAsset.push_back( AssetID{ string_view{ pExtension->_pAssetPath } } );
            }
        } );
    }

    SW_ENGINE_SUBSYSTEM_WITH_SLOT( InputMapExtensionRegistrySubsystem, GameVisible, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( InputMapExtensionRegistrySubsystem ) );
} // namespace sw

namespace sw
{
    bool InputMapSourceList::isSettingsFile( string_view settingsAssetID )
    {
        const string_view suffix = constant::path::kGameSettingsFile;
        return settingsAssetID.size() >= suffix.size() && settingsAssetID.substr( settingsAssetID.size() - suffix.size() ) == suffix;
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
        const string    sourceName = origin.toString();
        const XMLNode   root       = doc.getRoot( "GameSettings" );
        vector<AssetID> listListed;
        for ( XMLNode line = root.findChild( kSettingsElement ); line.isValid(); line = line.findNextSibling( kSettingsElement ) )
        {
            auto [params, bParamsRead] = XMLFields::readPropertiesAndReport<InputMapSourceLine>( line, sourceName );
            if ( bParamsRead == false || params._path.isSet() == false )
            {
                SW_LOG_ERROR_ID( "InputMapSourceList.LineInvalid", "Input map bundle %#: an <%#> line needs path=\"<input map>\" and nothing else", sourceName, kSettingsElement );
                return false;
            }
            listListed.push_back( AssetID{ params._path.get() } );
        }

        vector<AssetID> listKit;
        engine::getSubsystem<InputMapExtensionRegistrySubsystem>().appendAssets( listKit );
        if ( listListed.empty() )
        {
            if ( listKit.empty() )
                return true;
            SW_LOG_ERROR_ID( "InputMapSourceList.KitWithoutBase", "Input map bundle %#: a loaded kit declares %# but the game lists no <%#> base map", sourceName, listKit.front().c_str(), kSettingsElement );
            return false;
        }
        // 기본 맵 → 키트 → 나머지 줄. 게임 차이가 맨 뒤라 키트의 액션도 덮을 수 있다.
        outListAsset.push_back( listListed.front() );
        outListAsset.insert( outListAsset.end(), listKit.begin(), listKit.end() );
        outListAsset.insert( outListAsset.end(), listListed.begin() + 1, listListed.end() );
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
        return validateSettings( AssetID{ AssetPaths::makeAssetID( packRoot, constant::path::kGameSettingsFile ) } );
    }
} // namespace sw
