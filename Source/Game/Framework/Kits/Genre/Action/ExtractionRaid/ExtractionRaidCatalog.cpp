#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"

namespace sw
{
    namespace
    {
        /** @brief @p itemID 가 @p items 에 있으면 true 입니다. 없으면 그것을 적은 원소 @p pElement · @p ownerID 와 함께 오류를 남깁니다. */
        bool validateItem( const ItemCatalog& items, const utf8* pElement, const hashed_string& ownerID, const hashed_string& itemID )
        {
            if ( items.find( itemID ) != nullptr )
                return true;
            SW_LOG_ERROR_ID( "ExtractionRaidCatalog.UnknownItem", "ExtractionRaidCatalog: <%#> '%#' 가 가리키는 아이템 '%#' 이 아이템 카탈로그에 없습니다", pElement, ownerID.c_str(), itemID.c_str() );
            return false;
        }
    } // namespace

    ExtractionRaidCatalog::ExtractionRaidCatalog()
        : _rules{}
        , _base{}
        , _ammoCatalog{}
        , _armorCatalog{}
        , _healCatalog{}
        , _listSupply{}
        , _exitCatalog{}
        , _crateCatalog{}
        , _botCatalog{}
    {
    }

    string ExtractionRaidCatalog::makeStashFileName() const
    {
        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "raid.%#.stash", _rules._stash.c_str() );
        return builder.toString();
    }

    XMLElementReadResult ExtractionRaidCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다.
        using Element                          = XMLCatalogElement<ExtractionRaidCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&ExtractionRaidCatalog::_rules>( "Rules" ).uncounted().required(),
            Element::of<&ExtractionRaidCatalog::_base>( "Base" ).uncounted().required(),
            Element::of<&ExtractionRaidCatalog::_ammoCatalog>( "Ammo" ),
            Element::of<&ExtractionRaidCatalog::_armorCatalog>( "Armor" ),
            Element::of<&ExtractionRaidCatalog::_healCatalog>( "Heal" ),
            Element::of<&ExtractionRaidCatalog::_listSupply>( "Supply" ),
            Element::of<&ExtractionRaidCatalog::_exitCatalog>( "Exit" ),
            Element::of<&ExtractionRaidCatalog::_crateCatalog>( "Crate" ),
            Element::of<&ExtractionRaidCatalog::_botCatalog>( "Bot" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );

        bool bValid = true;
        if ( _ammoCatalog.isEmpty() || _exitCatalog.isEmpty() )
        {
            context.addError( "ExtractionRaidCatalog.Incomplete", "<Ammo> 와 <Exit> 가 하나 이상 있어야 합니다(쏠 탄이나 나갈 곳이 없는 판은 끝나지 않습니다)" );
            bValid = false;
        }
        // 진행 파일 이름에 stash 가 들어간다. 대문자 · 긴 이름은 저장할 때가 아니라 읽을 때 알린다.
        string slotName{ LocalPlatformServices::kCloudSlotPrefix };
        slotName.append( makeStashFileName() );
        if ( ILocalStore::isValidSlotName( slotName ) == false )
        {
            context.addError( "ExtractionRaidCatalog.StashNotFileName", "<Rules stash=\"%#\"> 는 진행 파일 이름이 되므로 소문자 · 숫자 · '_' · '-' 로 짧게 적습니다", _rules._stash.c_str() );
            bValid = false;
        }
        return bValid ? result : XMLElementReadResult::makeFailed();
    }

    bool ExtractionRaidCatalog::validateItems( const ItemCatalog& items ) const
    {
        bool bValid = true;
        for ( const ExtractionRaidAmmoDef& ammo : _ammoCatalog.getAll() )
        {
            bValid = validateItem( items, "Ammo", ammo._id, ammo._id ) && bValid;
        }
        for ( const ExtractionRaidArmorDef& armor : _armorCatalog.getAll() )
        {
            bValid = validateItem( items, "Armor", armor._id, armor._id ) && bValid;
        }
        for ( const ExtractionRaidHealDef& heal : _healCatalog.getAll() )
        {
            bValid = validateItem( items, "Heal", heal._id, heal._id ) && bValid;
        }
        for ( const ExtractionRaidSupplyDef& supply : _listSupply )
        {
            bValid = validateItem( items, "Supply", supply._item, supply._item ) && bValid;
        }
        for ( const ExtractionRaidCrateDef& crate : _crateCatalog.getAll() )
        {
            bValid = validateItem( items, "Crate", crate._id, crate._item ) && bValid;
        }
        for ( const ExtractionRaidBotDef& bot : _botCatalog.getAll() )
        {
            if ( bot._loot.empty() == false )
                bValid = validateItem( items, "Bot", bot._id, bot._loot ) && bValid;
        }
        return bValid;
    }

    /** @brief `ExtractionRaidCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( ExtractionRaidCatalog, ExtractionRaidCatalog, SW_KIT_API, ExtractionRaidCatalog::kAssetType.withLoader( AssetTypeLoader::of<ExtractionRaidCatalog>( MemoryTag::Game ) ) );
} // namespace sw
