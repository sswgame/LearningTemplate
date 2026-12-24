#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCamp.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/LootCatalog.h"

namespace sw
{
    namespace
    {
        struct BeastHuntCampInternal
        {
            static constexpr const utf8* kHuntKey       = "hunts";
            static constexpr const utf8* kMealKey       = "meal";
            static constexpr const utf8* kMealTimeKey   = "mealMs";
            static constexpr string_view kItemKeyPrefix = "item.";

            static void appendLine( string& text, string_view key, int32 value )
            {
                text += key;
                text += "=";
                StringUtil::appendNumber( text, value );
                text += "\n";
            }
        };
    } // namespace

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
                                    const vector<hashed_string>& haul, bool bWon, uint32 seed )
    {
        if ( bWon )
        {
            for ( const hashed_string& itemID : haul )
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

    string BeastHuntCamp::toText() const
    {
        using Internal = BeastHuntCampInternal;

        string text;
        Internal::appendLine( text, Internal::kHuntKey, _huntCount );
        if ( _cookedMeal.empty() == false )
        {
            text += Internal::kMealKey;
            text += "=";
            text += _cookedMeal.c_str();
            text += "\n";
            Internal::appendLine( text, Internal::kMealTimeKey, static_cast<int32>( _cookedTime.toMilliseconds() ) );
        }
        for ( const ItemStack& stack : _pantry.getItems() )
        {
            string key{ Internal::kItemKeyPrefix };
            key += stack._itemID.c_str();
            Internal::appendLine( text, key, stack._count );
        }
        return text;
    }

    bool BeastHuntCamp::fromText( string_view text )
    {
        using Internal = BeastHuntCampInternal;

        BeastHuntCamp restored;
        bool          bHuntCount = false;
        for ( const string_view line : StringUtil::split( text, "\n" ) )
        {
            if ( line.empty() )
                continue;
            string_view key;
            string_view value;
            if ( StringUtil::trySplitOnce( line, '=', key, value ) == false )
                return false;
            if ( key == Internal::kMealKey )
            {
                restored._cookedMeal = hashed_string( string( value ) );
                continue;
            }
            int32 number{ 0 };
            if ( StringUtil::parseInt( value, number ) == false || number < 0 )
                return false;
            const bool bItem = key.size() > Internal::kItemKeyPrefix.size() && key.substr( 0, Internal::kItemKeyPrefix.size() ) == Internal::kItemKeyPrefix;
            if ( key == Internal::kHuntKey )
            {
                restored._huntCount = number;
                bHuntCount          = true;
            }
            else if ( key == Internal::kMealTimeKey )
            {
                restored._cookedTime = Duration::fromMilliseconds( number );
            }
            else if ( bItem )
            {
                const hashed_string itemID( string( key.substr( Internal::kItemKeyPrefix.size() ) ) );
                if ( restored._pantry.addItem( itemID, number ) == false )
                    return false;
            }
            else
            {
                return false;
            }
        }
        if ( bHuntCount == false )
            return false;
        *this = std::move( restored );
        return true;
    }
} // namespace sw
