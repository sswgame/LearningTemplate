#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/GhostHunt/GhostMansion.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Horror/GhostHunt/GhostCatalog.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/LootCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    GhostMansion::GhostMansion()
        : _encounter{}
        , _eventBuffer{}
        , _listGhostEvent{}
        , _pCatalog{ nullptr }
        , _pLoot{ nullptr }
        , _pAreaGraph{ nullptr }
        , _pFlags{ nullptr }
        , _pInventory{ nullptr }
        , _pWallet{ nullptr }
    {
    }

    bool GhostMansion::initialize( const GhostCatalog& catalog, const LootCatalog& loot, AreaGraph& areaGraph, GameFlags& flags, Inventory& inventory, Wallet& wallet, uint32 seed )
    {
        if ( _encounter.initialize( catalog, seed ) == false )
            return false;
        _pCatalog   = &catalog;
        _pLoot      = &loot;
        _pAreaGraph = &areaGraph;
        _pFlags     = &flags;
        _pInventory = &inventory;
        _pWallet    = &wallet;
        _seed       = seed;
        _random.setSeed( GameRandom::deriveSeed( seed, 0xB00B00u ) );
        _eventBuffer.clear();
        _listGhostEvent.clear();
        _currentRoom = hashed_string{};
        _listBoo.clear();
        _listSearched.clear();
        _listPendingKeyRoom.clear();
        _listRewardedGhost.clear();
        for ( const HidingGhostDef& boo : catalog.getBoos() )
        {
            HidingGhostInstance instance;
            instance._room      = boo._room;
            instance._furniture = boo._furniture;
            instance._hp        = boo._hp;
            _listBoo.push_back( instance );
        }
        _listSearched.assign( catalog.getFurniture().size(), SW_FALSE );
        return true;
    }

    int32 GhostMansion::enterRoom( const hashed_string& roomID )
    {
        if ( _pCatalog == nullptr )
            return constant::invalid_index::kInt32;
        grantPendingKeys(); // 방을 옮기는 사이 가방을 비웠을 수 있다
        const GhostRoomDef* pRoom    = _pCatalog->findRoom( roomID );
        const bool          bOnGraph = _pAreaGraph->findArea( roomID ) != nullptr;
        if ( pRoom == nullptr && bOnGraph == false )
            return constant::invalid_index::kInt32;
        if ( bOnGraph )
            (void)_pAreaGraph->enterArea( roomID );
        // 흡입은 틱 사이에 끝나므로, 잡고 바로 나가면 `clear` 가 잡은 이벤트를 지워 동전과 불이 사라졌다.
        collectEncounterEvents();
        _encounter.clear();
        _listRewardedGhost.clear();
        _currentRoom = roomID;
        // 가구 없이 방에 숨은 부는 들어서면 나온다.
        for ( size_t booIndex = 0; booIndex < _listBoo.size(); ++booIndex )
        {
            const HidingGhostInstance& boo              = _listBoo[booIndex];
            const bool                 bBooHiddenInRoom = boo._state == HidingGhostState::Hiding && boo._room == roomID && boo._furniture.empty();
            if ( bBooHiddenInRoom )
                revealBoo( booIndex );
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

        for ( size_t booIndex = 0; booIndex < _listBoo.size(); ++booIndex )
        {
            HidingGhostInstance& boo = _listBoo[booIndex];
            if ( boo._state != HidingGhostState::Revealed )
                continue;
            boo._timer.update( frameTime );
            if ( boo._timer.isActive() == false )
                moveBooAway( booIndex );
        }
    }

    void GhostMansion::collectEncounterEvents()
    {
        _encounter.pollEvents( _listGhostEvent );
        bool bCaughtAny = false;
        for ( const GhostInstance& ghost : _encounter.getGhosts() )
        {
            if ( ghost._state != GhostState::Caught || VectorUtil::contains( _listRewardedGhost, ghost._id ) )
                continue;
            bCaughtAny = true;
            _listRewardedGhost.push_back( ghost._id );
            _listCaughtRoomGhost.push_back( CaughtRoomGhost{ _currentRoom, ghost._pDef->_id } );
            _pWallet->add( _pCatalog->getCurrency(), ghost._pDef->_coins );
            pushEvent( GhostMansionEventKind::CoinsCollected, hashed_string{}, _currentRoom, ghost._pDef->_coins );
        }
        const bool bCleared = bCaughtAny && _encounter.getGhosts().empty() == false && _encounter.countRemaining() == 0;
        if ( bCleared && isRoomLit( _currentRoom ) == false )
            lightRoom( _currentRoom );
    }

    GhostDoorResult GhostMansion::unlockDoor( const hashed_string& doorID )
    {
        const LockDef* pDoor = _pCatalog != nullptr ? _pCatalog->findDoor( doorID ) : nullptr;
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
        pushEvent( GhostMansionEventKind::DoorOpened, doorID );
        return GhostDoorResult::Opened;
    }

    GhostSearchResult GhostMansion::searchFurniture( const hashed_string& furnitureID, GhostSearchMode mode, ItemStackList& outLoot )
    {
        const optional<int32> foundFurniture = findFurnitureIndex( furnitureID );
        if ( foundFurniture.has_value() == false )
            return GhostSearchResult::UnknownFurniture;
        const int32              furnitureIndex = *foundFurniture;
        const GhostFurnitureDef& furniture      = _pCatalog->getFurniture()[static_cast<size_t>( furnitureIndex )];
        const uint8              bAllowed       = mode == GhostSearchMode::Vacuum ? furniture._bVacuum : furniture._bShake;
        if ( bAllowed == SW_FALSE )
            return GhostSearchResult::WrongMode;
        if ( furniture._room != _currentRoom )
            return GhostSearchResult::WrongRoom;
        for ( size_t booIndex = 0; booIndex < _listBoo.size(); ++booIndex )
        {
            const HidingGhostInstance& boo = _listBoo[booIndex];
            if ( boo._state == HidingGhostState::Hiding && boo._furniture == furnitureID )
            {
                revealBoo( booIndex );
                return GhostSearchResult::BooFound;
            }
        }
        if ( _listSearched[static_cast<size_t>( furnitureIndex )] == SW_TRUE )
            return GhostSearchResult::AlreadySearched;
        _listSearched[static_cast<size_t>( furnitureIndex )] = SW_TRUE;
        if ( furniture._lootTable.empty() == false )
        {
            // 가구마다 따로 시드를 내므로, 어느 가구부터 뒤져도 같은 것이 나온다.
            GameRandom random( GameRandom::deriveSeed( _seed, static_cast<uint32>( furnitureID.getHash() ) ) );
            (void)_pLoot->roll( furniture._lootTable, random, outLoot, *_pWallet ); // 동전 줄(`currency`)은 빌린 지갑으로 간다
        }
        return GhostSearchResult::Found;
    }

    bool GhostMansion::damageBoo( const hashed_string& booID, float32 amount )
    {
        const optional<int32> booIndex = _pCatalog != nullptr ? _pCatalog->findBooIndex( booID ) : optional<int32>{};
        if ( booIndex.has_value() == false || static_cast<size_t>( *booIndex ) >= _listBoo.size() )
            return false;
        HidingGhostInstance& boo = _listBoo[static_cast<size_t>( *booIndex )];
        if ( boo._state != HidingGhostState::Revealed || amount <= 0.0f )
            return false;
        if ( DepletingValue::take( boo._hp, amount )._bDepleted == SW_FALSE )
            return false;
        boo._state = HidingGhostState::Caught;
        pushEvent( GhostMansionEventKind::BooCaught, booID, boo._room );
        return true;
    }

    void GhostMansion::pollEvents( vector<GhostMansionEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    void GhostMansion::pollGhostEvents( vector<GhostEvent>& outListEvent )
    {
        outListEvent.insert( outListEvent.end(), _listGhostEvent.begin(), _listGhostEvent.end() );
        _listGhostEvent.clear();
    }

    bool GhostMansion::isRoomLit( const hashed_string& roomID ) const
    {
        const GhostRoomDef* pRoom = _pCatalog != nullptr ? _pCatalog->findRoom( roomID ) : nullptr;
        if ( pRoom == nullptr )
            return true; // 유령이 정해지지 않은 방(복도)은 항상 밝다
        return _pFlags->hasFlag( pRoom->_lightFlag );
    }

    const HidingGhostInstance* GhostMansion::findBoo( const hashed_string& booID ) const
    {
        const optional<int32> booIndex = _pCatalog != nullptr ? _pCatalog->findBooIndex( booID ) : optional<int32>{};
        return booIndex.has_value() && static_cast<size_t>( *booIndex ) < _listBoo.size() ? &_listBoo[static_cast<size_t>( *booIndex )] : nullptr;
    }

    int32 GhostMansion::countCaughtBoos() const
    {
        int32 count = 0;
        for ( const HidingGhostInstance& boo : _listBoo )
        {
            if ( boo._state == HidingGhostState::Caught )
                ++count;
        }
        return count;
    }

    bool GhostMansion::isSearched( const hashed_string& furnitureID ) const
    {
        const optional<int32> furnitureIndex = findFurnitureIndex( furnitureID );
        return furnitureIndex.has_value() && _listSearched[static_cast<size_t>( *furnitureIndex )] == SW_TRUE;
    }

    optional<int32> GhostMansion::findFurnitureIndex( const hashed_string& furnitureID ) const
    {
        if ( _pCatalog == nullptr )
            return nullopt;
        const vector<GhostFurnitureDef>& listFurniture = _pCatalog->getFurniture();
        return VectorUtil::findIndexBy<&GhostFurnitureDef::_id, int32>( listFurniture, furnitureID );
    }

    bool GhostMansion::isKnownRoom( const hashed_string& roomID ) const
    {
        return roomID.empty() || _pCatalog->findRoom( roomID ) != nullptr || _pAreaGraph->findArea( roomID ) != nullptr;
    }

    void GhostMansion::lightRoom( const hashed_string& roomID )
    {
        const GhostRoomDef* pRoom = _pCatalog != nullptr ? _pCatalog->findRoom( roomID ) : nullptr;
        if ( pRoom == nullptr )
            return;
        _pFlags->setFlag( pRoom->_lightFlag, 1 );
        VectorUtil::removeIf( _listCaughtRoomGhost, [&roomID]( const CaughtRoomGhost& caught )
        { return caught._room == roomID; } ); // 밝은 방은 유령을 내지 않는다
        pushEvent( GhostMansionEventKind::RoomLit, roomID, roomID );
        if ( pRoom->_keyReward.empty() )
            return;
        _listPendingKeyRoom.push_back( roomID );
        grantPendingKeys();
    }

    void GhostMansion::grantPendingKeys()
    {
        // 열쇠를 잃으면 그 문을 영영 열 수 없어 진행이 막힌다 - 가방이 차면 맡아 두었다가 자리가 나면 준다.
        for ( size_t index = 0; index < _listPendingKeyRoom.size(); )
        {
            const hashed_string roomID = _listPendingKeyRoom[index];
            const GhostRoomDef* pRoom  = _pCatalog->findRoom( roomID );
            if ( pRoom == nullptr || _pInventory->addItem( pRoom->_keyReward, 1 ) == 0 )
            {
                ++index;
                continue;
            }
            _listPendingKeyRoom.erase( _listPendingKeyRoom.begin() + static_cast<ptrdiff_t>( index ) );
            pushEvent( GhostMansionEventKind::KeyAwarded, pRoom->_keyReward, roomID );
        }
    }

    void GhostMansion::revealBoo( size_t booIndex )
    {
        HidingGhostInstance& boo = _listBoo[booIndex];
        boo._state               = HidingGhostState::Revealed;
        boo._timer.start( _pCatalog->getBoos()[booIndex]._escapeTimeSeconds );
        pushEvent( GhostMansionEventKind::BooRevealed, _pCatalog->getBoos()[booIndex]._id, boo._room );
    }

    void GhostMansion::moveBooAway( size_t booIndex )
    {
        HidingGhostInstance& boo = _listBoo[booIndex];
        // 이웃 방을 찾는다. 유령은 벽을 지나므로 잠긴 문과 일방통행을 가리지 않는다. 연결을 읽은 순서대로이므로 항상 같은 목록이다.
        vector<hashed_string> listNeighbor;
        for ( const AreaLink& link : _pAreaGraph->getLinks() )
        {
            hashed_string other{};
            if ( link._from == boo._room )
                other = link._to;
            else if ( link._to == boo._room )
                other = link._from;
            if ( other.empty() )
                continue;
            bool bListed = false;
            for ( const hashed_string& neighbor : listNeighbor )
            {
                bListed = bListed || neighbor == other;
            }
            if ( bListed == false )
                listNeighbor.push_back( other );
        }
        if ( listNeighbor.empty() == false )
            boo._room = listNeighbor[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( listNeighbor.size() ) - 1 ) )];
        // 새 방의 가구 중 다른 부가 숨지 않은 것 하나에 숨는다. 없으면 방 어딘가에 숨는다.
        vector<hashed_string> listHideout;
        for ( const GhostFurnitureDef& furniture : _pCatalog->getFurniture() )
        {
            if ( ( furniture._room == boo._room ) == false )
                continue;
            bool bTaken = false;
            for ( const HidingGhostInstance& other : _listBoo )
            {
                bTaken = bTaken || ( other._state == HidingGhostState::Hiding && other._furniture == furniture._id );
            }
            if ( bTaken == false )
                listHideout.push_back( furniture._id );
        }
        boo._furniture = listHideout.empty() ? hashed_string{}
                                             : listHideout[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( listHideout.size() ) - 1 ) )];
        boo._state     = HidingGhostState::Hiding;
        boo._timer.clear();
        pushEvent( GhostMansionEventKind::BooEscaped, _pCatalog->getBoos()[booIndex]._id, boo._room );
    }

    void GhostMansion::pushEvent( GhostMansionEventKind type, const hashed_string& id, const hashed_string& room, int32 count )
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
            if ( io.check( _listBoo.size() == _pCatalog->getBoos().size() && _listSearched.size() == _pCatalog->getFurniture().size() ) == false )
                return;
            for ( size_t booIndex = 0; booIndex < _listBoo.size(); ++booIndex )
            {
                const HidingGhostInstance& boo         = _listBoo[booIndex];
                const bool                 bHpValid    = boo._state == HidingGhostState::Caught ? boo._hp == 0.0f : ( 0.0f < boo._hp && boo._hp <= _pCatalog->getBoos()[booIndex]._hp );
                const bool                 bPlaceValid = isKnownRoom( boo._room ) && ( boo._furniture.empty() || _pCatalog->findFurniture( boo._furniture ) != nullptr );
                if ( io.check( bHpValid && bPlaceValid ) == false )
                    return;
            }
            for ( const uint8 bSearched : _listSearched )
            {
                io.check( bSearched <= SW_TRUE );
            }
            io.check( isKnownRoom( _currentRoom ) && VectorUtil::findDuplicate( _listRewardedGhost ) == nullptr );
            for ( const uint32 ghostID : _listRewardedGhost )
            {
                const GhostInstance* pGhost = _encounter.findGhost( ghostID );
                io.check( pGhost != nullptr && pGhost->_state == GhostState::Caught ); // 동전은 잡은 유령만 준다
            }
            for ( const hashed_string& roomID : _listPendingKeyRoom )
            {
                io.check( _pCatalog->findRoom( roomID ) != nullptr );
            }
            // 잡은 유령 기록은 그 방에 그 유령이 나오는 수까지다. 넘치면 방을 다시 열 때 셀 수 없다.
            for ( const CaughtRoomGhost& caught : _listCaughtRoomGhost )
            {
                const GhostRoomDef* const pRoom = _pCatalog->findRoom( caught._room );
                if ( io.check( pRoom != nullptr ) == false )
                    return;
                int32 recordCount = 0;
                for ( const CaughtRoomGhost& other : _listCaughtRoomGhost )
                {
                    recordCount += other._room == caught._room && other._ghost == caught._ghost ? 1 : 0;
                }
                int32 slotCount = 0;
                for ( const hashed_string& ghostID : pRoom->_listGhost )
                {
                    slotCount += ghostID == caught._ghost ? 1 : 0;
                }
                io.check( recordCount <= slotCount );
            }
            _eventBuffer.clear();
            _listGhostEvent.clear();
        }
    }

} // namespace sw
