#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyItemSpawner.h"

#include "Core/Base/expected.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/LootCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    PartyItemSpawner::PartyItemSpawner()
        : _table{}
        , _settings{}
    {
        applySettings( _settings ); // 읽지 않은 카탈로그도 간격 방식 표다(빈 표라 아무것도 나오지 않는다)
    }

    void PartyItemSpawner::applySettings( const PartyItemSpawnRules& settings )
    {
        _settings = settings;
        _table.setIntervalPacing( _settings._minInterval, _settings._maxInterval );
        _table.setMaxAlive( _settings._maxActive );
    }

    XMLElementReadResult PartyItemSpawner::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 루트 속성은 `PartyItemSpawnRules` 스키마다(기본값 = 초기값, 범위 = PROPERTY). 놓을 원판은 무대가 정한다.
        // 틀리면 파일을 읽지 않는다 — 규칙은 기본값인 채 아이템만 읽혀 성공으로 보이지 않게 한다.
        auto [settings, bSettingsRead] = root.readProperties<PartyItemSpawnRules>( context );
        if ( bSettingsRead == false )
            return XMLElementReadResult::makeFailed();
        applySettings( settings );
        using Element                          = XMLCatalogElement<PartyItemSpawner>;
        static constexpr Element kArrElement[] = {
            Element::of<&PartyItemSpawner::loadSpawn>( "Spawn" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool PartyItemSpawner::loadSpawn( const XMLNode& node, ValidationContext& context )
    {
        auto [spawn, bSpawnRead] = XMLFields::readProperties<WeightedItemRowDef>( node, context );
        if ( bSpawnRead == false )
            return false; // 오류는 readProperties 가 남겼고, 그 줄만 빠진다
        if ( hasItem( spawn._itemID.key() ) )
        {
            context.addError( "PartyItemSpawner.DuplicateSpawn", "<Spawn item=\"%#\"> is written twice - the later line is skipped", spawn._itemID.c_str() );
            return false;
        }
        SpawnEntryDef entry;
        entry._id     = spawn._itemID.key();
        entry._weight = spawn._weight;
        return GameDataXML::isAdded( _table.addEntry( entry ), context );
    }
} // namespace sw

namespace sw
{
    SW_ITEM_FRAGMENT( PartyItem, PartyItemFragment );

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<PartyItemSpawner>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( PartyItemSpawner, PartyItemSpawner, SW_KIT_API, PartyItemSpawner::kAssetType.withLoader( AssetTypeLoader::of<PartyItemSpawner>( MemoryTag::Game ) ) );
} // namespace sw
