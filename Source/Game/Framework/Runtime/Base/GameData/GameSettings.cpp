#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"

#include "Core/File/FileUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Platform/Input/Map/InputMapSourceList.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogRoot.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool GameSettings::loadFromAsset( const AssetID& assetID )
    {
        const string_view assetRelativePath = assetID.view();
        // 게임별 기본 경로를 엔진이 알 필요는 없다. 경로가 없으면 로드할 것도 없다.
        if ( assetRelativePath.empty() )
            return false;

        if ( AssetIO::hasAsset( assetID ) == false )
            return false;

        // 새 값에 읽어 옮긴다(GameDataXML) — 팩을 바꿔 다시 읽어도 앞 팩의 커스텀 프로퍼티가 남지 않는다.
        return GameDataXML::loadFromAsset( *this, &GameSettings::loadRoot, assetID, "GameSettings" );
    }

    bool GameSettings::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return GameDataXML::loadFromDetachedText( *this, &GameSettings::loadRoot, xmlText, sourceName, "GameSettings" );
    }

    bool GameSettings::loadRoot( const XMLCatalogRoot& root, ValidationContext& issues )
    {
        // 엔진 칸(`<Engine>`)은 `PackEngineSettings` 가, 입력 맵 묶음(`<inputMap>`)은 `InputMapSourceList` 이 같은 파일에서 읽는다(게임 시작 · 쿠킹 · 패널이 같은 길을 쓴다).
        using Element                          = XMLCatalogElement<GameSettings>;
        static constexpr Element kArrElement[] = {
            Element::of<&GameSettings::readRequiredData>( RequiredDataParams::kElementName ).uncounted(),
            Element::known( PackEngineSettings::kElementName ),
            Element::known( InputMapSourceList::kSettingsElement ),
        };
        const bool bPropertiesRead = root.overlayProperties( *this, issues );
        const bool bElementsRead   = XMLCatalogLoader::readInDocumentOrder( *this, root, issues, kArrElement ).isClean();
        if ( bPropertiesRead == false || bElementsRead == false )
            return false;
        // 손 읽기인 까닭: 묶음 줄의 꼴과 오류는 엔진의 `InputMapSourceList` 하나가 안다 — 표의 줄로 다시 적지 않고 연 루트를 넘겨, 게임 인스턴스가 파일을 묶음용으로 다시 열지 않게 한다.
        if ( InputMapSourceList::collectAssets( root.getRawNode(), issues.getSourceLabel(), _listInputMap ) == false )
            return false;

        SW_LOG_INFO_ID( "GameSettings.LoadedStart", "Loaded from %# (start=%#)", issues.getSourceLabel(), _startMap.c_str() );
        return true;
    }

    bool GameSettings::readRequiredData( const XMLNode& node, ValidationContext& issues )
    {
        const auto [line, bRead] = XMLFields::readProperties<RequiredDataParams>( node, issues );
        if ( bRead == false )
            return false;
        if ( line._type.empty() || line._pack.empty() )
        {
            issues.addError( "GameSettings.GameSettingsRequiredDataNeedsBoth", "<RequiredData> needs both kind and pack (type='%#' pack='%#')", line._type.c_str(), line._pack.c_str() );
            return false;
        }
        if ( _mapRequiredDataPack.emplace( line._type, line._pack ).second )
            return true;
        issues.addError( "GameSettings.GameSettingsRequiredDataTypeAppears", "<RequiredData type=\"%#\"> appears twice", line._type.c_str() );
        return false;
    }

    expected<void> GamePack::makeRequiredDataPath( string_view typeLabel, string& outPath ) const
    {
        return makeOwnedDataPath( {}, typeLabel, outPath );
    }

    expected<void> GamePack::makeOwnedDataPath( string_view owner, string_view typeLabel, string& outPath ) const
    {
        const auto itShared = _data._mapRequiredDataPack.find( typeLabel );
        if ( itShared == _data._mapRequiredDataPack.end() )
            return GamePackDataUtil::tryMakeOwnedTypePath( _packRoot.get(), owner, typeLabel, outPath );
        // 다른 팩의 데이터는 이 게임이 싣는 팩(게임 팩 + 의존을 따라 닿는 팩)에서만 읽는다(언리얼 플러그인 의존과 같은 자리).
        const expected<shared_ptr<const ContentPackList>> packs = ContentPackList::loadCached( _packRoot.get() );
        if ( packs.has_value() == false )
            return unexpected( packs.error() );
        if ( ( *packs )->contains( itShared->second ) == false )
        {
            Error error{ ErrorType::InvalidArgument, "<RequiredData pack> names a pack that is not in the game's pack list (game pack and its <Depends>) (pack, kind)", itShared->second };
            error.appendDetail( ", " ).appendDetail( typeLabel );
            return unexpected( error );
        }
        return GamePackDataUtil::tryMakeTypePath( itShared->second, typeLabel, outPath );
    }

    expected<void> GamePack::makeSettingsPath( string& outPath ) const
    {
        return GamePackDataUtil::tryMakeTypePath( _packRoot.get(), constant::path::kGameSettingsType, outPath );
    }

    bool GamePack::load()
    {
        string               path;
        const expected<void> found = makeSettingsPath( path );
        if ( found.has_value() == false )
        {
            SW_LOG_ERROR_ID( "GamePack.GameSettingsNotDeclared", "Game pack '%#' has no game settings: %#", _packRoot.c_str(), found.error() );
            return false;
        }
        return _data.loadFromAsset( AssetID{ path } );
    }
} // namespace sw
