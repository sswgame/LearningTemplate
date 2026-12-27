#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/FarmLifeState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/FarmLifeCatalog.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"

namespace sw
{
    namespace
    {
        struct FarmLifeStateInternal
        {
            static constexpr uint32   kForageSalt   = 0x1000u;
            static constexpr uint32   kFishSalt     = 0x2000u;
            static constexpr uint32   kOreSalt      = 0x3000u;
            static constexpr uint32   kLadderSalt   = 0x4000u;
            static constexpr Duration kMinBiteDelay = Duration::fromSeconds( 1.0 );
            static constexpr Duration kMaxBiteDelay = Duration::fromSeconds( 3.0 );

            static DeterministicRandom32 makeRandom( uint32 seed, uint32 salt, uint32 first, uint32 second )
            {
                return DeterministicRandom32{ DeterministicRandom32::deriveSeed( DeterministicRandom32::deriveSeed( seed, salt + first ), second ) };
            }

            static bool matchesSeason( const hashed_string& wanted, const hashed_string& season ) { return wanted.empty() || wanted == season; }

            /** @brief 무게로 하나를 고릅니다. */
            template <typename TDef>
            static optional<hashed_string> pickItem( const vector<const TDef*>& listCandidate, DeterministicRandom32& random )
            {
                const optional<int32> index = random.pickWeightedIndex( listCandidate, []( const TDef* pDef )
                { return pDef->_weight; } );
                if ( index.has_value() == false )
                    return nullopt;
                return listCandidate[static_cast<size_t>( *index )]->_item.key();
            }
        };
    } // namespace

    optional<hashed_string> FarmLifeState::peekForage( const FarmLifeCatalog& catalog, const hashed_string& spot, int32 day, const hashed_string& season, uint32 seed ) const
    {
        const FarmInteractionPointDay* pSpot = VectorUtil::findBy<&FarmInteractionPointDay::_spot>( _listForaged, spot );
        if ( pSpot != nullptr && pSpot->_day == day )
            return nullopt;
        vector<const FarmForageDef*> listCandidate;
        for ( const FarmForageDef& forage : catalog.getForages() )
        {
            if ( FarmLifeStateInternal::matchesSeason( forage._season, season ) )
                listCandidate.push_back( &forage );
        }
        DeterministicRandom32 random = FarmLifeStateInternal::makeRandom( seed, FarmLifeStateInternal::kForageSalt, static_cast<uint32>( spot.getHash() ), static_cast<uint32>( day ) );
        return FarmLifeStateInternal::pickItem( listCandidate, random );
    }

    void FarmLifeState::markForaged( const hashed_string& spot, int32 day )
    {
        FarmInteractionPointDay* pSpot = VectorUtil::findBy<&FarmInteractionPointDay::_spot>( _listForaged, spot );
        if ( pSpot != nullptr )
            pSpot->_day = day;
        else
            _listForaged.push_back( FarmInteractionPointDay{ spot, day } );
        ++_foragedCount;
    }

    bool FarmLifeState::castLine( const FarmLifeCatalog& catalog, const hashed_string& season, int32 hour, bool bRain, uint32 seed )
    {
        vector<const FarmFishDef*> listCandidate;
        for ( const FarmFishDef& fish : catalog.getFishes() )
        {
            const bool bHour    = fish._fromHour <= hour && hour < fish._toHour;
            const bool bWeather = fish._bRainOnly == false || bRain;
            const bool bNow     = bHour && bWeather;
            if ( bNow && FarmLifeStateInternal::matchesSeason( fish._season, season ) )
                listCandidate.push_back( &fish );
        }
        ++_castCount;
        DeterministicRandom32         random = FarmLifeStateInternal::makeRandom( seed, FarmLifeStateInternal::kFishSalt, static_cast<uint32>( _castCount ), static_cast<uint32>( hour ) );
        const optional<hashed_string> fish   = FarmLifeStateInternal::pickItem( listCandidate, random );
        if ( fish.has_value() == false )
            return false;
        _fish = *fish;
        _fishLine.start( Duration::fromSeconds( random.nextRange( FarmLifeStateInternal::kMinBiteDelay.toSecondsFloat32(), FarmLifeStateInternal::kMaxBiteDelay.toSecondsFloat32() ) ) );
        return true;
    }

    void FarmLifeState::updateFishing( float32 deltaTime )
    {
        _fishLine.update( GameSeconds{ deltaTime }, kBiteWindow );
        if ( _fishLine.isActive() == false )
            _fish = hashed_string{};
    }

    optional<hashed_string> FarmLifeState::reelIn( Inventory& bag, int32 count )
    {
        const hashed_string fish = _fish;
        if ( _fishLine.isOpen() && bag.hasRoomFor( fish, count ) == false )
            return nullopt;
        const bool bCaught = _fishLine.press();
        _fish              = hashed_string{};
        if ( bCaught == false )
            return nullopt;
        (void)bag.addItem( fish, count ); // 위에서 자리를 봤다
        ++_fishCaught;
        return fish;
    }

    void FarmLifeState::cancelFishing()
    {
        _fishLine.cancel();
        _fish = hashed_string{};
    }

    void FarmLifeState::enterMine( const FarmMineDef& mine )
    {
        _mineFloor    = MathUtil::max( 1, _mineDeepest / mine._elevatorEvery * mine._elevatorEvery );
        _mineDeepest  = MathUtil::max( _mineDeepest, _mineFloor );
        _rocksBroken  = 0;
        _bLadderFound = false;
    }

    bool FarmLifeState::descend( const FarmMineDef& mine )
    {
        const bool bCanDescend = _mineFloor > 0 && _bLadderFound && _mineFloor < mine._floors;
        if ( bCanDescend == false )
            return false;
        ++_mineFloor;
        _mineDeepest  = MathUtil::max( _mineDeepest, _mineFloor );
        _rocksBroken  = 0;
        _bLadderFound = false;
        return true;
    }

    optional<hashed_string> FarmLifeState::peekOre( const FarmLifeCatalog& catalog, int32 day, uint32 seed ) const
    {
        if ( _mineFloor <= 0 || _rocksBroken >= catalog.getMine()._rocksPerFloor )
            return nullopt;
        vector<const FarmOreDef*> listCandidate;
        for ( const FarmOreDef& ore : catalog.getOres() )
        {
            if ( ore._minFloor <= _mineFloor )
                listCandidate.push_back( &ore );
        }
        DeterministicRandom32 random = FarmLifeStateInternal::makeRandom( seed, FarmLifeStateInternal::kOreSalt + static_cast<uint32>( day ), static_cast<uint32>( _mineFloor ),
                                                                          static_cast<uint32>( _rocksBroken ) );
        return FarmLifeStateInternal::pickItem( listCandidate, random ).value_or( hashed_string{} );
    }

    optional<FarmRockHit> FarmLifeState::hitRock( const FarmLifeCatalog& catalog, int32 day, uint32 seed )
    {
        const optional<hashed_string> ore = peekOre( catalog, day, seed );
        if ( ore.has_value() == false )
            return nullopt;
        DeterministicRandom32 ladder     = FarmLifeStateInternal::makeRandom( seed, FarmLifeStateInternal::kLadderSalt, static_cast<uint32>( day ), static_cast<uint32>( _mineFloor ) );
        const int32           ladderRock = ladder.nextInt( 0, catalog.getMine()._rocksPerFloor - 1 );
        FarmRockHit           hit;
        hit._ore = *ore;
        if ( _rocksBroken == ladderRock )
        {
            _bLadderFound     = true;
            hit._bLadderFound = true;
        }
        ++_rocksBroken;
        return hit;
    }

    const FarmMachineSlot* FarmLifeState::findMachine( const hashed_string& spot ) const
    {
        return VectorUtil::findBy<&FarmMachineSlot::_spot>( _listMachine, spot );
    }

    bool FarmLifeState::startMachine( const RecipeCatalog& recipes, const hashed_string& spot, Inventory& bag, int32 nowMinute )
    {
        if ( findMachine( spot ) != nullptr )
            return false;
        for ( const RecipeDef& recipe : recipes.getAll() )
        {
            if ( recipe._station != spot || recipe.hasInputs( bag ) == false )
                continue;
            vector<InventorySlot> listTaken;
            (void)recipe.takeInputs( bag, listTaken ); // 위에서 hasInputs 를 봤다. 가공은 물리지 않아 꺼낸 조각은 버린다
            _listMachine.push_back( FarmMachineSlot{ spot, recipe._id, nowMinute + static_cast<int32>( recipe._time ) } );
            return true;
        }
        return false;
    }

    bool FarmLifeState::collectMachine( const RecipeCatalog& recipes, const hashed_string& spot, Inventory& bag, int32 nowMinute, int32 yieldBonus )
    {
        const FarmMachineSlot* pSlot = findMachine( spot );
        if ( pSlot == nullptr || nowMinute < pSlot->_readyMinute )
            return false;
        const RecipeDef* pRecipe = recipes.find( pSlot->_recipe );
        if ( pRecipe == nullptr )
            return false;
        vector<InventorySlot> listOutput;
        for ( const ItemStack& output : pRecipe->_outputs.getItems() )
        {
            InventorySlot stack;
            stack._itemID = output._itemID;
            stack._count  = output._count + yieldBonus;
            listOutput.push_back( stack );
        }
        if ( bag.addStacks( listOutput ) == false )
            return false;
        VectorUtil::removeIf( _listMachine, [&]( const FarmMachineSlot& slot )
        { return slot._spot == spot; } );
        return true;
    }

    const FarmAnimalState* FarmLifeState::findAnimalState( const hashed_string& animal ) const
    {
        return VectorUtil::findBy<&FarmAnimalState::_animal>( _listAnimal, animal );
    }

    FarmTendResult FarmLifeState::tendAnimal( const FarmAnimalDef& animal, ReputationState& reputation, Inventory& bag, int32 day, int32 yieldBonus )
    {
        FarmAnimalState* const pFound = VectorUtil::findBy<&FarmAnimalState::_animal>( _listAnimal, animal._id );
        FarmAnimalState&       state  = pFound != nullptr ? *pFound : _listAnimal.emplace_back( FarmAnimalState{ animal._id } );
        if ( state._bProductReady )
        {
            const bool           bLarge  = reputation.getValue( animal._id ) >= animal._largeAffinity;
            const hashed_string& product = bLarge ? animal._largeProduct.key() : animal._product.key();
            if ( bag.hasRoomFor( product, 1 + yieldBonus ) )
            {
                (void)bag.addItem( product, 1 + yieldBonus ); // 위에서 자리를 봤다
                state._bProductReady = false;
                ++_productCount;
                return FarmTendResult::Collected;
            }
        }
        if ( reputation.performRequired( animal._id, BondRules::kPetActivity, day ) == BondResult::Ok )
            return FarmTendResult::Petted;
        if ( state._bFedToday || bag.consumeItem( animal._feed.key(), 1 ) == false )
            return FarmTendResult::Nothing;
        state._bFedToday = true;
        (void)reputation.performRequired( animal._id, BondRules::kFeedActivity, day ); // 상한에 닿아 점수가 없어도 먹은 것이다
        return FarmTendResult::Fed;
    }

    void FarmLifeState::advanceAnimals( const FarmLifeCatalog& catalog )
    {
        for ( FarmAnimalState& state : _listAnimal )
        {
            const FarmAnimalDef* pAnimal = catalog.findAnimal( state._animal );
            const bool           bGrows  = pAnimal != nullptr && state._bFedToday;
            if ( bGrows && ++state._fedDays >= pAnimal->_produceDays )
            {
                state._bProductReady = true;
                state._fedDays       = 0;
            }
            state._bFedToday = false;
        }
    }

    bool FarmLifeState::donate( const FarmProjectDef& project, Inventory& bag )
    {
        bool bGiven = false;
        for ( const ItemStack& need : project._needs.getItems() )
        {
            const int32 left  = need._count - getDonated( project._id, need._itemID );
            const int32 count = MathUtil::min( left, bag.getItemCount( need._itemID ) );
            if ( count <= 0 || bag.consumeItem( need._itemID, count ) == false )
                continue;
            FarmDonation* pDonation = VectorUtil::findIf( _listDonation, [&]( const FarmDonation& donation )
            { return donation._project == project._id && donation._item == need._itemID; } );
            if ( pDonation != nullptr )
                pDonation->_count += count;
            else
                _listDonation.push_back( FarmDonation{ project._id, need._itemID, count } );
            bGiven = true;
        }
        return bGiven;
    }

    bool FarmLifeState::isProjectDone( const FarmProjectDef& project ) const
    {
        for ( const ItemStack& need : project._needs.getItems() )
        {
            if ( getDonated( project._id, need._itemID ) < need._count )
                return false;
        }
        return true;
    }

    int32 FarmLifeState::getDonated( const hashed_string& project, const hashed_string& item ) const
    {
        for ( const FarmDonation& donation : _listDonation )
        {
            if ( donation._project == project && donation._item == item )
                return donation._count;
        }
        return 0;
    }

    optional<int32> FarmLifeState::eat( const FarmLifeCatalog& catalog, const hashed_string& item, Inventory& bag )
    {
        for ( const FarmFoodDef& food : catalog.getFoods() )
        {
            if ( food._item.key() != item )
                continue;
            if ( bag.consumeItem( item, 1 ) == false )
                return nullopt;
            return food._stamina;
        }
        return nullopt;
    }

    FarmGiftResult FarmLifeState::give( const FarmFamilyDef& family, const hashed_string& npc, const hashed_string& item, ReputationState& reputation, Inventory& bag, int32 day )
    {
        if ( item.empty() || bag.getItemCount( item ) <= 0 )
            return FarmGiftResult::Refused;
        const int32    affinity = reputation.getValue( npc );
        FarmGiftResult result   = FarmGiftResult::Refused;
        if ( item == family._bouquet.key() )
        {
            // shortcut: 한 번에 한 사람과 사귄다, 여럿 사귀기 · 질투가 필요하면 목록으로 올린다
            const bool bAccept = _spouse.empty() && _datingNPC != npc && affinity >= family._datingAffinity;
            if ( bAccept )
            {
                _datingNPC = npc;
                result     = FarmGiftResult::Dating;
            }
        }
        else if ( item == family._ring.key() )
        {
            const bool bAccept = _spouse.empty() && _datingNPC == npc && affinity >= family._marriageAffinity;
            if ( bAccept )
            {
                _spouse     = npc;
                _weddingDay = day;
                result      = FarmGiftResult::Married;
            }
        }
        else
        {
            // 건넬 조각은 점수를 가장 많이 받는 묶음 가운데 품질이 가장 낮은 것의 하나이고(`ReputationState::findGiftSlot`) 받은 뒤에 뺀다 — 받지 않으면 가방이 그대로다
            const optional<int32> giftSlot = reputation.findGiftSlot( npc, BondRules::kGiftActivity, day, bag, item );
            if ( giftSlot.has_value() == false )
                return FarmGiftResult::Refused;
            if ( reputation.performRequired( npc, BondRules::kGiftActivity, day, bag.getCatalog().find( item ), bag.getSlot( *giftSlot )._quality ) != BondResult::Ok )
                return FarmGiftResult::Refused;
            (void)bag.takeFromSlot( *giftSlot, 1 ); // 위에서 찾은 칸이라 하나가 있다
            return FarmGiftResult::Gifted;
        }
        if ( result != FarmGiftResult::Refused )
            (void)bag.consumeItem( item, 1 ); // 위에서 개수를 봤다
        return result;
    }

    void FarmLifeState::advanceFamily( const FarmFamilyDef& family, const ReputationState& reputation, int32 day )
    {
        const bool bNoChild  = _spouse.empty() == false && _childCount == 0;
        const bool bChildDue = bNoChild && day - _weddingDay >= family._childDays;
        if ( bChildDue && reputation.getValue( _spouse ) >= family._marriageAffinity )
            _childCount = 1;
    }

    const FarmOrchardTreeState* FarmLifeState::findTree( const hashed_string& spot ) const
    {
        return VectorUtil::findBy<&FarmOrchardTreeState::_spot>( _listTree, spot );
    }

    bool FarmLifeState::plantTree( const FarmLifeCatalog& catalog, const hashed_string& spot, Inventory& bag )
    {
        if ( findTree( spot ) != nullptr )
            return false;
        for ( const FarmOrchardTreeDef& tree : catalog.getOrchardTrees() )
        {
            if ( bag.consumeItem( tree._seed.key(), 1 ) == false )
                continue;
            _listTree.push_back( FarmOrchardTreeState{ spot, tree._id } );
            return true;
        }
        return false;
    }

    void FarmLifeState::advanceTrees( const FarmLifeCatalog& catalog, const hashed_string& season, int32 days )
    {
        for ( FarmOrchardTreeState& state : _listTree )
        {
            const FarmOrchardTreeDef* pTree = catalog.findOrchardTree( state._tree );
            if ( pTree == nullptr || days <= 0 )
                continue;
            // 넘긴 날 가운데 다 자란 뒤의 날만 열매가 된다
            const int32 yieldDays = MathUtil::min( days, state._ageDays + days - pTree->_growthDays + 1 );
            state._ageDays += days;
            if ( yieldDays > 0 && FarmLifeStateInternal::matchesSeason( pTree->_season, season ) )
                state._produceCount = MathUtil::min( pTree->_maxProduce, state._produceCount + yieldDays );
        }
    }

    int32 FarmLifeState::harvestTree( const FarmLifeCatalog& catalog, const hashed_string& spot, Inventory& bag )
    {
        FarmOrchardTreeState* const     pState = VectorUtil::findBy<&FarmOrchardTreeState::_spot>( _listTree, spot );
        const FarmOrchardTreeDef* const pTree  = pState != nullptr ? catalog.findOrchardTree( pState->_tree ) : nullptr;
        if ( pTree == nullptr || pState->_produceCount <= 0 )
            return 0;
        const int32 agedSteps = pTree->_qualityDays > 0 ? ( pState->_ageDays - pTree->_growthDays ) / pTree->_qualityDays : 0;
        const int32 quality   = MathUtil::clamp( agedSteps, 0, pTree->_maxQuality );
        const int32 count     = pState->_produceCount;
        if ( bag.hasRoomFor( pTree->_produce.key(), count, quality ) == false )
            return 0;
        (void)bag.addItem( pTree->_produce.key(), count, quality ); // 위에서 자리를 봤다
        pState->_produceCount = 0;
        return count;
    }

    int32 FarmLifeState::countUnreadLetters( const FarmLifeCatalog& catalog, const GameFlags& flags ) const
    {
        int32 count = 0;
        for ( const FarmLetterDef& letter : catalog.getLetters() )
        {
            count += flags.hasFlag( letter._flag ) && VectorUtil::contains( _listReadLetter, letter._id ) == false ? 1 : 0;
        }
        return count;
    }

    optional<hashed_string> FarmLifeState::readLetter( const FarmLifeCatalog& catalog, const GameFlags& flags, Inventory& bag )
    {
        for ( const FarmLetterDef& letter : catalog.getLetters() )
        {
            const bool bUnread = flags.hasFlag( letter._flag ) && VectorUtil::contains( _listReadLetter, letter._id ) == false;
            if ( bUnread == false )
                continue;
            if ( bag.hasRoomFor( letter._item.key(), letter._count, letter._quality ) == false )
                return nullopt;
            (void)bag.addItem( letter._item.key(), letter._count, letter._quality ); // 위에서 자리를 봤다
            _listReadLetter.push_back( letter._id );
            return letter._id;
        }
        return nullopt;
    }

    FarmFairResult FarmLifeState::enterFair( const FarmFairDef& fair, const hashed_string& item, Inventory& bag, const hashed_string& season, int32 dayOfSeason, int32 hour )
    {
        if ( fair.isOpen( season, dayOfSeason, hour ) == false )
            return FarmFairResult::Closed;
        // 같은 물건이 품질별로 여러 칸이면 붙는 묶음 가운데 품질이 가장 낮은 것의 하나를 낸다(선물과 같은 `Inventory::findBestSlot` — 붙지 않을 묶음이 붙을 묶음을 가리지 않고, 더 좋은 묶음은 남는다)
        const ItemDef* const pItem = bag.getCatalog().find( item );
        if ( pItem == nullptr )
            return FarmFairResult::Refused;
        const auto passes = [pItem, &fair]( int32 quality )
        { return pItem->computeQuality( quality ) >= fair._minQuality ? 1 : 0; };
        const optional<int32> entrySlot = bag.findBestSlot( item, passes );
        if ( entrySlot.has_value() == false || passes( bag.getSlot( *entrySlot )._quality ) == 0 )
            return FarmFairResult::Refused;
        // 상품 자리는 출품작을 빼기 전에 본다 — 가방이 꽉 차 있으면 내지 않는다
        if ( bag.hasRoomFor( fair._reward.key(), fair._rewardCount ) == false )
            return FarmFairResult::Refused;
        (void)bag.takeFromSlot( *entrySlot, 1 );                    // 위에서 찾은 칸이라 하나가 있다
        (void)bag.addItem( fair._reward.key(), fair._rewardCount ); // 위에서 자리를 봤다
        return FarmFairResult::Won;
    }
} // namespace sw
