#include "pch.h"

#include "Engine/Platform/Input/Map/InputMapSourceList.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/IAssetTypeSource.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Platform/Input/Map/InputMap.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /**
     * @brief `*.gamesettings.xml` 의 묶음 줄(`<inputMap path="guid:…"/>`) 하나입니다.
     * @details 예전에는 요소 글(`<inputMap>경로</inputMap>`)을 손으로 읽어 경로 칸을 이름 손 표가 따로 적었다 — 리플렉션 칸이라 참조 검사 · 옮기기가 칸을 안다.
     */
    REFLECT()
    struct InputMapSourceLine
    {
        REFLECT_BODY();

        PROPERTY( Required )
        DataPath _path;
    };

    SW_DEFINE_REGISTRY( InputMapSourceRegistration::getEntries, RegistrationList<const InputMapSourceRegistration>, RegistrationOrder::Insertion )

    bool InputMapSourceList::isSettingsFile( string_view settingsAssetID )
    {
        // 게임 설정인지는 팩 매니페스트가 답한다(파일 이름 글자로 가르지 않는다).
        IAssetTypeSource::Declaration declaration;
        return engine::EngineScopeUtil::getSubsystem<IAssetTypeSource>().tryGetDeclaration( settingsAssetID, declaration ) && declaration._type == constant::path::kGameSettingsType;
    }

    bool InputMapSourceList::collectAssets( const AssetID& settingsAssetID, vector<AssetID>& outListAsset )
    {
        outListAsset.clear();
        // 루트가 틀린 설정은 오류다 — 빈 묶음으로 읽히면 입력 맵 없이 뜬다.
        const bool bLinesRead = DataDocumentUtil::loadAssetDocument( settingsAssetID, "GameSettings", [&outListAsset]( const XMLDocument&, const XMLNode& root, ValidationContext& context )
        { return readSettingsLines( root, context.getSourceLabel(), outListAsset ); } );
        if ( bLinesRead == false )
            return false;
        // 등록된 기능은 팩의 데이터를 읽는다. 어느 매니페스트에도 없는 설정(테스트 파일)은 물을 팩이 없다.
        IAssetTypeSource::Declaration declaration;
        if ( engine::EngineScopeUtil::getSubsystem<IAssetTypeSource>().tryGetDeclaration( settingsAssetID.view(), declaration ) == false )
            return true;
        return appendRegistered( declaration._packRoot, outListAsset );
    }

    bool InputMapSourceList::appendRegistered( string_view packRoot, vector<AssetID>& inoutListAsset )
    {
        for ( const InputMapSourceRegistration* pSource : InputMapSourceRegistration::getEntries().getItems() )
        {
            vector<AssetID> listAsset;
            if ( pSource->_pCollect( packRoot, listAsset ) == false )
            {
                SW_LOG_ERROR_ID( "InputMapSourceList.SourceFailed", "입력 맵 묶음: 팩 '%#' 에서 '%#' 의 입력 맵 목록을 읽지 못했습니다(까닭은 위에 있습니다)", packRoot, pSource->_pName );
                return false;
            }
            for ( const AssetID& asset : listAsset )
            {
                VectorUtil::addUnique( inoutListAsset, asset ); // 미니게임 여럿이 맵 하나를 함께 쓴다
            }
        }
        return true;
    }

    bool InputMapSourceList::readSettingsLines( const XMLNode& root, string_view sourceName, vector<AssetID>& outListAsset )
    {
        outListAsset.clear();
        // 적은 줄 차례다. 뒤 줄이 앞 줄의 액션을 덮을 수 있다. 첫 줄에 따로 뜻을 두지 않는다(맵 전체 값은 맵 파일의 칸이 아니다).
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
        const expected<string> found = ContentPackManifest::resolveType( packRoot, constant::path::kGameSettingsType, {} );
        if ( found.has_value() == false )
        {
            SW_LOG_ERROR_ID( "InputMapSourceList.SettingsNotDeclared", "Input map bundle: pack '%#' has no settings file in its manifest: %#", packRoot, found.error() );
            return false;
        }
        return validateSettings( AssetID{ *found } );
    }
} // namespace sw

#include "InputMapSourceList.cpp.gen.inl"
