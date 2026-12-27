#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCamp.h"

#include "Core/Math/DeterministicRandom32.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"

namespace sw
{
    void BeastHuntCamp::reset( const BeastHuntCatalog& catalog )
    {
        *this   = BeastHuntCamp{};
        _pantry = catalog.getStarterPantry();
    }

    int32 BeastHuntCamp::findSeasonIndex( const BeastHuntCatalog& catalog ) const
    {
        const int32 count = static_cast<int32>( catalog.getSeasons().size() );
        return count > 0 ? _huntCount % count : 0;
    }

    bool BeastHuntCamp::isMealReady( const BeastHuntMealDef& meal ) const
    {
        return meal._cost.isEmpty() || _cookedMeal == meal._id;
    }

    Duration BeastHuntCamp::findMealTime( const BeastHuntMealDef& meal ) const
    {
        return _cookedMeal == meal._id ? _cookedTime : Duration{};
    }

    bool BeastHuntCamp::cook( const BeastHuntMealDef& meal )
    {
        if ( meal._cost.isEmpty() )
            return false;
        for ( const ItemStack& stack : meal._cost.getItems() )
        {
            if ( _pantry.hasItem( stack._itemID, stack._count ) == false )
                return false;
        }
        for ( const ItemStack& stack : meal._cost.getItems() )
        {
            if ( _pantry.removeItem( stack._itemID, stack._count ) == false )
                return false;
        }
        _cookedMeal = meal._id;
        _cookedTime = meal._duration;
        return true;
    }

    void BeastHuntCamp::settleHunt( const BeastHuntCatalog& catalog, const LootCatalog& loot, const BeastHuntMealDef& meal, Duration mealTimeLeft,
                                    const vector<hashed_string>& listHaul, bool bWon, uint32 seed )
    {
        if ( bWon )
        {
            for ( const hashed_string& itemID : listHaul )
            {
                (void)_pantry.addItem( itemID, 1 );
            }
            const vector<BeastHuntSeasonDef>& listSeason = catalog.getSeasons();
            if ( listSeason.empty() == false )
            {
                const hashed_string&  table = listSeason[static_cast<size_t>( findSeasonIndex( catalog ) )]._gatherTable;
                DeterministicRandom32 random{ seed + static_cast<uint32>( _huntCount ) };
                ItemStackList         drops;
                if ( table.empty() == false && loot.roll( table, random, drops ) )
                {
                    for ( const ItemStack& stack : drops.getItems() )
                    {
                        (void)_pantry.addItem( stack._itemID, stack._count );
                    }
                }
            }
        }
        // 한 사냥짜리 식사는 여기서 다 먹었고, 시간제 식사는 남은 시간이 있으면 다음 사냥으로 넘어간다
        if ( _cookedMeal == meal._id )
        {
            _cookedTime = mealTimeLeft;
            if ( meal._duration == Duration{} || _cookedTime == Duration{} )
            {
                _cookedMeal = hashed_string{};
                _cookedTime = Duration{};
            }
        }
        ++_huntCount;
    }

    void BeastHuntCamp::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.value( _huntCount );
        io.value( _cookedMeal );
        io.value( _cookedTime );
        io.value( _pantry );
        io.end();
        (void)io.validate( _huntCount >= 0 && _cookedTime >= Duration{} );
    }
} // namespace sw
