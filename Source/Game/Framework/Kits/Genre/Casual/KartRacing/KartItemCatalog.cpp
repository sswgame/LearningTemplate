#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartItemCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemStackList.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    bool KartItemFragment::load( const XMLNode& node, ValidationContext& context )
    {
        auto [fragment, bFragmentRead] = XMLFields::readProperties<KartItemFragment>( node, context );
        if ( bFragmentRead == false )
            return false; // 오류는 readProperties 가 남겼고, 그 아이템만 빠진다
        *this = std::move( fragment );
        if ( isProjectile() && _projectileID.empty() )
        {
            context.addError( "KartItems.ItemNeedsProjectile", "<KartItem kind=\"%#\"> flies or is dropped and needs projectile=\"...\" (a ProjectileCatalog id) - the item is skipped", getEnumName( _kind ) );
            return false;
        }
        return true;
    }

    KartItemCatalog::KartItemCatalog()
        : _lootCatalog{}
        , _listRankTable{}
        , _listItemID{}
        , _referencePlaceCount{ 0 }
    {
    }

    expected<int32> KartItemCatalog::addRankTable( int32 fromPlace, int32 toPlace, const vector<LootEntry>& listEntry )
    {
        KartRankTable rank;
        rank._fromPlace = MathUtil::max( 1, MathUtil::min( fromPlace, toPlace ) );
        rank._toPlace   = MathUtil::max( rank._fromPlace, MathUtil::max( fromPlace, toPlace ) );
        StringBuilder<constant::buffer::kMax64> tableName;
        tableName.append( "kartRank" ).append( rank._fromPlace ).append( '_' ).append( rank._toPlace );
        rank._tableID = hashed_string( tableName.c_str() );

        LootTableDef table;
        table._id                   = rank._tableID;
        table._listEntry            = listEntry;
        const expected<int32> added = _lootCatalog.tryAdd( table );
        if ( added.has_value() == false )
            return added; // 같은 순위 구간을 두 번 적었다. 앞 표를 지킨다
        for ( const LootEntry& entry : listEntry )
        {
            if ( VectorUtil::contains( _listItemID, entry._itemID ) == false )
                _listItemID.push_back( entry._itemID );
        }
        _listRankTable.push_back( rank ); // 표 id 가 처음이라 같은 구간 줄이 아직 없다
        return added;
    }

    const KartRankTable* KartItemCatalog::findRankTable( int32 place, int32 racerCount ) const
    {
        if ( _listRankTable.empty() )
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
        for ( const KartRankTable& rank : _listRankTable )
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

    hashed_string KartItemCatalog::rollItem( int32 place, int32 racerCount, GameRandom& random ) const
    {
        const KartRankTable* pRank = findRankTable( place, racerCount );
        if ( pRank == nullptr )
            return {};
        ItemStackList items;
        if ( _lootCatalog.roll( pRank->_tableID, random, items ) == false || items.isEmpty() )
            return {};
        vector<hashed_string> listItem;
        items.getItemIDs( listItem );
        return listItem.front();
    }

    float32 KartItemCatalog::computeItemChance( int32 place, int32 racerCount, const hashed_string& itemID ) const
    {
        const KartRankTable* pRank = findRankTable( place, racerCount );
        return pRank != nullptr ? _lootCatalog.computeDropChance( pRank->_tableID, itemID ) : 0.0f;
    }

    XMLElementReadResult KartItemCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        auto [rootDef, bRootDefRead] = root.readProperties<KartItemsRootDef>( context );
        if ( bRootDefRead )
            _referencePlaceCount = rootDef._referencePlaceCount;
        using Element                          = XMLCatalogElement<KartItemCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&KartItemCatalog::loadRankTable>( "RankTable" ),
        };
        return XMLCatalogLoader::readInTableOrder( *this, root, context, kArrElement );
    }

    bool KartItemCatalog::loadRankTable( const XMLNode& node, ValidationContext& context )
    {
        auto [range, bValid] = XMLFields::readProperties<KartRankRangeDef>( node, context );
        vector<LootEntry> listEntry;
        for ( XMLNode entryNode = node.findChild( "Entry" ); entryNode; entryNode = entryNode.findNextSibling( "Entry" ) )
        {
            auto [entry, bEntryRead] = XMLFields::readProperties<WeightedItemRowDef>( entryNode, context );
            if ( bEntryRead == false )
            {
                bValid = false;
                continue;
            }
            LootEntry loot;
            loot._itemID = entry._itemID.key();
            loot._weight = entry._weight;
            listEntry.push_back( loot );
        }
        if ( listEntry.empty() )
        {
            context.addError( "KartItems.RankTableNeedsEntryChildren", "<RankTable from=\"%#\"> needs <Entry> children", range._fromPlace );
            bValid = false;
        }
        return bValid && GameDataXML::isAdded( addRankTable( range._fromPlace, range._toPlace, listEntry ), context );
    }
} // namespace sw

namespace sw
{
    SW_ITEM_FRAGMENT( KartItem, KartItemFragment );

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<KartItemCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( KartItemCatalog, KartItemCatalog, SW_KIT_API, KartItemCatalog::kAssetType.withLoader( AssetTypeLoader::of<KartItemCatalog>( MemoryTag::Game ) ) );
} // namespace sw
