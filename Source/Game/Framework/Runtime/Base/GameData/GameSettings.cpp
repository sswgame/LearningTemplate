#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Config/PackEngineSettings.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Input/Map/InputMapSourceList.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogRoot.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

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

    namespace
    {
        /** @brief 칸 @p prop 의 XML 자식 요소 이름입니다 — 필드 이름에서 앞의 `_` 를 뗀 것(`_startMap` → `startMap`). */
        string_view makeElementName( const PropertyInfo& prop )
        {
            string_view name = prop._name.view();
            if ( name.empty() == false && name.front() == '_' )
                name.remove_prefix( 1 );
            return name;
        }
    } // namespace

    bool GameSettings::loadRoot( const XMLCatalogRoot& root, ValidationContext& issues )
    {
        // 칸 이름의 원본은 리플렉션 칸 표 하나다. 경로 칸은 `DataPath` 처리기만 값을 넣을 수 있어 이 텍스트 읽기를 거친다.
        // 손 읽기: 원소 이름이 리플렉션 칸 표에서 나오고 다른 읽는 쪽(엔진 설정 · 입력 맵)의 원소를 건너뛴다 — 고정 원소 표로 적을 수 없다.
        const XMLNode&              rootNode     = root.getRawNode();
        const SerializeContext&     context      = SerializeContext::getDefault( SerializePurpose::Authoring );
        const auto&                 listProperty = StaticType()->getPropertiesWithBase();
        vector<const PropertyInfo*> listWritten; // 같은 칸을 두 번 적으면 뒤의 것이 앞의 것을 말없이 덮는다(목록 칸은 앞 목록을 비운다) — 겹침은 오류다
        bool                        bOk = true;
        for ( XMLNode child = rootNode.findChild(); child.isValid() == true; child = child.findNextSibling() )
        {
            const utf8* pName = child.getName();
            if ( StringUtil::isNullOrEmpty( pName ) )
                continue;

            // 엔진 칸(창 제목 · 스키마 · UI 규칙) — 엔진의 `PackEngineSettings` 가 같은 파일에서 읽는다. 이 구조체는 읽지 않는다.
            if ( XMLNode::isSameName( pName, PackEngineSettings::kElementName ) )
                continue;
            // 입력 맵 묶음 — 엔진의 `InputMapSourceList` 이 같은 파일에서 읽는다. 게임 시작 · 쿠킹 · 패널이 같은 길을 쓴다.
            if ( XMLNode::isSameName( pName, InputMapSourceList::kSettingsElement ) )
                continue;
            // 팩 밖에서 읽는 필수 데이터 — 종류 하나에 팩 하나다. 자리는 읽는 쪽(`GameInstance::makeRequiredDataPath`)이 등록 줄의 규칙으로 만든다.
            if ( XMLNode::isSameName( pName, "RequiredData" ) )
            {
                auto [line, bRead]  = XMLFields::readProperties<RequiredDataParams>( child, issues ); // 두 칸 모두 필수
                const bool bBothSet = line._kind.empty() == false && line._pack.empty() == false;
                if ( bRead == false || bBothSet == false )
                {
                    issues.addError( "GameSettings.GameSettingsRequiredDataNeedsBoth", "<RequiredData> needs both kind and pack (kind='%#' pack='%#')", line._kind.c_str(), line._pack.c_str() );
                    bOk = false;
                }
                else if ( _mapRequiredDataPack.emplace( line._kind, line._pack ).second == false )
                {
                    issues.addError( "GameSettings.GameSettingsRequiredDataKindAppears", "<RequiredData kind=\"%#\"> appears twice", line._kind.c_str() );
                    bOk = false;
                }
                continue;
            }

            const PropertyInfo* pFound = nullptr;
            for ( const PropertyInfo& prop : listProperty )
            {
                if ( makeElementName( prop ) == string_view( pName ) )
                    pFound = &prop;
            }
            if ( pFound == nullptr )
            {
                issues.addError( "GameSettings.GameSettingsUnknownElementGame", "unknown element <%#> - game data goes in the game's own catalogs (there is no free-form key-value section)", pName );
                bOk = false;
                continue;
            }
            if ( VectorUtil::addUnique( listWritten, pFound ) == false )
            {
                issues.addError( "GameSettings.GameSettingsElementRepeated", "<%#> appears twice - write each field once", pName );
                bOk = false;
                continue;
            }
            // 목록 칸은 리플렉션 XML 의 목록 모양(`<칸><item>값</item>…</칸>`)이다 — 값마다 원소 하나를 더해 그 형식의 글 읽기로 채운다.
            if ( pFound->_bIsContainer == SW_TRUE )
            {
                const ISequenceContainerWrapper* const pSequence = pFound->_containerWrapper != nullptr ? pFound->_containerWrapper->asSequence() : nullptr;
                void* const                            pList     = pFound->getRawPointer( this );
                if ( pSequence == nullptr || pList == nullptr )
                {
                    issues.addError( "GameSettings.GameSettingsListNotSequence", "<%#> is a container that is not a list - only list fields can be written in gamesettings", pName );
                    bOk = false;
                    continue;
                }
                pSequence->clear( pList );
                for ( XMLNode item = child.findChild( "item" ); item.isValid(); item = item.findNextSibling( "item" ) )
                {
                    const utf8* const pItemText = item.getText() != nullptr ? item.getText() : "";
                    pSequence->addElementDefault( pList );
                    void* const pElement = pSequence->getElement( pList, pSequence->getSize( pList ) - 1 );
                    if ( ValueSerializer::parseTextValue( MutableValueAddress{ pElement }, pFound->_elementTypeName, pItemText, context ) == false )
                    {
                        issues.addError( "GameSettings.GameSettingsCannotRead", "<%#><item>%#</item></%#> cannot be read as %#", pName, pItemText, pName, pFound->_elementTypeName.c_str() );
                        bOk = false;
                    }
                }
                continue;
            }
            const utf8* const pText = child.getText() != nullptr ? child.getText() : "";
            if ( PropertySerializer::applyPropertyText( *pFound, MutableObjectAddress{ this }, pText, context ) == false )
            {
                issues.addError( "GameSettings.GameSettingsCannotRead", "<%#>%#</%#> cannot be read as %#", pName, pText, pName, pFound->_typeName.c_str() );
                bOk = false;
            }
        }

        // 필수 칸은 적혀 있어야 하고, 이름 · 경로 형식은 빈 글도 빠진 것이다 — 판정은 직렬화기 · XMLFields 와 한 함수다(`PropertyConstraints::isRequiredValueMissing`).
        for ( const PropertyInfo& prop : listProperty )
        {
            const string      elementName{ makeElementName( prop ) };
            const XMLNode     element = rootNode.findChild( elementName.c_str() );
            const string_view text    = element.isValid() && element.getText() != nullptr ? string_view( element.getText() ) : string_view{};
            if ( PropertyConstraints::isRequiredValueMissing( prop, element.isValid(), element.isValid() ? &text : nullptr, RequiredScope::Root ) == false )
                continue;
            issues.addError( "GameSettings.GameSettingsRequiredProperty", "<%#> is required (PROPERTY( Required ) - the initial value is not a default)", elementName.c_str() );
            bOk = false;
        }
        if ( bOk == false )
            return false;

        SW_LOG_INFO_ID( "GameSettings.LoadedStart", "Loaded from %# (start=%#)", issues.getSourceLabel(), _startMap.c_str() );
        return true;
    }

    expected<void> GamePack::makeRequiredDataPath( string_view kindLabel, string& outPath ) const
    {
        return makeOwnedDataPath( {}, kindLabel, outPath );
    }

    expected<void> GamePack::makeOwnedDataPath( string_view owner, string_view kindLabel, string& outPath ) const
    {
        const auto itShared = _data._mapRequiredDataPack.find( string( kindLabel ) );
        if ( itShared == _data._mapRequiredDataPack.end() )
            return GamePackDataUtil::tryMakeOwnedKindPath( _packRoot.get(), owner, kindLabel, outPath );
        // 다른 팩의 데이터는 이 게임이 싣는 팩(게임 팩 + 의존을 따라 닿는 팩)에서만 읽는다(언리얼 플러그인 의존과 같은 자리).
        const expected<shared_ptr<const ContentPackList>> packs = ContentPackList::loadCached( _packRoot.get() );
        if ( packs.has_value() == false )
            return unexpected( packs.error() );
        if ( ( *packs )->contains( itShared->second ) == false )
        {
            Error error{ ErrorKind::InvalidArgument, "<RequiredData pack> names a pack that is not in the game's pack list (game pack and its <Depends>) (pack, kind)", itShared->second };
            error.appendDetail( ", " ).appendDetail( kindLabel );
            return unexpected( error );
        }
        return GamePackDataUtil::tryMakeKindPath( itShared->second, kindLabel, outPath );
    }

    expected<void> GamePack::makeSettingsPath( string& outPath ) const
    {
        return GamePackDataUtil::tryMakeKindPath( _packRoot.get(), constant::path::kGameSettingsKind, outPath );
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
