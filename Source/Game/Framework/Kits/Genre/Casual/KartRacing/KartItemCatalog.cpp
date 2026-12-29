#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartItemCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    bool KartItemFragment::load( const XMLNode& node, ValidationContext& context )
    {
        auto [fragment, bFragmentRead] = XMLFields::readProperties<KartItemFragment>( node, context );
        if ( bFragmentRead == false )
            return false; // 오류는 readProperties 가 남겼고, 그 아이템만 빠진다
        *this = fragment;
        if ( isProjectile() && _projectileID.empty() )
        {
            context.addError( "KartItems.ItemNeedsProjectile", "<KartItem type=\"%#\"> flies or is dropped and needs projectile=\"...\" (a ProjectileCatalog id) - the item is skipped", EnumNameCache::getEnumName( _type ) );
            return false;
        }
        return true;
    }

    KartItemCatalog::KartItemCatalog()
        : _lootCatalog{}
        , _rankTables{}
        , _itemIDs{}
        , _referencePlaceCount{ 0 }
    {
    }

    expected<int32> KartItemCatalog::addRankTable( int32 fromPlace, int32 toPlace, const vector<LootEntry>& entries )
    {
        KartRankTable rank;
        rank._fromPlace = MathUtil::max( 1, MathUtil::min( fromPlace, toPlace ) );
        rank._toPlace   = MathUtil::max( rank._fromPlace, MathUtil::max( fromPlace, toPlace ) );
        StringBuilder<constant::buffer::kMax64> tableName;
        tableName.append( "kartRank" ).append( rank._fromPlace ).append( '_' ).append( rank._toPlace );
        rank._tableID = hashed_string( tableName.c_str() );

        LootTableDef table;
        table._id                   = rank._tableID;
        table._entries              = entries;
        const expected<int32> added = _lootCatalog.tryAdd( table );
        if ( added.has_value() == false )
            return added; // 같은 순위 구간을 두 번 적었다. 앞 표를 지킨다
        for ( const LootEntry& entry : entries )
        {
            VectorUtil::addUnique( _itemIDs, entry._itemID );
        }
        _rankTables.push_back( rank ); // 표 id 가 처음이라 같은 구간 줄이 아직 없다
        return added;
    }

    const KartRankTable* KartItemCatalog::findRankTable( int32 place, int32 racerCount ) const
    {
        if ( _rankTables.empty() )
            return nullptr;
        int32      tablePlace               = place;
        const bool bShouldScaleByRacerCount = _referencePlaceCount > 1 && racerCount > 1 && racerCount != _referencePlaceCount;
        if ( bShouldScaleByRacerCount )
        {
            // 인원을 테이블의 기준 인원으로 늘린다(꼴찌는 항상 꼴찌 테이블을 쓴다).
            const float32 ratio = static_cast<float32>( place - 1 ) / static_cast<float32>( racerCount - 1 );
            tablePlace          = 1 + MathUtil::roundToInt<int32>( ratio * static_cast<float32>( _referencePlaceCount - 1 ) );
        }
        const KartRankTable* pNearest    = nullptr;
        int32                nearestDiff = MathUtil::kMaxInt32;
        for ( const KartRankTable& rank : _rankTables )
        {
            if ( rank._fromPlace <= tablePlace && tablePlace <= rank._toPlace )
                return &rank;
            const int32 diff = tablePlace < rank._fromPlace ? rank._fromPlace - tablePlace : tablePlace - rank._toPlace;
            if ( diff < nearestDiff )
            {
                nearestDiff = diff;
                pNearest    = &rank;
            }
        }
        return pNearest;
    }

    hashed_string KartItemCatalog::rollItem( int32 place, int32 racerCount, DeterministicRandom32& random ) const
    {
        const KartRankTable* pRank = findRankTable( place, racerCount );
        if ( pRank == nullptr )
            return {};
        ItemStackList items;
        if ( _lootCatalog.roll( pRank->_tableID, random, items ) == false || items.isEmpty() )
            return {};
        vector<hashed_string> itemList;
        items.getItemIDs( itemList );
        return itemList.front();
    }

    float32 KartItemCatalog::computeItemChance( int32 place, int32 racerCount, const hashed_string& itemID ) const
    {
        const KartRankTable* pRank = findRankTable( place, racerCount );
        return pRank != nullptr ? computeTableChance( *pRank, itemID ) : 0.0f;
    }

    float32 KartItemCatalog::computeTableChance( const KartRankTable& rank, const hashed_string& itemID ) const
    {
        return _lootCatalog.computeDropChance( rank._tableID, itemID );
    }

    XMLElementReadResult KartItemCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        auto [rootDef, bRootDefRead] = root.readProperties<KartItemsRootDef>( context );
        if ( bRootDefRead )
            _referencePlaceCount = rootDef._referencePlaceCount;
        using Element                        = XMLCatalogElement<KartItemCatalog>;
        static constexpr Element kElements[] = {
            Element::of<&KartItemCatalog::loadRankTable>( "RankTable" ),
        };
        return XMLCatalogLoader::readInTableOrder( *this, root, context, kElements );
    }

    bool KartItemCatalog::loadRankTable( const XMLNode& node, ValidationContext& context )
    {
        auto [range, bValid] = XMLFields::readProperties<KartRankRangeDef>( node, context );
        vector<LootEntry> entries;
        for ( const XMLNode entryNode : node.children( "Entry" ) )
        {
            auto [entry, bEntryRead] = XMLFields::readProperties<WeightedItemParams>( entryNode, context );
            if ( bEntryRead == false )
            {
                bValid = false;
                continue;
            }
            LootEntry loot;
            loot._itemID = entry._itemID.key();
            loot._weight = entry._weight;
            entries.push_back( loot );
        }
        if ( entries.empty() )
        {
            context.addError( "KartItems.RankTableNeedsEntryChildren", "<RankTable from=\"%#\"> needs <Entry> children", range._fromPlace );
            bValid = false;
        }
        return bValid && GameDataXML::validateAdded( addRankTable( range._fromPlace, range._toPlace, entries ), context );
    }

    SW_GAME_ITEM_FRAGMENT( KartItem, KartItemFragment );

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<KartItemCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( KartItemCatalog, KartItemCatalog, SW_KIT_API, KartItemCatalog::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<KartItemCatalog>( MemoryTag::Game ) ) );
} // namespace sw
