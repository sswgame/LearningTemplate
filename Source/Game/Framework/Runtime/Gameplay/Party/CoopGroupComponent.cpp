#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/FollowOwnerAIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        struct CoopGroupComponentInternal
        {
            static PawnComponent* findPawnOf( const GameObjectManager& manager, const GameObjectHandle& controllerObject )
            {
                const GameObject* const          pObject     = manager.resolveGameObject( controllerObject );
                const ControllerComponent* const pController = pObject != nullptr ? pObject->getComponent<ControllerComponent>() : nullptr;
                return pController != nullptr ? pController->findPawn() : nullptr;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    CoopGroupComponent::CoopGroupComponent( GameObject& owner )
        : Component{ owner }
        , _bSeeded{ SW_FALSE }
    {
    }

    CoopGroupComponent* CoopGroupComponent::find( const GameObjectManager& manager )
    {
        for ( CoopGroupComponent* pGroup : manager.getComponentRegistry().getAll<CoopGroupComponent>() )
        {
            return pGroup;
        }
        return nullptr;
    }

    void CoopGroupComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _listSeatDef.size() > kMaxSeat )
            SW_LOG_ERROR_ID( "Coop.TooManySeats", "협동 파티 자리가 %#개라 %#개까지만 씁니다", static_cast<uint32>( _listSeatDef.size() ), kMaxSeat );
    }

    void CoopGroupComponent::ensureSeats()
    {
        if ( _listSeat.size() != getSeatCount() )
            _listSeat.resize( getSeatCount() );
    }

    void CoopGroupComponent::ensureSeeded()
    {
        if ( _bSeeded == SW_TRUE )
            return;
        _bSeeded = SW_TRUE;
        _random.setSeed( _lootSeed );
    }

    optional<uint32> CoopGroupComponent::join( int32 connectionID, uint64 principal )
    {
        if ( connectionID < 0 )
            return nullopt;
        ensureSeats();
        const optional<uint32> seated = findSeatOf( connectionID );
        if ( seated.has_value() )
            return seated;
        optional<uint32> own;
        optional<uint32> fresh;
        optional<uint32> open;
        for ( uint32 index = 0; index < static_cast<uint32>( _listSeat.size() ); ++index )
        {
            const Seat& seat = _listSeat[index];
            if ( seat._connectionID != kNoConnection )
                continue;
            const bool bOwnSeat = principal != 0 && seat._principal == principal;
            if ( bOwnSeat && own.has_value() == false )
                own = index;
            if ( seat._bClaimed == false && fresh.has_value() == false )
                fresh = index;
            if ( open.has_value() == false )
                open = index;
        }
        const optional<uint32> chosen = own.has_value() ? own : ( fresh.has_value() ? fresh : open );
        if ( chosen.has_value() == false )
            return nullopt;
        Seat& seat         = _listSeat[*chosen];
        seat._connectionID = connectionID;
        seat._principal    = principal;
        seat._bClaimed     = true;
        handOver( *chosen, true );
        SW_LOG_INFO_ID( "Coop.Joined", "연결 %#이(가) 협동 파티 자리 %#에 앉았습니다", connectionID, *chosen );
        return chosen;
    }

    void CoopGroupComponent::leave( int32 connectionID )
    {
        const optional<uint32> seat = findSeatOf( connectionID );
        if ( seat.has_value() == false )
            return;
        handOver( *seat, false ); // 사람이 쥔 폰을 옮긴 뒤 자리를 비운다
        _listSeat[*seat]._connectionID = kNoConnection;
        SW_LOG_INFO_ID( "Coop.Left", "연결 %#이(가) 협동 파티 자리 %#을(를) 비웠습니다", connectionID, *seat );
    }

    void CoopGroupComponent::handOver( uint32 seat, bool bToPlayer )
    {
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr )
            return;
        const CoopSeatDef&      def    = _listSeatDef[seat];
        const GameObjectHandle& source = bToPlayer ? def._aiController : def._player;
        const GameObjectHandle& target = bToPlayer ? def._player : def._aiController;
        PawnComponent* const    pPawn  = CoopGroupComponentInternal::findPawnOf( *pManager, source );
        const GameObject* const pNext  = pManager->resolveGameObject( target );
        if ( pPawn == nullptr || pNext == nullptr )
            return; // 폰이 없거나 대신 조종할 것이 없는 자리(가방 · 일지만 있다)
        ControllerComponent* const pController = pNext->getComponent<ControllerComponent>();
        if ( pController == nullptr )
            return;
        pController->possess( *pPawn );
        FollowOwnerAIControllerComponent* const pFollower = bToPlayer ? nullptr : pNext->getComponent<FollowOwnerAIControllerComponent>();
        if ( pFollower == nullptr )
            return;
        // 대신 조종하는 AI 는 남은 사람을 따라간다(레프트 4 데드의 봇)
        for ( uint32 other = 0; other < static_cast<uint32>( _listSeat.size() ); ++other )
        {
            const bool bOtherHuman = other != seat && _listSeat[other]._connectionID != kNoConnection;
            if ( bOtherHuman == false )
                continue;
            const PawnComponent* const pLeader = CoopGroupComponentInternal::findPawnOf( *pManager, _listSeatDef[other]._player );
            if ( pLeader != nullptr )
                pFollower->setOwnerObject( pLeader->getOwner().getHandle() );
            return;
        }
    }

    optional<uint32> CoopGroupComponent::findSeatOf( int32 connectionID ) const
    {
        for ( uint32 index = 0; index < static_cast<uint32>( _listSeat.size() ); ++index )
        {
            if ( connectionID >= 0 && _listSeat[index]._connectionID == connectionID )
                return index;
        }
        return nullopt;
    }

    PartyComponent* CoopGroupComponent::findParty( uint32 seat ) const
    {
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr || seat >= getSeatCount() )
            return nullptr;
        const GameObject* const pPlayer = pManager->resolveGameObject( _listSeatDef[seat]._player );
        return pPlayer != nullptr ? pPlayer->getComponent<PartyComponent>() : nullptr;
    }

    bool CoopGroupComponent::executeFrom( int32 connectionID, const PartyCommand& command )
    {
        const optional<uint32> seat   = findSeatOf( connectionID );
        PartyComponent* const  pParty = seat.has_value() ? findParty( *seat ) : nullptr;
        return pParty != nullptr && pParty->execute( command );
    }

    const GameObjectHandle& CoopGroupComponent::findControllerOf( uint32 seat ) const
    {
        const bool bHuman = seat < _listSeat.size() && _listSeat[seat]._connectionID != kNoConnection;
        return bHuman ? _listSeatDef[seat]._player : _listSeatDef[seat]._aiController;
    }

    optional<uint32> CoopGroupComponent::findSeatOfController( const GameObject& object ) const
    {
        const GameObjectHandle handle = object.getHandle();
        for ( uint32 index = 0; index < getSeatCount(); ++index )
        {
            if ( _listSeatDef[index]._player == handle || _listSeatDef[index]._aiController == handle )
                return index;
        }
        return nullopt;
    }

    bool CoopGroupComponent::isSharedCredit( const GameObject& logOwner, const GameObject& pawnObject ) const
    {
        const GameObjectManager* const pManager    = findManager();
        const GameObject* const        pController = pManager != nullptr ? PawnComponent::findControllerObject( *pManager, pawnObject ) : nullptr;
        if ( pController == nullptr )
            return false;
        const optional<uint32> ownerSeat      = findSeatOfController( logOwner );
        const optional<uint32> instigatorSeat = findSeatOfController( *pController );
        const bool             bSameSide      = ownerSeat.has_value() && instigatorSeat.has_value() && *ownerSeat != *instigatorSeat;
        if ( bSameSide == false )
            return false;
        if ( _questShareRange <= 0.0f )
            return true;
        const PawnComponent* const  pOwnerPawn = CoopGroupComponentInternal::findPawnOf( *pManager, findControllerOf( *ownerSeat ) );
        const SceneComponent* const pOwnerRoot = pOwnerPawn != nullptr ? pOwnerPawn->findOwnerScene() : nullptr;
        const SceneComponent* const pPawnRoot  = pawnObject.getPrimarySceneComponent();
        const bool                  bPlaced    = pOwnerRoot != nullptr && pPawnRoot != nullptr;
        return bPlaced && float3::getDistance( pOwnerRoot->getWorldPosition(), pPawnRoot->getWorldPosition() ) <= _questShareRange;
    }

    const GameObject& CoopGroupComponent::chooseLootRecipient( const GameObject& collector )
    {
        const GameObjectManager* const pManager = findManager();
        const bool                     bDecides = pManager != nullptr && GameplayAuthorityRule::hasAuthority( GameplayAuthority::Server, *pManager );
        if ( bDecides == false || _lootRule == CoopLootRule::Collector )
            return collector;
        const GameObject* const pController = PawnComponent::findControllerObject( *pManager, collector );
        const bool              bMember     = findSeatOfController( collector ).has_value() || ( pController != nullptr && findSeatOfController( *pController ).has_value() );
        if ( bMember == false )
            return collector;
        vector<const GameObject*> listEligible;
        for ( uint32 index = 0; index < static_cast<uint32>( _listSeat.size() ); ++index )
        {
            if ( _listSeat[index]._connectionID == kNoConnection )
                continue;
            const GameObject* const pPlayer = pManager->resolveGameObject( _listSeatDef[index]._player );
            if ( pPlayer != nullptr )
                listEligible.push_back( pPlayer );
        }
        const int32 count = static_cast<int32>( listEligible.size() );
        if ( count < 2 )
            return collector;
        if ( _lootRule == CoopLootRule::Roll )
        {
            ensureSeeded();
            return *listEligible[static_cast<size_t>( _random.nextInt( 0, count - 1 ) )];
        }
        const GameObject& chosen = *listEligible[_lootCursor % static_cast<uint32>( count )];
        ++_lootCursor;
        return chosen;
    }

    int32 CoopGroupComponent::getHumanCount() const
    {
        int32 count = 0;
        for ( const Seat& seat : _listSeat )
        {
            count += seat._connectionID != kNoConnection ? 1 : 0;
        }
        return count;
    }
} // namespace sw
