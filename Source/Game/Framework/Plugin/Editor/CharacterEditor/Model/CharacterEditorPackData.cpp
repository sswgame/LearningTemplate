#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/CharacterEditorPackData.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogRoot.h"

namespace sw::editor
{
    namespace
    {
        constexpr const utf8* kCharacterEditorPackDataRootName = "CharacterEditor";
    } // namespace

    /** @brief 캐릭터 편집 데이터의 종류입니다(게임 팩의 `*.charactereditor.xml` — 스키마 테스트가 같은 로더로 읽는다). */
    SW_ASSET_TYPE( CharacterEditorPackData, AssetTypeDesc::makePackData( CharacterEditorPackData::kDataType, AssetTypeLoader::of<CharacterEditorPackData>() ) );

    bool CharacterEditorPackData::loadFromAsset( const AssetID& assetID )
    {
        return GameDataXML::loadFromAsset( *this, &CharacterEditorPackData::loadRoot, assetID, kCharacterEditorPackDataRootName );
    }

    bool CharacterEditorPackData::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        bool bOk = true;
        bOk      = root.overlayProperties( *this, context ) && bOk;
        if ( root.getRawNode().findChild().isValid() ) // 손 읽기: 자식이 하나라도 있으면 틀린 파일이다(읽을 원소 표가 없다)
        {
            context.addError( "CharacterEditorPackData.TakesAttributesOnly", "<%#> takes attributes only", kCharacterEditorPackDataRootName );
            bOk = false;
        }
        return bOk;
    }
} // namespace sw::editor
