#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/CharacterEditorPackData.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistrar.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogRoot.h"

namespace sw::editor
{
    namespace
    {
        struct CharacterEditorPackDataInternal
        {
            static constexpr const utf8* kRootName = "CharacterEditor";
        };
    } // namespace

    /** @brief 캐릭터 편집 데이터의 종류입니다(게임 팩의 `data/charactereditor.xml` — 스키마 테스트가 같은 로더로 읽는다). */
    SW_ASSET_TYPE( CharacterEditorPackData, AssetTypeDef::makePackData( CharacterEditorPackData::kDataKind, AssetTypeLoader::of<CharacterEditorPackData>() ) );
} // namespace sw::editor

namespace sw::editor
{
    bool CharacterEditorPackData::loadFromAsset( const AssetID& assetID )
    {
        return GameDataXML::loadFromAsset( *this, &CharacterEditorPackData::loadRoot, assetID, CharacterEditorPackDataInternal::kRootName );
    }

    bool CharacterEditorPackData::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return GameDataXML::loadFromDetachedText( *this, &CharacterEditorPackData::loadRoot, xmlText, sourceName, CharacterEditorPackDataInternal::kRootName );
    }

    bool CharacterEditorPackData::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Internal = CharacterEditorPackDataInternal;
        bool bOk       = true;
        bOk            = root.overlayProperties( *this, context ) && bOk;
        if ( root.getRawNode().findChild().isValid() ) // 손 읽기: 자식이 하나라도 있으면 틀린 파일이다(읽을 원소 표가 없다)
        {
            context.addError( "CharacterEditorPackData.TakesAttributesOnly", "<%#> takes attributes only", Internal::kRootName );
            bOk = false;
        }
        return bOk;
    }
} // namespace sw::editor
