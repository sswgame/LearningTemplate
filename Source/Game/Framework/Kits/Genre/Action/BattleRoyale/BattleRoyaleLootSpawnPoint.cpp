#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleLootSpawnPoint.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        constexpr int32 kLootSpotSalt = 0x4252; ///< 전리품 자리 굴림을 다른 굴림과 가르는 값('BR')
    } // namespace

    int32 BattleRoyaleGroundItem::placeMapLoot( const BattleRoyaleCatalog& catalog, const LootCatalog& lootCatalog, const vector<BattleRoyaleLootSpawnPoint>& spots, uint32 seed,
                                                vector<BattleRoyaleGroundItem>& outItems )
    {
        outItems.clear();
        for ( size_t spotIndex = 0; spotIndex < spots.size(); ++spotIndex )
        {
            const BattleRoyaleLootSpawnPoint&    spot = spots[spotIndex];
            const BattleRoyaleLootSpawnPointDef* pDef = catalog.findLootSpot( spot._type );
            if ( pDef == nullptr )
                continue;
            DeterministicRandom32 random{ RandomMix::hashCoord( static_cast<int32>( spotIndex ), kLootSpotSalt, seed ) };
            if ( random.nextChance( pDef->_chance ) == false )
                continue;
            const int32 rollCount = random.nextInt( pDef->_minRolls, pDef->_maxRolls );
            (void)rollTableAt( lootCatalog, pDef->_tableID.key(), spot._position, static_cast<int32>( spotIndex ), rollCount, random, outItems );
        }
        return static_cast<int32>( outItems.size() );
    }

    int32 BattleRoyaleGroundItem::rollTableAt( const LootCatalog& lootCatalog, const hashed_string& tableID, const float2& position, int32 spotIndex, int32 rollCount,
                                               DeterministicRandom32& random, vector<BattleRoyaleGroundItem>& outItems )
    {
        ItemStackList items;
        for ( int32 rollIndex = 0; rollIndex < rollCount; ++rollIndex )
        {
            (void)lootCatalog.roll( tableID, random, items );
        }
        vector<hashed_string> itemIDs;
        items.getItemIDs( itemIDs );
        VectorUtil::sort( itemIDs, HashedStringLexicalLess{} );
        for ( const hashed_string& itemID : itemIDs )
        {
            BattleRoyaleGroundItem item;
            item._position  = position;
            item._itemID    = itemID;
            item._count     = items.getItemCount( itemID );
            item._spotIndex = spotIndex;
            outItems.push_back( item );
        }
        return static_cast<int32>( itemIDs.size() );
    }
} // namespace sw
