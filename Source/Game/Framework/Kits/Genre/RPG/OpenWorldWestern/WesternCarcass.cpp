#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCarcass.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"

namespace sw
{
    namespace
    {
        constexpr float32 kPriceCentsPerDollar = 100.0f; ///< 값표의 달러를 센트로 적는다
    } // namespace

    int32 WesternCarcass::computePeltStars( const WesternCatalog& catalog, const ItemCatalog& items, const Kill& kill )
    {
        const WesternAnimalDef* pAnimal = catalog.findAnimal( kill._animalID );
        if ( pAnimal == nullptr )
            return 0;
        int32                            stars   = pAnimal->_quality;
        const WesternHuntWeaponFragment* pWeapon = items.findFragment<WesternHuntWeaponFragment>( kill._weaponID );
        if ( pWeapon != nullptr )
        {
            if ( pWeapon->_bRuinsPelt != SW_FALSE )
                return 0;
            if ( VectorUtil::contains( pWeapon->_listSize, pAnimal->_size ) == false )
                --stars;
        }
        const WesternHitZoneDef* pZone = catalog.findHitZone( kill._zoneID );
        if ( pZone != nullptr )
            stars -= pZone->_penalty;
        stars -= MathUtil::max( 0, kill._hitCount - 1 ) * catalog.getExtraHitPenalty();
        return MathUtil::clamp( stars, 0, pAnimal->_quality );
    }

    WesternCarcass WesternCarcass::makeCarcass( const WesternCatalog& catalog, const ItemCatalog& items, const Kill& kill )
    {
        WesternCarcass carcass;
        carcass._animalID = kill._animalID;
        carcass._stars    = computePeltStars( catalog, items, kill );
        return carcass;
    }

    void WesternCarcass::ageCarcass( WesternCarcass& inoutCarcass, float32 gameHours )
    {
        inoutCarcass._ageHours += MathUtil::max( 0.0f, gameHours );
    }

    int32 WesternCarcass::computeCarcassStars( const WesternCatalog& catalog, const WesternCarcass& carcass )
    {
        const WesternAnimalDef* pAnimal = catalog.findAnimal( carcass._animalID );
        if ( pAnimal == nullptr || carcass._ageHours >= pAnimal->_decayHours )
            return 0;
        const int32 spoiled = carcass._ageHours >= pAnimal->_decayHours * 0.5f ? 1 : 0;
        return MathUtil::max( 0, carcass._stars - spoiled );
    }

    bool WesternCarcass::isRotten( const WesternCatalog& catalog, const WesternCarcass& carcass )
    {
        const WesternAnimalDef* pAnimal = catalog.findAnimal( carcass._animalID );
        return pAnimal == nullptr || carcass._ageHours >= pAnimal->_decayHours;
    }

    bool WesternCarcass::skin( const WesternCatalog& catalog, WesternCarcass& inoutCarcass, const LootCatalog* pLoot, const GameplayContext* pContext, DeterministicRandom32& random,
                               WesternPelt& outPelt, ItemStackList& outItems )
    {
        if ( inoutCarcass._bSkinned != SW_FALSE || isRotten( catalog, inoutCarcass ) )
            return false;
        const WesternAnimalDef* pAnimal       = catalog.findAnimal( inoutCarcass._animalID );
        const bool              bHasLootTable = pAnimal != nullptr && pAnimal->_lootTable.empty() == false;
        if ( bHasLootTable && pLoot == nullptr )
        {
            SW_LOG_ERROR_ID( "WesternCarcass.LootCatalogMissing", "[Western] animal '%#' names loot table '%#' but no loot catalog was given - the carcass is not skinned", pAnimal->_id.c_str(), pAnimal->_lootTable.c_str() );
            return false;
        }
        outPelt._animalID      = inoutCarcass._animalID;
        outPelt._stars         = computeCarcassStars( catalog, inoutCarcass );
        inoutCarcass._bSkinned = SW_TRUE;
        if ( bHasLootTable )
            (void)pLoot->roll( pAnimal->_lootTable, pContext, random, outItems );
        return true;
    }

    int32 WesternCarcass::computePeltPrice( const WesternCatalog& catalog, const WesternPelt& pelt )
    {
        const WesternAnimalDef* pAnimal = catalog.findAnimal( pelt._animalID );
        if ( pAnimal == nullptr )
            return 0;
        return MathUtil::roundToInt<int32>( pAnimal->_peltPrice * catalog.getGradeScale( pelt._stars ) * kPriceCentsPerDollar );
    }

    int32 WesternCarcass::computeCarcassPrice( const WesternCatalog& catalog, const WesternCarcass& carcass )
    {
        const WesternAnimalDef* pAnimal = catalog.findAnimal( carcass._animalID );
        if ( pAnimal == nullptr || isRotten( catalog, carcass ) )
            return 0;
        // 사체 값에는 고기 값도 들어 있어서 등급이 0이어도 1성 값을 준다. 가죽을 벗긴 사체는 절반이다.
        const int32   stars = MathUtil::max( 1, computeCarcassStars( catalog, carcass ) );
        const float32 scale = carcass._bSkinned != SW_FALSE ? 0.5f : 1.0f;
        return MathUtil::roundToInt<int32>( pAnimal->_carcassPrice * catalog.getGradeScale( stars ) * scale * kPriceCentsPerDollar );
    }
} // namespace sw
