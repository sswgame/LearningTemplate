#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/GhostHunt/GhostMansion.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"

#include "Game/Framework/Kits/Genre/Horror/GhostHunt/GhostCatalog.h"
#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        constexpr uint32 kMansionSeedSalt = 0xB00B00u; ///< 저택 난수 갈래를 가르는 값
    } // namespace

    GhostMansion::GhostMansion( GhostEncounter&& encounter, const GhostCatalog& catalog, const LootCatalog& loot, AreaGraph& areaGraph, GameFlags& flags, Inventory& inventory, Wallet& wallet, uint32 seed )
        : _encounter{ std::move( encounter ) }
        , _eventBuffer{}
        , _listGhostEvent{}
        , _pCatalog{ &catalog }
        , _pLoot{ &loot }
        , _pAreaGraph{ &areaGraph }
        , _pFlags{ &flags }
        , _pInventory{ &inventory }
        , _pWallet{ &wallet }
        , _seed{ seed }
    {
        _random.setSeed( DeterministicRandom32::deriveSeed( seed, kMansionSeedSalt ) );
        for ( const HidingGhostDef& boo : catalog.getHidingGhosts() )
        {
            HidingGhostInstance instance;
            instance._room      = boo._room;
            instance._furniture = boo._furniture;
            instance._hp        = boo._hp;
            _listHidingGhost.push_back( instance );
        }
        _listSearched.assign( catalog.getFurniture().size(), SW_FALSE );
    }

    optional<GhostMansion> GhostMansion::make( const GhostCatalog& catalog, const LootCatalog& loot, AreaGraph& areaGraph, GameFlags& flags, Inventory& inventory, Wallet& wallet, uint32 seed )
    {
        optional<GhostEncounter> encounter = GhostEncounter::make( catalog, seed );
        if ( encounter.has_value() == false )
            return nullopt;
        return optional<GhostMansion>( GhostMansion( std::move( *encounter ), catalog, loot, areaGraph, flags, inventory, wallet, seed ) );
    }

    int32 GhostMansion::enterRoom( const hashed_string& roomID )
    {
        grantPendingKeys(); // 방을 옮기는 사이 가방을 비웠을 수 있다
        const GhostRoomDef* pRoom    = _pCatalog->findRoom( roomID );
        const bool          bOnGraph = _pAreaGraph->findArea( roomID ) != nullptr;
        if ( pRoom == nullptr && bOnGraph == false )
            return constant::InvalidIndex::kInt32;
        if ( bOnGraph )
            (void)_pAreaGraph->enterArea( roomID );
        // 흡입은 틱 사이에 끝나므로, 잡고 바로 나가면 `clear` 가 잡은 이벤트를 지워 동전과 불이 사라졌다.
        collectEncounterEvents();
        _encounter.clear();
        _listRewardedGhost.clear();
        _currentRoom = roomID;
        // 가구 없이 방에 숨은 부는 들어서면 나온다.
        for ( size_t booIndex = 0; booIndex < _listHidingGhost.size(); ++booIndex )
        {
            const HidingGhostInstance& boo              = _listHidingGhost[booIndex];
            const bool                 bBooHiddenInRoom = boo._state == HidingGhostState::Hiding && boo._room == roomID && boo._furniture.empty();
            if ( bBooHiddenInRoom )
                revealHidingGhost( booIndex );
        }
        if ( pRoom == nullptr || isRoomLit( roomID ) )
            return 0;
        if ( pRoom->_listGhost.empty() )
        {
            lightRoom( roomID ); // 유령이 없는 방은 들어서면 밝다
            return 0;
        }
        // 앞서 잡아 동전을 준 유령은 다시 내지 않는다. 다시 내면 하나 잡고 나갔다 오기를 되풀이해 동전을 끝없이 받는다(동전은 허브 돈이 된다).
        vector<hashed_string> listCaught;
        for ( const CaughtRoomGhost& caught : _listCaughtRoomGhost )
        {
            if ( caught._room == roomID )
                listCaught.push_back( caught._ghost );
        }
        int32  spawnedCount = 0;
        size_t skippedCount = 0;
        for ( const hashed_string& ghostID : pRoom->_listGhost )
        {
            if ( VectorUtil::removeSingle( listCaught, ghostID ) > 0 )
                ++skippedCount;
            else if ( _encounter.spawnGhost( ghostID, float3{} ) != 0 )
                ++spawnedCount;
        }
        if ( skippedCount == pRoom->_listGhost.size() )
            lightRoom( roomID ); // 다 잡았다(마지막을 잡을 때 이미 밝히므로 옛 저장에서만 온다)
        return spawnedCount;
    }

    void GhostMansion::update( GameSeconds frameTime )
    {
        _encounter.update( frameTime );
        collectEncounterEvents();

        for ( size_t booIndex = 0; booIndex < _listHidingGhost.size(); ++booIndex )
        {
            HidingGhostInstance& boo = _listHidingGhost[booIndex];
            if ( boo._state != HidingGhostState::Revealed )
                continue;
            boo._timer.update( frameTime );
            if ( boo._timer.isActive() == false )
                moveHidingGhostAway( booIndex );
        }
    }

    void GhostMansion::collectEncounterEvents()
    {
        _encounter.pollEvents( _listGhostEvent );
        bool bCaughtAny = false;
        for ( const GhostInstance& ghost : _encounter.getGhosts() )
        {
            if ( ghost._state != GhostState::Caught || VectorUtil::addUnique( _listRewardedGhost, ghost._id ) == false )
                continue;
            bCaughtAny = true;
            _listCaughtRoomGhost.push_back( CaughtRoomGhost{ _currentRoom, ghost._pDef->_id } );
            _pWallet->add( _pCatalog->getCurrency(), ghost._pDef->_coins );
            pushEvent( GhostMansionEventType::CoinsCollected, hashed_string{}, _currentRoom, ghost._pDef->_coins );
        }
        const bool bCleared = bCaughtAny && _encounter.getGhosts().empty() == false && _encounter.countRemaining() == 0;
        if ( bCleared && isRoomLit( _currentRoom ) == false )
            lightRoom( _currentRoom );
    }

    GhostDoorResult GhostMansion::unlockDoor( const hashed_string& doorID )
    {
        const LockDef* pDoor = _pCatalog->findDoor( doorID );
        if ( pDoor == nullptr || pDoor->isDial() )
            return GhostDoorResult::UnknownDoor;
        if ( _pFlags->hasFlag( pDoor->_flag ) )
            return GhostDoorResult::AlreadyOpen;
        if ( pDoor->isConditionMet( *_pFlags ) == false )
            return GhostDoorResult::ConditionNotMet;
        if ( pDoor->needsKey() )
        {
            if ( _pInventory->hasItem( pDoor->_keyItem ) == false )
                return GhostDoorResult::NeedKey;
            if ( pDoor->_bConsumeKey )
                (void)_pInventory->consumeItem( pDoor->_keyItem, 1 ); // 열쇠는 위의 hasItem 이 확인했다
        }
        _pFlags->setFlag( pDoor->_flag, 1 );
        pushEvent( GhostMansionEventType::DoorOpened, doorID );
        return GhostDoorResult::Opened;
    }

    GhostSearchResult GhostMansion::searchFurniture( const hashed_string& furnitureID, GhostSearchMode mode, ItemStackList& outLoot )
    {
        const optional<int32> foundFurniture = findFurnitureIndex( furnitureID );
        if ( foundFurniture.has_value() == false )
            return GhostSearchResult::UnknownFurniture;
        const int32              furnitureIndex = *foundFurniture;
        const GhostFurnitureDef& furniture      = _pCatalog->getFurniture()[static_cast<size_t>( furnitureIndex )];
        if ( furniture._bWorkbench || furniture.allowsSearch( mode ) == false )
            return GhostSearchResult::WrongMode;
        if ( furniture._room != _currentRoom )
            return GhostSearchResult::WrongRoom;
        for ( size_t booIndex = 0; booIndex < _listHidingGhost.size(); ++booIndex )
        {
            const HidingGhostInstance& boo = _listHidingGhost[booIndex];
            if ( boo._state == HidingGhostState::Hiding && boo._furniture == furnitureID )
            {
                revealHidingGhost( booIndex );
                return GhostSearchResult::BooFound;
            }
        }
        if ( _listSearched[static_cast<size_t>( furnitureIndex )] == SW_TRUE )
            return GhostSearchResult::AlreadySearched;
        _listSearched[static_cast<size_t>( furnitureIndex )] = SW_TRUE;
        if ( furniture._lootTable.empty() == false )
        {
            // 가구마다 따로 시드를 내므로, 어느 가구부터 뒤져도 같은 것이 나온다.
            DeterministicRandom32 random( DeterministicRandom32::deriveSeed( _seed, static_cast<uint32>( furnitureID.getHash() ) ) );
            GameplayContext       context;
            context.set<GameFlagsContextKey>( _pFlags );                                      // 줄 조건은 판이 빌린 플래그로 본다
            (void)_pLoot->roll( furniture._lootTable, &context, random, outLoot, *_pWallet ); // 동전 줄(`currency`)은 빌린 지갑으로 간다
        }
        return GhostSearchResult::Found;
    }

    bool GhostMansion::upgradeVacuum( const hashed_string& furnitureID )
    {
        const GhostFurnitureDef* const pFurniture = _pCatalog->findFurniture( furnitureID );
        const bool                     bAtBench   = pFurniture != nullptr && pFurniture->_bWorkbench && pFurniture->_room == _currentRoom;
        const int32                    stage      = _encounter.getVacuumStage();
        const int32* const             pCost      = VectorUtil::findAt( _pCatalog->getVacuum()._listStageCost, stage );
        if ( bAtBench == false || pCost == nullptr )
            return false;
        if ( _pWallet->trySpend( _pCatalog->getCurrency(), *pCost ) == false )
            return false;
        _encounter.setVacuumStage( stage + 1 );
        return true;
    }

    bool GhostMansion::damageHidingGhost( const hashed_string& booID, float32 amount )
    {
        const optional<int32> booIndex = _pCatalog->findHidingGhostIndex( booID );
        if ( booIndex.has_value() == false || static_cast<size_t>( *booIndex ) >= _listHidingGhost.size() )
            return false;
        HidingGhostInstance& boo = _listHidingGhost[static_cast<size_t>( *booIndex )];
        if ( boo._state != HidingGhostState::Revealed || amount <= 0.0f )
            return false;
        if ( DepletionUtil::take( boo._hp, amount )._bDepleted == SW_FALSE )
            return false;
        boo._state = HidingGhostState::Caught;
        pushEvent( GhostMansionEventType::BooCaught, booID, boo._room );
        return true;
    }

    void GhostMansion::pollEvents( vector<GhostMansionEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void GhostMansion::pollGhostEvents( vector<GhostEvent>& outListEvent )
    {
        outListEvent.insert( outListEvent.end(), _listGhostEvent.begin(), _listGhostEvent.end() );
        _listGhostEvent.clear();
    }

    bool GhostMansion::isRoomLit( const hashed_string& roomID ) const
    {
        const GhostRoomDef* pRoom = _pCatalog->findRoom( roomID );
        if ( pRoom == nullptr )
            return true; // 유령이 정해지지 않은 방(복도)은 항상 밝다
        return _pFlags->hasFlag( pRoom->_lightFlag );
    }

    const HidingGhostInstance* GhostMansion::findHidingGhost( const hashed_string& booID ) const
    {
        const optional<int32> booIndex = _pCatalog->findHidingGhostIndex( booID );
        return booIndex.has_value() && static_cast<size_t>( *booIndex ) < _listHidingGhost.size() ? &_listHidingGhost[static_cast<size_t>( *booIndex )] : nullptr;
    }

    int32 GhostMansion::countCaughtHidingGhosts() const
    {
        return VectorUtil::countBy<&HidingGhostInstance::_state>( _listHidingGhost, HidingGhostState::Caught );
    }

    bool GhostMansion::isSearched( const hashed_string& furnitureID ) const
    {
        const optional<int32> furnitureIndex = findFurnitureIndex( furnitureID );
        return furnitureIndex.has_value() && _listSearched[static_cast<size_t>( *furnitureIndex )] == SW_TRUE;
    }

    optional<int32> GhostMansion::findFurnitureIndex( const hashed_string& furnitureID ) const
    {
        const vector<GhostFurnitureDef>& listFurniture = _pCatalog->getFurniture();
        return VectorUtil::findIndexBy<&GhostFurnitureDef::_id, int32>( listFurniture, furnitureID );
    }

    bool GhostMansion::isKnownRoom( const hashed_string& roomID ) const
    {
        return roomID.empty() || _pCatalog->findRoom( roomID ) != nullptr || _pAreaGraph->findArea( roomID ) != nullptr;
    }

    void GhostMansion::lightRoom( const hashed_string& roomID )
    {
        const GhostRoomDef* pRoom = _pCatalog->findRoom( roomID );
        if ( pRoom == nullptr )
            return;
        _pFlags->setFlag( pRoom->_lightFlag, 1 );
        VectorUtil::removeIf( _listCaughtRoomGhost, [&roomID]( const CaughtRoomGhost& caught )
        { return caught._room == roomID; } ); // 밝은 방은 유령을 내지 않는다
        pushEvent( GhostMansionEventType::RoomLit, roomID, roomID );
        if ( pRoom->_keyReward.empty() )
            return;
        _listPendingKeyRoom.push_back( roomID );
        grantPendingKeys();
    }

    void GhostMansion::grantPendingKeys()
    {
        // 열쇠를 잃으면 그 문을 영영 열 수 없어 진행이 막힌다 - 가방이 차면 맡아 두었다가 자리가 나면 준다.
        // 가방 · 이벤트 버퍼는 이 목록을 건드리지 않아, 준 방은 제자리에서 한 번에 뺀다(앞에서부터 한 번씩 불린다).
        VectorUtil::removeIf( _listPendingKeyRoom, [this]( const hashed_string& roomID )
        {
            const GhostRoomDef* pRoom = _pCatalog->findRoom( roomID );
            if ( pRoom == nullptr || _pInventory->addItem( pRoom->_keyReward, 1 ) == 0 )
                return false;
            pushEvent( GhostMansionEventType::KeyAwarded, pRoom->_keyReward, roomID );
            return true;
        } );
    }

    void GhostMansion::revealHidingGhost( size_t booIndex )
    {
        HidingGhostInstance& boo = _listHidingGhost[booIndex];
        boo._state               = HidingGhostState::Revealed;
        boo._timer.start( _pCatalog->getHidingGhosts()[booIndex]._escapeTime );
        pushEvent( GhostMansionEventType::BooRevealed, _pCatalog->getHidingGhosts()[booIndex]._id, boo._room );
    }

    void GhostMansion::moveHidingGhostAway( size_t booIndex )
    {
        HidingGhostInstance& boo = _listHidingGhost[booIndex];
        // 이웃 방을 찾는다. 유령은 벽을 지나므로 잠긴 문과 일방통행을 가리지 않는다. 연결을 읽은 순서대로이므로 항상 같은 목록이다.
        vector<hashed_string> listNeighbor;
        for ( const AreaLink& link : _pAreaGraph->getLinks() )
        {
            hashed_string other{};
            if ( link._from == boo._room )
                other = link._to;
            else if ( link._to == boo._room )
                other = link._from;
            if ( other.empty() == false )
                VectorUtil::addUnique( listNeighbor, other );
        }
        if ( listNeighbor.empty() == false )
            boo._room = listNeighbor[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( listNeighbor.size() ) - 1 ) )];
        // 새 방의 가구 중 다른 부가 숨지 않은 것 하나에 숨는다. 없으면 방 어딘가에 숨는다.
        vector<hashed_string> listHideout;
        for ( const GhostFurnitureDef& furniture : _pCatalog->getFurniture() )
        {
            if ( furniture._bWorkbench || ( furniture._room == boo._room ) == false )
                continue;
            const bool bTaken = ContainerUtil::containsIf( _listHidingGhost, [&furniture]( const HidingGhostInstance& other )
            { return other._state == HidingGhostState::Hiding && other._furniture == furniture._id; } );
            if ( bTaken == false )
                listHideout.push_back( furniture._id );
        }
        boo._furniture = listHideout.empty() ? hashed_string{}
                                             : listHideout[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( listHideout.size() ) - 1 ) )];
        boo._state     = HidingGhostState::Hiding;
        boo._timer.clear();
        pushEvent( GhostMansionEventType::BooEscaped, _pCatalog->getHidingGhosts()[booIndex]._id, boo._room );
    }

    void GhostMansion::pushEvent( GhostMansionEventType type, const hashed_string& id, const hashed_string& room, int32 count )
    {
        GhostMansionEvent event;
        event._type  = type;
        event._id    = id;
        event._room  = room;
        event._count = count;
        _eventBuffer.push( event );
    }

    void GhostMansion::serializeState( StateIO& io )
    {
        io.reflected( *this );  // 맡아 둔 열쇠의 방 · 지금 방 · 씨앗 · 난수 · 카탈로그 순서를 따르는 부 · 뒤진 가구
        io.value( _encounter ); // 리플렉션 밖 값 — 정의 포인터 ↔ id 가 든 싸움은 자기 `serializeState` 로 싣는다
        if ( io.isReading() && io.isOk() )
        {
            // 칸 사이 검사 — 부 · 가구 수는 카탈로그가 정한다. 잡힌 부의 체력은 0 이고, 나머지는 정의의 최대까지이다. 방과 가구는 있는 것이어야 한다.
            if ( io.validate( _listHidingGhost.size() == _pCatalog->getHidingGhosts().size() && _listSearched.size() == _pCatalog->getFurniture().size() ) == false )
                return;
            for ( size_t booIndex = 0; booIndex < _listHidingGhost.size(); ++booIndex )
            {
                const HidingGhostInstance& boo         = _listHidingGhost[booIndex];
                const bool                 bHpValid    = boo._state == HidingGhostState::Caught ? boo._hp == 0.0f : ( 0.0f < boo._hp && boo._hp <= _pCatalog->getHidingGhosts()[booIndex]._hp );
                const bool                 bPlaceValid = isKnownRoom( boo._room ) && ( boo._furniture.empty() || _pCatalog->findFurniture( boo._furniture ) != nullptr );
                if ( io.validate( bHpValid && bPlaceValid ) == false )
                    return;
            }
            for ( const uint8 bSearched : _listSearched )
            {
                io.validate( bSearched <= SW_TRUE );
            }
            io.validate( isKnownRoom( _currentRoom ) && VectorUtil::findDuplicate( _listRewardedGhost ) == nullptr );
            for ( const uint32 ghostID : _listRewardedGhost )
            {
                const GhostInstance* pGhost = _encounter.findGhost( ghostID );
                io.validate( pGhost != nullptr && pGhost->_state == GhostState::Caught ); // 동전은 잡은 유령만 준다
            }
            for ( const hashed_string& roomID : _listPendingKeyRoom )
            {
                io.validate( _pCatalog->findRoom( roomID ) != nullptr );
            }
            // 잡은 유령 기록은 그 방에 그 유령이 나오는 수까지다. 넘치면 방을 다시 열 때 셀 수 없다.
            for ( const CaughtRoomGhost& caught : _listCaughtRoomGhost )
            {
                const GhostRoomDef* const pRoom = _pCatalog->findRoom( caught._room );
                if ( io.validate( pRoom != nullptr ) == false )
                    return;
                const int32 recordCount = ContainerUtil::countIf( _listCaughtRoomGhost, [&caught]( const CaughtRoomGhost& other )
                { return other._room == caught._room && other._ghost == caught._ghost; } );
                const int32 slotCount   = ContainerUtil::countIf( pRoom->_listGhost, [&caught]( const hashed_string& ghostID )
                { return ghostID == caught._ghost; } );
                io.validate( recordCount <= slotCount );
            }
            _eventBuffer.clear();
            _listGhostEvent.clear();
        }
    }

} // namespace sw
