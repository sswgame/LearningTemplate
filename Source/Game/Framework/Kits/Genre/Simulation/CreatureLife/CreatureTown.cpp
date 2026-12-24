#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/CreatureLife/CreatureTown.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/GridTopologyIO.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Simulation/CreatureLife/CreatureLifeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Progression/ReputationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        struct CreatureTownInternal
        {
            /** @brief 종의 호감도 세력 id 를 반환합니다. 공유 평판에서 키트 접두어로 다른 키트의 세력과 구분하며, 문자열 이어 붙이기는 여기 한 곳에서만 합니다. */
            static hashed_string makeFactionID( const hashed_string& speciesID )
            {
                StringBuilder<constant::buffer::kMax128> factionID; // 평판에 저장되는 키라 자르면 다른 종과 겹친다 — 데이터 id 길이를 모르므로 힙으로 늘린다
                factionID.appendFormat( "creature.%#", speciesID.c_str() );
                return hashed_string( factionID.view() );
            }

            static constexpr int32 kRotationCount = 4;

            // 마을이 하는 호감도 활동이다(점수 · 횟수는 호감도 데이터의 `<Activity id>`)
            static constexpr const utf8* kTalkActivity    = "talk";
            static constexpr const utf8* kGiftActivity    = "gift";
            static constexpr const utf8* kRequestActivity = "request";

            /** @brief 회전한 패턴의 가로와 세로를 반환합니다(홀수 회전이면 서로 바뀝니다). */
            static int2 computeRotatedSize( const HabitatDef& habitat, int32 rotation )
            {
                const GridTopology& pattern = habitat._topology;
                return ( rotation & 1 ) != 0 ? int2{ pattern._height, pattern._width } : int2{ pattern._width, pattern._height };
            }

            /** @brief 회전한 패턴의 (@p rotatedX, @p rotatedY) 셀이 원래 패턴의 어느 셀인지 반환합니다. 90° 를 @p rotation 번 돌린 것입니다. */
            static const HabitatCell& sampleRotated( const HabitatDef& habitat, int32 rotation, int32 rotatedX, int32 rotatedY )
            {
                const int32 width  = habitat._topology._width;
                const int32 height = habitat._topology._height;
                switch ( rotation )
                {
                    case 1:
                        return habitat.getCell( rotatedY, height - 1 - rotatedX );
                    case 2:
                        return habitat.getCell( width - 1 - rotatedX, height - 1 - rotatedY );
                    case 3:
                        return habitat.getCell( width - 1 - rotatedY, rotatedX );
                    default:
                        return habitat.getCell( rotatedX, rotatedY );
                }
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    CreatureTown::CreatureTown( const CreatureLifeCatalog& catalog, ReputationState& reputation, QuestLog& questLog, const WorldClock& clock, int32 width, int32 height )
        : _listObject{}
        , _listHabitat{}
        , _eventBuffer{}
        , _settings{ catalog.getRules() }
        , _pCatalog{ &catalog }
        , _pReputation{ &reputation }
        , _pQuestLog{ &questLog }
        , _pClock{ &clock }
        , _topology{ width, height }
        , _land{}
        , _appealTier{ constant::invalid_index::kInt32 }
    {
        _listObject.assign( static_cast<size_t>( _topology.getCellCount() ), hashed_string{} );
        updateAppealTier();
        _eventBuffer.clear(); // 처음 단계는 알리지 않는다
    }

    optional<CreatureTown> CreatureTown::make( const CreatureLifeCatalog& catalog, ReputationState& reputation, QuestLog& questLog, const WorldClock& clock, int32 width, int32 height )
    {
        if ( width < 1 || height < 1 )
        {
            SW_LOG_ERROR_ID( "CreatureTown.CreatureTownRefusedTownSize", "CreatureTown: refused town size %#x%# (needs >= 1 in both)", width, height );
            return nullopt;
        }
        for ( const CreatureSpeciesDef& species : catalog.getSpecies() )
        {
            const hashed_string factionID = CreatureTownInternal::makeFactionID( species._id );
            for ( const utf8* pActivityID : { CreatureTownInternal::kTalkActivity, CreatureTownInternal::kGiftActivity, CreatureTownInternal::kRequestActivity } )
            {
                if ( reputation.canPerform( factionID, hashed_string( pActivityID ), clock.getDay() ) != BondResult::UnknownActivity )
                    continue;
                SW_LOG_ERROR_ID( "CreatureTown.FriendshipActivityMissing", "[CreatureTown] 호감도 데이터의 세력 '%#' 에 활동 '%#' 이 없습니다", factionID.c_str(), pActivityID );
                return nullopt;
            }
        }
        return CreatureTown{ catalog, reputation, questLog, clock, width, height };
    }

    bool CreatureTown::claimLand( LandRegistry& land, const int2& origin )
    {
        LandBinding binding;
        binding.link( land, origin, hashed_string( "CreatureLife" ) );
        // 이미 놓인 셀을 먼저 모두 볼 수 있어야 얻는다(반쯤 얻고 실패하지 않게 하려는 것이다).
        for ( int32 index = 0; index < _topology.getCellCount(); ++index )
        {
            const int2 cell = _topology.toCell( index );
            if ( _listObject[static_cast<size_t>( index )].empty() == false && binding.isUsable( cell._x, cell._y ) == false )
                return false;
        }
        for ( int32 index = 0; index < _topology.getCellCount(); ++index )
        {
            const hashed_string& object = _listObject[static_cast<size_t>( index )];
            const int2           cell   = _topology.toCell( index );
            if ( object.empty() == false )
                (void)binding.claimRect( cell._x, cell._y, cell._x, cell._y, isBlockingObject( object ) ? LandClaim::Blocking : LandClaim::Walkable );
        }
        _land = binding;
        return true;
    }

    bool CreatureTown::setObject( int32 x, int32 y, const hashed_string& object )
    {
        const PlaceResult result = placeObject( x, y, object );
        if ( result == PlaceResult::Changed )
            refreshHabitats();
        return result != PlaceResult::Refused;
    }

    void CreatureTown::setObjects( const vector<CreatureObjectCell>& listCell, vector<size_t>& outListRefused )
    {
        outListRefused.clear();
        bool bChanged = false;
        for ( size_t cellIndex = 0; cellIndex < listCell.size(); ++cellIndex )
        {
            const CreatureObjectCell& cell   = listCell[cellIndex];
            const PlaceResult         result = placeObject( cell._x, cell._y, cell._object );
            if ( result == PlaceResult::Refused )
                outListRefused.push_back( cellIndex );
            bChanged = bChanged || result == PlaceResult::Changed;
        }
        if ( bChanged )
            refreshHabitats();
    }

    CreatureTown::PlaceResult CreatureTown::placeObject( int32 x, int32 y, const hashed_string& object )
    {
        const optional<size_t> tileIndex = _topology.findOffset( x, y );
        if ( tileIndex.has_value() == false || canSetObject( x, y, object ) == false )
            return PlaceResult::Refused;
        hashed_string& tileObject = _listObject[*tileIndex];
        if ( tileObject == object )
            return PlaceResult::Unchanged;
        if ( object.empty() )
            _land.releaseRect( x, y, x, y );
        else if ( _land.claimRect( x, y, x, y, isBlockingObject( object ) ? LandClaim::Blocking : LandClaim::Walkable ) == false )
            return PlaceResult::Refused;
        tileObject = object;
        return PlaceResult::Changed;
    }

    bool CreatureTown::canSetObject( int32 x, int32 y, const hashed_string& object ) const
    {
        const hashed_string* const pTileObject = findObject( x, y );
        return pTileObject != nullptr && ( *pTileObject == object || object.empty() || _land.isUsable( x, y ) );
    }

    bool CreatureTown::isBlockingObject( const hashed_string& object ) const
    {
        return VectorUtil::contains( _settings._listBlockingObject, object );
    }

    int32 CreatureTown::attractVisitorsAt( int32 day, int32 hour, DayPhase phase, const hashed_string& weatherID )
    {
        const int32 attractKey = day * 24 + hour;
        if ( attractKey == _lastAttractKey )
            return 0; // 같은 시를 두 번 굴리지 않는다
        _lastAttractKey = attractKey;

        int32                             arrivedCount = 0;
        const vector<CreatureSpeciesDef>& listSpecies  = _pCatalog->getSpecies();
        for ( const HabitatInstance& instance : _listHabitat )
        {
            for ( int32 speciesIndex = 0; speciesIndex < static_cast<int32>( listSpecies.size() ) && hasRoom( instance ); ++speciesIndex )
            {
                const CreatureSpeciesDef& species      = listSpecies[static_cast<size_t>( speciesIndex )];
                const bool                bSkipSpecies = findCreatureIndex( species._id ).has_value() || species.isFavoriteHabitat( instance._habitatID ) == false || species.canAppearIn( phase, weatherID ) == false;
                if ( bSkipSpecies )
                    continue;
                // 서식지 번호가 아니라 위치로 섞는다. 같은 배치면 지어 온 순서와 상관없이 같은 답이 나온다.
                const uint32  placeKey = static_cast<uint32>( _topology.toIndex( instance._origin ) ) * 4u + static_cast<uint32>( instance._rotation );
                const uint32  salt     = static_cast<uint32>( speciesIndex ) * 977u + placeKey * 31u;
                const float32 roll     = RandomMix::toUnitFloat( RandomMix::hashCoord( attractKey, static_cast<int32>( salt ), _settings._randomSeed ) );
                if ( roll >= species._chance && species._chance < 1.0f )
                    continue;
                TownCreature creature;
                creature._speciesID  = species._id;
                creature._habitat    = instance._id;
                creature._arrivalDay = getDay();
                creature._listAbilityUse.assign( species._listAbility.size(), 0 );
                _listCreature.push_back( creature );
                _eventBuffer.push( CreatureTownEvent{ species._id, {}, 0, CreatureTownEvent::Kind::CreatureArrived, instance._id } );
                (void)_pReputation->changeValue( CreatureTownInternal::makeFactionID( species._id ), 0 ); // 세력 항목을 만들어 둔다(시작값)
                ++arrivedCount;
            }
        }
        if ( arrivedCount > 0 )
            updateAppealTier();
        return arrivedCount;
    }

    CreatureInteractResult CreatureTown::talkTo( const hashed_string& speciesID )
    {
        const optional<int32> foundCreature = findCreatureIndex( speciesID );
        if ( foundCreature.has_value() == false )
            return CreatureInteractResult::UnknownCreature;
        // 부탁의 `Talk` 목표는 하루 호감도와 따로 센다 — 오늘 이미 말을 걸었어도 세인다
        if ( _pQuestLog->notify( hashed_string{ "Talk" }, speciesID, 1 ) > 0 )
            collectCompletedRequests();
        const bool bDone = performActivity( speciesID, CreatureTownInternal::kTalkActivity );
        return bDone ? CreatureInteractResult::Ok : CreatureInteractResult::LimitReached;
    }

    CreatureInteractResult CreatureTown::giveGift( const hashed_string& speciesID, const hashed_string& itemID, Inventory& inventory )
    {
        if ( findCreatureIndex( speciesID ).has_value() == false )
            return CreatureInteractResult::UnknownCreature;
        // 아이템을 빼기 전에 오늘 줄 수 있는지 본다
        const hashed_string giftActivity{ CreatureTownInternal::kGiftActivity };
        if ( _pReputation->canPerform( CreatureTownInternal::makeFactionID( speciesID ), giftActivity, getDay() ) != BondResult::Ok )
            return CreatureInteractResult::LimitReached;
        if ( inventory.consumeItem( itemID, 1 ) == false )
            return CreatureInteractResult::MissingItem;
        (void)performActivity( speciesID, CreatureTownInternal::kGiftActivity, itemID ); // 위에서 Ok 를 확인했다
        return CreatureInteractResult::Ok;
    }

    CreatureRequestResult CreatureTown::startRequest( const hashed_string& speciesID, const hashed_string& questID )
    {
        if ( findCreatureIndex( speciesID ).has_value() == false )
            return CreatureRequestResult::UnknownCreature;
        const CreatureSpeciesDef* pSpecies = _pCatalog->findSpecies( speciesID );
        if ( pSpecies == nullptr || pSpecies->canOfferRequest( questID ) == false )
            return CreatureRequestResult::NotOffered;
        // 우정 단계가 레벨 자리다 — 단계를 적지 않은 종은 가장 낮은 단계다.
        const optional<int32>  tier        = _pReputation->getTierIndex( CreatureTownInternal::makeFactionID( speciesID ) );
        const QuestStartResult startResult = _pQuestLog->start( questID, tier.has_value() ? *tier : 0 );
        if ( startResult == QuestStartResult::AlreadyActive )
            return CreatureRequestResult::AlreadyActive;
        if ( startResult != QuestStartResult::Ok )
            return CreatureRequestResult::Unavailable;
        if ( VectorUtil::contains( _listOpenRequest, questID ) == false ) // 실패하고 아직 거두기 전에 다시 받은 부탁은 이미 있다
            _listOpenRequest.push_back( questID );
        notifyHabitatObjectives(); // 이미 있는 서식지도 센다
        collectCompletedRequests();
        return CreatureRequestResult::Ok;
    }

    int32 CreatureTown::deliverItem( const hashed_string& itemID, int32 count, Inventory& inventory )
    {
        const bool bCanDeliver = 0 < count && inventory.hasItem( itemID, count );
        if ( bCanDeliver == false )
            return 0;
        // 하나씩 이 마을의 부탁에 건넨다. 물건 하나는 부탁 하나만 세고, 목표가 세지 않은 나머지는 가방에 남는다.
        const hashed_string deliverKind{ "Deliver" };
        int32               givenCount = 0;
        for ( size_t requestIndex = 0; requestIndex < _listOpenRequest.size(); ++requestIndex )
        {
            const hashed_string questID = _listOpenRequest[requestIndex];
            while ( givenCount < count && _pQuestLog->notifyQuest( questID, deliverKind, itemID, 1 ) > 0 )
            {
                ++givenCount;
            }
        }
        if ( givenCount > 0 && inventory.consumeItem( itemID, givenCount ) == false )
            SW_LOG_WARNING_ID( "CreatureTown.InventoryLostBetweenHasItem", "inventory lost '%#' between hasItem and consumeItem", itemID.c_str() );
        collectCompletedRequests();
        return givenCount;
    }

    CreatureAbilityResult CreatureTown::useAbility( const hashed_string& speciesID, const hashed_string& abilityID, int32 x, int32 y, Inventory& yieldInventory )
    {
        const optional<int32> foundCreature = findCreatureIndex( speciesID );
        if ( foundCreature.has_value() == false )
            return CreatureAbilityResult::UnknownCreature;
        const CreatureSpeciesDef* pSpecies = _pCatalog->findSpecies( speciesID );
        const CreatureAbilityDef* pAbility = _pCatalog->findAbility( abilityID );
        if ( pSpecies == nullptr || pAbility == nullptr )
            return CreatureAbilityResult::NotKnown;
        const optional<size_t> abilitySlot = VectorUtil::findIndex( pSpecies->_listAbility, abilityID );
        if ( abilitySlot.has_value() == false )
            return CreatureAbilityResult::NotKnown;
        TownCreature& creature = _listCreature[static_cast<size_t>( *foundCreature )];
        if ( creature._listAbilityUse.size() < pSpecies->_listAbility.size() )
            creature._listAbilityUse.resize( pSpecies->_listAbility.size(), 0 );
        int32& usedCount = creature._listAbilityUse[*abilitySlot];
        if ( usedCount >= pAbility->_usesPerDay )
            return CreatureAbilityResult::NoUsesLeft;
        const optional<int32> tileIndex = _topology.findIndex( x, y );
        if ( tileIndex.has_value() == false )
            return CreatureAbilityResult::OutOfBounds;
        const CreatureTileRule* pRule = pAbility->findRule( _listObject[static_cast<size_t>( *tileIndex )] );
        if ( pRule == nullptr )
            return CreatureAbilityResult::NoRule;
        if ( _land.isUsable( x, y ) == false )
            return CreatureAbilityResult::LandTaken;
        // 넣기 전에 자리를 본다. 넣은 뒤에 보면 넘친 산출물은 사라지고 횟수 · 셀만 쓴다.
        const bool bYields = pRule->_yieldItem.empty() == false;
        if ( bYields && yieldInventory.hasRoomFor( pRule->_yieldItem.key(), pRule->_yieldCount ) == false )
            return CreatureAbilityResult::BagFull;
        ++usedCount;
        if ( bYields )
            (void)yieldInventory.addItem( pRule->_yieldItem.key(), pRule->_yieldCount ); // 위에서 자리를 보았다
        _eventBuffer.push( CreatureTownEvent{ speciesID, pRule->_yieldItem.key(), *tileIndex, CreatureTownEvent::Kind::AbilityUsed } );
        (void)setObject( x, y, pRule->_to );
        return CreatureAbilityResult::Ok;
    }

    optional<int32> CreatureTown::placeHouse( int32 x, int32 y, int32 capacity )
    {
        const hashed_string* pObject           = findObject( x, y );
        const bool           bCannotPlaceHouse = pObject == nullptr || pObject->empty() == false || _land.isUsable( x, y ) == false;
        if ( bCannotPlaceHouse )
            return nullopt;
        CreatureHouse house;
        house._tile     = int2{ x, y };
        house._capacity = MathUtil::max( 1, capacity );
        _listHouse.push_back( house );
        (void)setObject( x, y, _settings._houseObject );
        return static_cast<int32>( _listHouse.size() ) - 1;
    }

    CreatureHouseResult CreatureTown::assignHouse( const hashed_string& speciesID, int32 houseIndex )
    {
        const optional<int32> foundCreature = findCreatureIndex( speciesID );
        if ( foundCreature.has_value() == false )
            return CreatureHouseResult::UnknownCreature;
        CreatureHouse* const pHouse = VectorUtil::findAt( _listHouse, houseIndex );
        if ( pHouse == nullptr )
            return CreatureHouseResult::UnknownHouse;
        TownCreature&  creature = _listCreature[static_cast<size_t>( *foundCreature )];
        CreatureHouse& house    = *pHouse;
        if ( creature._house == houseIndex )
            return CreatureHouseResult::Ok;
        if ( static_cast<int32>( house._listResident.size() ) >= house._capacity )
            return CreatureHouseResult::HouseFull;
        if ( creature._house >= 0 )
        {
            vector<hashed_string>& listOldResident = _listHouse[static_cast<size_t>( creature._house )]._listResident;
            VectorUtil::removeValue( listOldResident, speciesID );
        }
        house._listResident.push_back( speciesID );
        creature._house = houseIndex;
        return CreatureHouseResult::Ok;
    }

    int32 CreatureTown::assignHomeless()
    {
        int32 assignedCount = 0;
        for ( TownCreature& creature : _listCreature )
        {
            if ( creature._house >= 0 )
                continue;
            const int2 anchor       = computeCreatureAnchor( creature );
            int32      bestHouse    = constant::invalid_index::kInt32;
            int32      bestDistance = 0;
            for ( int32 houseIndex = 0; houseIndex < static_cast<int32>( _listHouse.size() ); ++houseIndex )
            {
                const CreatureHouse& house = _listHouse[static_cast<size_t>( houseIndex )];
                if ( static_cast<int32>( house._listResident.size() ) >= house._capacity )
                    continue;
                const int32 distance = GridTopology::getManhattanDistance( house._tile, anchor );
                if ( bestHouse < 0 || distance < bestDistance )
                {
                    bestHouse    = houseIndex;
                    bestDistance = distance;
                }
            }
            if ( bestHouse >= 0 && assignHouse( creature._speciesID, bestHouse ) == CreatureHouseResult::Ok )
                ++assignedCount;
        }
        return assignedCount;
    }

    void CreatureTown::advanceDay()
    {
        for ( TownCreature& creature : _listCreature )
        {
            std::fill( creature._listAbilityUse.begin(), creature._listAbilityUse.end(), 0 );
        }
        updateAppealTier(); // 공유 평판의 감쇠는 주인이 날이 넘어갈 때 이미 처리했으므로, 매력도만 다시 본다
    }

    void CreatureTown::pollEvents( vector<CreatureTownEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    const hashed_string* CreatureTown::findObject( int32 x, int32 y ) const
    {
        const optional<size_t> tileIndex = _topology.findOffset( x, y );
        return tileIndex.has_value() ? &_listObject[*tileIndex] : nullptr;
    }

    const TownCreature* CreatureTown::findCreature( const hashed_string& speciesID ) const
    {
        const optional<int32> creatureIndex = findCreatureIndex( speciesID );
        return creatureIndex.has_value() ? &_listCreature[static_cast<size_t>( *creatureIndex )] : nullptr;
    }

    const HabitatInstance* CreatureTown::findHabitat( uint32 habitatInstanceID ) const
    {
        return VectorUtil::findBy<&HabitatInstance::_id>( _listHabitat, habitatInstanceID );
    }

    int32 CreatureTown::countHabitats( const hashed_string& habitatID ) const
    {
        return VectorUtil::countBy<&HabitatInstance::_habitatID>( _listHabitat, habitatID );
    }

    int32 CreatureTown::countResidents( uint32 habitatInstanceID ) const
    {
        return VectorUtil::countBy<&TownCreature::_habitat>( _listCreature, habitatInstanceID );
    }

    int32 CreatureTown::countAbilityUsesLeft( const hashed_string& speciesID, const hashed_string& abilityID ) const
    {
        const TownCreature*       pCreature           = findCreature( speciesID );
        const CreatureSpeciesDef* pSpecies            = _pCatalog->findSpecies( speciesID );
        const CreatureAbilityDef* pAbility            = _pCatalog->findAbility( abilityID );
        const bool                bAbilityDataMissing = pCreature == nullptr || pSpecies == nullptr || pAbility == nullptr;
        if ( bAbilityDataMissing )
            return 0;
        const optional<size_t> slot = VectorUtil::findIndex( pSpecies->_listAbility, abilityID );
        if ( slot.has_value() == false )
            return 0;
        const int32 usedCount = *slot < pCreature->_listAbilityUse.size() ? pCreature->_listAbilityUse[*slot] : 0;
        return MathUtil::max( 0, pAbility->_usesPerDay - usedCount );
    }

    float32 CreatureTown::computeAverageFriendship() const
    {
        if ( _listCreature.empty() )
            return 0.0f;
        int64 total = 0;
        for ( const TownCreature& creature : _listCreature )
        {
            total += getFriendship( creature._speciesID );
        }
        return static_cast<float32>( total ) / static_cast<float32>( _listCreature.size() );
    }

    float32 CreatureTown::computeAppealScore() const
    {
        int32 diversity = 0;
        for ( const HabitatDef& habitat : _pCatalog->getHabitats() )
        {
            if ( countHabitats( habitat._id ) > 0 )
                ++diversity;
        }
        const TownAppealDef& appeal = _pCatalog->getAppeal();
        return static_cast<float32>( diversity ) * appeal._diversityWeight + static_cast<float32>( _listCreature.size() ) * appeal._creatureWeight +
               computeAverageFriendship() * appeal._friendshipWeight;
    }

    hashed_string CreatureTown::getAppealTierName() const
    {
        if ( _appealTier < 0 )
            return {};
        return _pCatalog->getAppeal()._listTier[static_cast<size_t>( _appealTier )]._name;
    }

    void CreatureTown::refreshHabitats()
    {
        vector<uint8>           listClaimed( _listObject.size(), SW_FALSE );
        vector<HabitatInstance> listMatch;
        vector<int32>           listTile;
        for ( const int32 habitatIndex : _pCatalog->getHabitatMatchOrder() )
        {
            const HabitatDef& habitat = _pCatalog->getHabitats()[static_cast<size_t>( habitatIndex )];
            for ( int32 originY = 0; originY < _topology._height; ++originY )
            {
                for ( int32 originX = 0; originX < _topology._width; ++originX )
                {
                    for ( int32 rotation = 0; rotation < CreatureTownInternal::kRotationCount; ++rotation )
                    {
                        if ( matchesAt( habitat, rotation, originX, originY, listClaimed, listTile ) == false )
                            continue;
                        for ( const int32 tileIndex : listTile )
                        {
                            listClaimed[static_cast<size_t>( tileIndex )] = SW_TRUE;
                        }
                        HabitatInstance instance;
                        instance._habitatID = habitat._id;
                        instance._listTile  = listTile;
                        instance._origin    = int2{ originX, originY };
                        instance._rotation  = rotation;
                        instance._id        = HabitatInstance::kNoHabitat;
                        listMatch.push_back( instance );
                        break; // 이 서식지의 셀은 이제 차지됐다
                    }
                }
            }
        }

        // 전과 같은 서식지는 번호를 이어받는다.
        vector<uint8> listKept( _listHabitat.size(), SW_FALSE );
        for ( HabitatInstance& match : listMatch )
        {
            for ( size_t oldIndex = 0; oldIndex < _listHabitat.size(); ++oldIndex )
            {
                const HabitatInstance& old                = _listHabitat[oldIndex];
                const bool             bMatchesOldHabitat = listKept[oldIndex] == SW_FALSE && old._habitatID == match._habitatID && old._rotation == match._rotation && old._origin._x == match._origin._x &&
                                                            old._origin._y == match._origin._y;
                if ( bMatchesOldHabitat )
                {
                    match._id          = old._id;
                    listKept[oldIndex] = SW_TRUE;
                    break;
                }
            }
        }
        for ( size_t oldIndex = 0; oldIndex < _listHabitat.size(); ++oldIndex )
        {
            if ( listKept[oldIndex] != SW_FALSE )
                continue;
            const HabitatInstance& old = _listHabitat[oldIndex];
            _eventBuffer.push( CreatureTownEvent{ old._habitatID, {}, 0, CreatureTownEvent::Kind::HabitatLost, old._id } );
            for ( TownCreature& creature : _listCreature )
            {
                if ( creature._habitat == old._id )
                    creature._habitat = HabitatInstance::kNoHabitat;
            }
        }
        for ( HabitatInstance& match : listMatch )
        {
            if ( match._id != HabitatInstance::kNoHabitat )
                continue;
            SW_ASSERT( _nextHabitatID != HabitatInstance::kNoHabitat ); // 감기면 옛 번호와 겹친다
            match._id = _nextHabitatID++;
            _eventBuffer.push( CreatureTownEvent{ match._habitatID, {}, 0, CreatureTownEvent::Kind::HabitatFormed, match._id } );
        }
        _listHabitat = std::move( listMatch );

        // 서식지를 잃은 생물은 좋아하는 서식지의 빈자리로 옮긴다.
        for ( TownCreature& creature : _listCreature )
        {
            if ( creature._habitat != HabitatInstance::kNoHabitat )
                continue;
            const CreatureSpeciesDef* pSpecies = _pCatalog->findSpecies( creature._speciesID );
            for ( const HabitatInstance& instance : _listHabitat )
            {
                const bool bHabitatHasRoom = pSpecies != nullptr && pSpecies->isFavoriteHabitat( instance._habitatID ) && hasRoom( instance );
                if ( bHabitatHasRoom )
                {
                    creature._habitat = instance._id;
                    break;
                }
            }
        }
        notifyHabitatObjectives();
        collectCompletedRequests();
        updateAppealTier();
    }

    bool CreatureTown::matchesAt( const HabitatDef& habitat, int32 rotation, int32 originX, int32 originY, const vector<uint8>& listClaimed,
                                  vector<int32>& outListTile ) const
    {
        outListTile.clear();
        const int2 size = CreatureTownInternal::computeRotatedSize( habitat, rotation );
        if ( _topology.isRectInside( int2{ originX, originY }, size ) == false )
            return false;
        for ( int32 rotatedY = 0; rotatedY < size._y; ++rotatedY )
        {
            for ( int32 rotatedX = 0; rotatedX < size._x; ++rotatedX )
            {
                const HabitatCell& cell = CreatureTownInternal::sampleRotated( habitat, rotation, rotatedX, rotatedY );
                if ( cell._bAny != SW_FALSE )
                    continue;
                const int32 tileIndex = _topology.toIndex( originX + rotatedX, originY + rotatedY );
                if ( listClaimed[static_cast<size_t>( tileIndex )] != SW_FALSE || ( _listObject[static_cast<size_t>( tileIndex )] == cell._object ) == false )
                    return false;
                outListTile.push_back( tileIndex );
            }
        }
        return outListTile.empty() == false;
    }

    optional<int32> CreatureTown::findCreatureIndex( const hashed_string& speciesID ) const
    {
        return VectorUtil::findIndexBy<&TownCreature::_speciesID, int32>( _listCreature, speciesID );
    }

    bool CreatureTown::hasRoom( const HabitatInstance& instance ) const
    {
        const HabitatDef* pHabitat = _pCatalog->findHabitat( instance._habitatID );
        return pHabitat != nullptr && countResidents( instance._id ) < pHabitat->_capacity;
    }

    void CreatureTown::notifyHabitatObjectives()
    {
        const hashed_string habitatKind{ "Habitat" };
        for ( const HabitatDef& habitat : _pCatalog->getHabitats() )
        {
            (void)_pQuestLog->notifyCount( habitatKind, habitat._id, countHabitats( habitat._id ) );
        }
    }

    bool CreatureTown::performActivity( const hashed_string& speciesID, const utf8* pActivityID, const hashed_string& giftItemID )
    {
        const hashed_string   factionID  = CreatureTownInternal::makeFactionID( speciesID );
        const optional<int32> tierBefore = _pReputation->getTierIndex( factionID );
        if ( _pReputation->perform( factionID, hashed_string( pActivityID ), getDay(), giftItemID ) != BondResult::Ok )
            return false;
        if ( _pReputation->getTierIndex( factionID ) != tierBefore )
            _eventBuffer.push( CreatureTownEvent{ speciesID, _pReputation->getTierName( factionID ), _pReputation->getValue( factionID ), CreatureTownEvent::Kind::FriendshipTierChanged } );
        updateAppealTier();
        return true;
    }

    void CreatureTown::collectCompletedRequests()
    {
        if ( _listOpenRequest.empty() )
            return;
        size_t keptCount = 0;
        for ( size_t requestIndex = 0; requestIndex < _listOpenRequest.size(); ++requestIndex )
        {
            const hashed_string questID = _listOpenRequest[requestIndex];
            const QuestStatus   status  = _pQuestLog->getStatus( questID );
            if ( status == QuestStatus::Active )
            {
                _listOpenRequest[keptCount] = questID;
                ++keptCount;
                continue;
            }
            // 끝났다. 완료이면 그 부탁을 하는 생물에게 호감도를 주고, 실패나 포기(NotStarted)는 보상 없이 뺀다.
            if ( status == QuestStatus::Completed )
                (void)rewardRequest( questID );
        }
        _listOpenRequest.resize( keptCount );
    }

    bool CreatureTown::rewardRequest( const hashed_string& questID )
    {
        for ( const TownCreature& creature : _listCreature )
        {
            const CreatureSpeciesDef* pSpecies = _pCatalog->findSpecies( creature._speciesID );
            if ( pSpecies == nullptr || pSpecies->canOfferRequest( questID ) == false )
                continue;
            _eventBuffer.push( CreatureTownEvent{ creature._speciesID, questID, 0, CreatureTownEvent::Kind::RequestCompleted } );
            (void)performActivity( creature._speciesID, CreatureTownInternal::kRequestActivity ); // 상한을 채운 날의 보상은 호감도를 더하지 않는다
            return true;
        }
        return false;
    }

    void CreatureTown::updateAppealTier()
    {
        const vector<TownAppealTier>& listTier = _pCatalog->getAppeal()._listTier;
        const float32                 score    = computeAppealScore();
        int32                         tier     = constant::invalid_index::kInt32;
        for ( int32 tierIndex = 0; tierIndex < static_cast<int32>( listTier.size() ); ++tierIndex )
        {
            if ( score >= listTier[static_cast<size_t>( tierIndex )]._minScore )
                tier = tierIndex;
        }
        if ( tier == _appealTier )
            return;
        _appealTier = tier;
        _eventBuffer.push( CreatureTownEvent{ {}, getAppealTierName(), tier, CreatureTownEvent::Kind::AppealTierChanged } );
    }

    int2 CreatureTown::computeCreatureAnchor( const TownCreature& creature ) const
    {
        const HabitatInstance* pHabitat = findHabitat( creature._habitat );
        if ( pHabitat == nullptr || pHabitat->_listTile.empty() )
            return int2{ 0, 0 };
        return _topology.toCell( pHabitat->_listTile.front() );
    }

    void CreatureTown::serializeState( StateIO& io )
    {
        // 마을 크기는 설정이 정한다 — 저장된 크기로 읽어 같은 좌표에 옮긴다. 줄어 밖에 놓인 물건 · 서식지가 남으면 거절하고, 늘어난 칸은 비어 있다(감사 A-6).
        const GridTopology savedTopology = GridTopologyIO::serializeSize( io, _topology );
        if ( io.isOk() == false )
            return;
        const int32 tileCount = savedTopology.getCellCount();
        // 칸마다 물건 이름(4)
        GridTopologyIO::serializeCells(
            io, _topology, savedTopology, _listObject, sizeof( uint32 ), []( StateIO& tileIO, hashed_string& object )
        { tileIO.value( object ); },
            []( const hashed_string& object )
        { return object.empty(); } );
        // 서식지마다 이름(4) + 위치(8) + 번호(4) + 회전(4) + 셀 수(4) 이상
        io.list( _listHabitat, 24, [&]( HabitatInstance& habitat )
        {
            io.value( habitat._habitatID );
            io.value( habitat._origin );
            io.value( habitat._id );
            io.value( habitat._rotation );
            io.list( habitat._listTile, 4, [&]( int32& tileIndex )
            {
                io.value( tileIndex );
                const bool bTileInRange = 0 <= tileIndex && tileIndex < tileCount;
                if ( io.isWriting() || io.check( bTileInRange ) == false )
                    return;
                // 저장된 크기의 셀 번호 → 좌표 → 지금 셀 번호. 줄어든 마을 밖이면 서식지를 버리지 않고 거절한다.
                const optional<int32> currentIndex = _topology.findIndex( savedTopology.toCell( tileIndex ) );
                if ( io.check( currentIndex.has_value() ) )
                    tileIndex = *currentIndex;
            } );
            // 서식지는 적어도 한 셀을 차지하고 번호는 1 부터이다(`matchesAt`, `_nextHabitatID`). 회전은 해시와 맞춤에 그대로 쓴다.
            // 자리(패턴의 왼쪽 아래)는 차지한 셀보다 앞이라 셀이 마을 안이면 자리도 안이다. 방문 굴림이 자리를 셀 번호로 섞으므로(`attractVisitorsAt`) 밖이면 거절한다.
            io.check( habitat._listTile.empty() == false && habitat._id != HabitatInstance::kNoHabitat && 0 <= habitat._rotation && habitat._rotation < CreatureTownInternal::kRotationCount &&
                      _topology.isInside( habitat._origin ) );
        } );
        // 생물 · 집 · 열린 부탁 · 다음 서식지 번호 · 마지막 방문 굴림은 리플렉션 상태 칸이다(칸마다의 범위는 `PROPERTY( Min )`). 서식지는 크기 맞춤이 든 손 본문이다.
        io.reflected( *this );
        if ( io.isWriting() || io.isOk() == false )
            return;
        for ( const CreatureHouse& house : _listHouse )
        {
            io.check( _topology.isInside( house._tile ) ); // 마을 크기가 정하는 범위만 손으로
        }
        io.check( isEveryLinkValid() );
        _eventBuffer.clear();
        updateAppealTier();
        _eventBuffer.clear(); // 복원한 단계는 알리지 않는다
    }

    bool CreatureTown::isEveryLinkValid() const
    {
        // 서식지: 카탈로그에 있고, 번호가 겹치지 않고, 셀은 한 서식지에만 속한다.
        vector<uint8> listClaimed( _listObject.size(), SW_FALSE );
        for ( const HabitatInstance& habitat : _listHabitat )
        {
            const bool bKnownPlace = _pCatalog->findHabitat( habitat._habitatID ) != nullptr && _topology.isInside( habitat._origin._x, habitat._origin._y );
            if ( bKnownPlace == false || habitat._id >= _nextHabitatID )
                return false;
            for ( const int32 tileIndex : habitat._listTile )
            {
                uint8& bClaimed = listClaimed[static_cast<size_t>( tileIndex )];
                if ( bClaimed != SW_FALSE )
                    return false;
                bClaimed = SW_TRUE;
            }
        }
        if ( VectorUtil::findDuplicateBy<&HabitatInstance::_id>( _listHabitat ) != nullptr )
            return false;

        // 생물: 종마다 하나이고(찾기는 앞의 것만 돌려준다), 서식지와 집은 실제로 있으며, 집은 그 생물을 입주자로 적었다.
        const bool bUnknownSpecies = ContainerUtil::containsIf( _listCreature, [this]( const TownCreature& creature )
        { return _pCatalog->findSpecies( creature._speciesID ) == nullptr; } );
        if ( bUnknownSpecies || VectorUtil::findDuplicateBy<&TownCreature::_speciesID>( _listCreature ) != nullptr )
            return false;
        const int32 houseCount = static_cast<int32>( _listHouse.size() );
        for ( const TownCreature& creature : _listCreature )
        {
            const CreatureSpeciesDef* pSpecies = _pCatalog->findSpecies( creature._speciesID );
            if ( creature._listAbilityUse.size() > pSpecies->_listAbility.size() )
                return false;
            for ( size_t slot = 0; slot < creature._listAbilityUse.size(); ++slot )
            {
                const CreatureAbilityDef* pAbility = _pCatalog->findAbility( pSpecies->_listAbility[slot] );
                if ( pAbility != nullptr && creature._listAbilityUse[slot] > pAbility->_usesPerDay )
                    return false;
            }
            const bool bHabitatValid = creature._habitat == HabitatInstance::kNoHabitat || findHabitat( creature._habitat ) != nullptr;
            const bool bHouseValid   = constant::invalid_index::kInt32 <= creature._house && creature._house < houseCount;
            if ( bHabitatValid == false || bHouseValid == false )
                return false;
            if ( creature._house >= 0 && VectorUtil::contains( _listHouse[static_cast<size_t>( creature._house )]._listResident, creature._speciesID ) == false )
                return false;
        }
        const bool bOverCapacity = ContainerUtil::containsIf( _listHabitat, [this]( const HabitatInstance& habitat )
        { return countResidents( habitat._id ) > _pCatalog->findHabitat( habitat._habitatID )->_capacity; } );
        if ( bOverCapacity )
            return false;

        // 집: 정원 안이고, 입주자는 겹치지 않으며 이 집을 자기 집으로 적은 생물이다.
        for ( int32 houseIndex = 0; houseIndex < houseCount; ++houseIndex )
        {
            const CreatureHouse& house = _listHouse[static_cast<size_t>( houseIndex )];
            if ( static_cast<int32>( house._listResident.size() ) > house._capacity || VectorUtil::findDuplicate( house._listResident ) != nullptr )
                return false;
            const bool bForeignResident = ContainerUtil::containsIf( house._listResident, [this, houseIndex]( const hashed_string& resident )
            {
                const TownCreature* pCreature = findCreature( resident );
                return pCreature == nullptr || pCreature->_house != houseIndex;
            } );
            if ( bForeignResident )
                return false;
        }

        const bool bEmptyRequest = ContainerUtil::containsIf( _listOpenRequest, []( const hashed_string& questID )
        { return questID.empty(); } );
        return bEmptyRequest == false && VectorUtil::findDuplicate( _listOpenRequest ) == nullptr;
    }

    int32 CreatureTown::getDay() const
    {
        return _pClock->getDay();
    }

    int32 CreatureTown::getFriendship( const hashed_string& speciesID ) const
    {
        return _pReputation != nullptr ? _pReputation->getValue( CreatureTownInternal::makeFactionID( speciesID ) ) : 0;
    }

    hashed_string CreatureTown::getFriendshipTier( const hashed_string& speciesID ) const
    {
        return _pReputation != nullptr ? _pReputation->getTierName( CreatureTownInternal::makeFactionID( speciesID ) ) : hashed_string{};
    }
} // namespace sw
