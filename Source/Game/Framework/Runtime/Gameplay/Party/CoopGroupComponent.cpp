#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/formatString.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Character/Hit/IHittable.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/FollowOwnerAIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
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

            /** @brief 새로 세운 표식 하나가 편성 @p pParty 의 동료에게 내는 명령입니다. */
            static void commandParty( PartyComponent* pParty, const GameObjectManager& manager, MarkKind kind, const float3& position, const GameObjectHandle& target )
            {
                if ( pParty == nullptr )
                    return;
                if ( kind == MarkKind::Move || kind == MarkKind::Item )
                    pParty->sendTo( manager.getWorldOrigin().toAbsolute( position ) );
                else if ( kind == MarkKind::Enemy && target.isValid() )
                    pParty->orderAttack( target );
                else if ( kind == MarkKind::Help )
                    pParty->orderFollow();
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
        setCanEverTick( true );
    }

    void CoopGroupComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        for ( Seat& seat : _listSeat )
        {
            (void)seat._marks.advance( context.getDeltaTime() );
        }
    }

    bool CoopGroupComponent::canTag( const GameObject& object )
    {
        return object.getComponent<AbilitySystemComponent>() != nullptr || object.findInterface<IHittable>() != nullptr;
    }

    bool CoopGroupComponent::isAlly( const GameObject& self, const GameObject& other )
    {
        const AIStimulusSourceComponent* const pSelf  = self.getComponent<AIStimulusSourceComponent>();
        const AIStimulusSourceComponent* const pOther = other.getComponent<AIStimulusSourceComponent>();
        return pSelf != nullptr && pOther != nullptr && isFriendlyTeam( pSelf->getTeam(), pOther->getTeam() );
    }

    bool CoopGroupComponent::placeMark( int32 connectionID, MarkKind kind, const float3& position, const GameObjectHandle& target )
    {
        const GameObjectManager* const pManager   = findManager();
        const optional<uint32>         seat       = findSeatOf( connectionID );
        const bool                     bAuthority = pManager != nullptr && GameplayAuthorityRule::hasAuthority( GameplayAuthority::Server, *pManager );
        const bool                     bKnownKind = kind < MarkKind::Count;
        const bool                     bAccepted  = bAuthority && seat.has_value();
        if ( bAccepted == false || bKnownKind == false )
            return false;
        float3 spot = position;
        if ( target.isValid() )
        {
            const GameObject* const     pTarget = pManager->resolveGameObject( target );
            const SceneComponent* const pScene  = pTarget != nullptr && canTag( *pTarget ) ? pTarget->getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr )
                return false;
            spot = pScene->getWorldPosition();
        }
        const PawnComponent* const  pPawn = CoopGroupComponentInternal::findPawnOf( *pManager, findPlayerHandle( *seat ) );
        const SceneComponent* const pRoot = pPawn != nullptr ? pPawn->findOwnerScene() : nullptr;
        // NaN · 무한은 거리 비교가 거짓이라 함께 걸러진다
        const bool bInReach = pRoot != nullptr && float3::getDistance( pRoot->getWorldPosition(), spot ) <= _markRules._aimDistance;
        if ( bInReach == false )
            return false;
        const MarkResult result = _listSeat[*seat]._marks.place( kind, spot, _markRules, target );
        if ( result == MarkResult::TooSoon )
            return false;
        if ( result == MarkResult::Placed )
            CoopGroupComponentInternal::commandParty( findParty( *seat ), *pManager, kind, spot, target );
        return true;
    }

    void CoopGroupComponent::commandHostParty( MarkKind kind, const float3& position, const GameObjectHandle& target )
    {
        const GameObjectManager* const pManager   = findManager();
        const bool                     bSeatTaken = _listSeat.empty() == false && _listSeat[0]._connectionID != kNoConnection;
        if ( pManager == nullptr || bSeatTaken )
            return;
        CoopGroupComponentInternal::commandParty( findParty( 0 ), *pManager, kind, position, target );
    }

    void CoopGroupComponent::takeOutgoingMarks( vector<CoopMark>& outListMark )
    {
        outListMark = std::move( _listOutgoingMark );
        _listOutgoingMark.clear();
    }

    void CoopGroupComponent::appendSeatMarks( vector<CoopMark>& outListMark ) const
    {
        const GameObjectManager* const pManager = findManager();
        for ( const Seat& seat : _listSeat )
        {
            for ( const Mark& mark : seat._marks.getMarks() )
            {
                const bool bGone = mark._target.isValid() && ( pManager == nullptr || pManager->resolveGameObject( mark._target ) == nullptr );
                if ( bGone == false )
                    outListMark.push_back( CoopMark{ mark._position, mark._kind, mark._target } );
            }
        }
    }

    vector<CoopMark> CoopGroupComponent::gatherMarks() const
    {
        vector<CoopMark> listMark;
        appendSeatMarks( listMark );
        for ( const CoopMark& mark : _listHostMark )
        {
            listMark.push_back( mark );
        }
        return listMark;
    }

    vector<CoopMark> CoopGroupComponent::gatherVisibleMarks() const
    {
        const GameObjectManager* const pManager   = findManager();
        const bool                     bAuthority = pManager != nullptr && GameplayAuthorityRule::hasAuthority( GameplayAuthority::Server, *pManager );
        if ( bAuthority == false )
            return _listReplicatedMark;
        vector<CoopMark> listMark;
        appendSeatMarks( listMark );
        return listMark;
    }

    int32 CoopGroupComponent::countMarks() const
    {
        const GameObjectManager* const pManager   = findManager();
        const bool                     bAuthority = pManager != nullptr && GameplayAuthorityRule::hasAuthority( GameplayAuthority::Server, *pManager );
        return static_cast<int32>( bAuthority ? gatherMarks().size() : _listReplicatedMark.size() );
    }

    bool CoopGroupComponent::markByName( int32 connectionID, const hashed_string& kindName, const hashed_string& targetName )
    {
        const GameObjectManager* const pManager = findManager();
        const optional<MarkKind>       kind     = tryParseEnum<MarkKind>( kindName.c_str() );
        const GameObject* const        pTarget  = pManager != nullptr ? pManager->findGameObjectByName( targetName ) : nullptr;
        const SceneComponent* const    pRoot    = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
        const bool                     bFound   = kind.has_value() && pRoot != nullptr;
        if ( bFound == false )
            return false;
        const bool bTag = *kind == MarkKind::Enemy && canTag( *pTarget );
        return placeMark( connectionID, *kind, pRoot->getWorldPosition(), bTag ? pTarget->getHandle() : GameObjectHandle{} );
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
        Seat& seat                          = _listSeat[*chosen];
        seat._connectionID                  = connectionID;
        seat._principal                     = principal;
        seat._bClaimed                      = true;
        GameObjectManager* const pManager   = findMutableManager();
        const bool               bAuthority = pManager != nullptr && GameplayAuthorityRule::hasAuthority( GameplayAuthority::Server, *pManager );
        if ( bAuthority )
            preparePlayer( *pManager, *chosen, connectionID );
        handOver( *chosen, true );
        if ( bAuthority )
        {
            ensurePawn( *pManager, *chosen );
            shareQuests( *pManager );
        }
        SW_LOG_INFO_ID( "Coop.Joined", "연결 %#이(가) 협동 파티 자리 %#에 앉았습니다", connectionID, *chosen );
        return chosen;
    }

    void CoopGroupComponent::leave( int32 connectionID )
    {
        const optional<uint32> seat = findSeatOf( connectionID );
        if ( seat.has_value() == false )
            return;
        handOver( *seat, false ); // 사람이 쥔 폰을 옮긴 뒤 자리를 비운다
        const GameObjectManager* const   pManager = findManager();
        const GameObject* const          pPlayer  = pManager != nullptr ? pManager->resolveGameObject( findPlayerHandle( *seat ) ) : nullptr;
        RemoteControllerComponent* const pRemote  = pPlayer != nullptr ? pPlayer->getComponent<RemoteControllerComponent>() : nullptr;
        if ( pRemote != nullptr )
            pRemote->clearReceived(); // 떠난 연결의 의도를 되풀이하지 않는다
        _listSeat[*seat]._connectionID = kNoConnection;
        _listSeat[*seat]._marks        = MarkBoard{};
        SW_LOG_INFO_ID( "Coop.Left", "연결 %#이(가) 협동 파티 자리 %#을(를) 비웠습니다", connectionID, *seat );
    }

    void CoopGroupComponent::handOver( uint32 seat, bool bToPlayer )
    {
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr )
            return;
        const CoopSeatDef&      def    = _listSeatDef[seat];
        const GameObjectHandle  player = findPlayerHandle( seat );
        const GameObjectHandle  source = bToPlayer ? def._aiController : player;
        const GameObjectHandle  target = bToPlayer ? player : def._aiController;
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
            const PawnComponent* const pLeader = CoopGroupComponentInternal::findPawnOf( *pManager, findPlayerHandle( other ) );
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
        const GameObject* const pPlayer = pManager->resolveGameObject( findPlayerHandle( seat ) );
        return pPlayer != nullptr ? pPlayer->getComponent<PartyComponent>() : nullptr;
    }

    bool CoopGroupComponent::executeFrom( int32 connectionID, const PartyCommand& command )
    {
        const optional<uint32> seat   = findSeatOf( connectionID );
        PartyComponent* const  pParty = seat.has_value() ? findParty( *seat ) : nullptr;
        return pParty != nullptr && pParty->execute( command );
    }

    GameObjectHandle CoopGroupComponent::findPlayerHandle( uint32 seat ) const
    {
        if ( seat >= getSeatCount() )
            return GameObjectHandle{};
        if ( _listSeatDef[seat]._player.isValid() )
            return _listSeatDef[seat]._player;
        return seat < _listSeat.size() ? _listSeat[seat]._spawnedPlayer : GameObjectHandle{};
    }

    GameObjectHandle CoopGroupComponent::findControllerOf( uint32 seat ) const
    {
        const bool bHuman = seat < _listSeat.size() && _listSeat[seat]._connectionID != kNoConnection;
        return bHuman ? findPlayerHandle( seat ) : _listSeatDef[seat]._aiController;
    }

    void CoopGroupComponent::preparePlayer( GameObjectManager& manager, uint32 seat, int32 connectionID )
    {
        GameObject* pPlayer = manager.resolveGameObject( findPlayerHandle( seat ) );
        if ( pPlayer == nullptr )
        {
            if ( _playerPrefab.path().empty() )
                return; // 씬의 플레이어 오브젝트만 쓰는 배치
            fixed_string<constant::buffer::kMax32> name;
            formatstring( name, "CoopPlayer%#", seat );
            pPlayer = PrefabCache::spawnInScene( manager, _playerPrefab.path(), SpawnLifetime::Persistent, name.c_str() );
            if ( pPlayer == nullptr )
            {
                SW_LOG_ERROR_ID( "Coop.PlayerNotSpawned", "협동 파티 자리 %#의 플레이어 프리팹 '%#' 을 세우지 못했습니다", seat, _playerPrefab.path().c_str() );
                return;
            }
            pPlayer->setTransient( true ); // 존재는 연결이 정한다(세이브 · 스냅샷에 싣지 않는다)
            _listSeat[seat]._spawnedPlayer = pPlayer->getHandle();
            openPlayerState( manager, *pPlayer );
        }
        RemoteControllerComponent* const pRemote = pPlayer->getComponent<RemoteControllerComponent>();
        if ( pRemote != nullptr )
            pRemote->transferToConnection( connectionID ); // 돌아온 사람 또는 새 연결이 맡는다
        else if ( pPlayer->getComponent<ControllerComponent>() == nullptr )
            (void)RemoteControllerComponent::attachForConnection( *pPlayer, connectionID ); // 거절하면 까닭을 남긴다
    }

    void CoopGroupComponent::openPlayerState( const GameObjectManager& manager, const GameObject& player ) const
    {
        QuestLogComponent* const  pQuestLog = player.getComponent<QuestLogComponent>();
        InventoryComponent* const pBag      = player.getComponent<InventoryComponent>();
        for ( uint32 seat = 0; seat < getSeatCount(); ++seat )
        {
            const GameObject* const pOther = manager.resolveGameObject( findPlayerHandle( seat ) );
            if ( pOther == nullptr || pOther == &player )
                continue;
            const QuestLogComponent* const  pOtherLog  = pOther->getComponent<QuestLogComponent>();
            const InventoryComponent* const pOtherBag  = pOther->getComponent<InventoryComponent>();
            const bool                      bLogWaits  = pQuestLog != nullptr && pQuestLog->isOpen() == false;
            const bool                      bBagWaits  = pBag != nullptr && pBag->isOpen() == false;
            const bool                      bLogSource = pOtherLog != nullptr && pOtherLog->isOpen();
            const bool                      bBagSource = pOtherBag != nullptr && pOtherBag->isOpen();
            if ( bLogWaits && bLogSource )
                (void)pQuestLog->initializeLike( *pOtherLog );
            if ( bBagWaits && bBagSource )
                (void)pBag->initializeLike( *pOtherBag );
        }
        const bool bLogClosed = pQuestLog != nullptr && pQuestLog->isOpen() == false;
        const bool bBagClosed = pBag != nullptr && pBag->isOpen() == false;
        if ( bLogClosed || bBagClosed )
            SW_LOG_ERROR_ID( "Coop.PlayerStateNotOpened", "'%#' 의 일지 · 가방을 열지 못했습니다 - 먼저 열린 자리의 플레이어가 없습니다", player.getName().c_str() );
    }

    void CoopGroupComponent::shareQuests( const GameObjectManager& manager ) const
    {
        vector<QuestLogComponent*> listLog;
        for ( uint32 seat = 0; seat < static_cast<uint32>( _listSeat.size() ); ++seat )
        {
            if ( _listSeat[seat]._connectionID == kNoConnection )
                continue;
            const GameObject* const  pPlayer = manager.resolveGameObject( findPlayerHandle( seat ) );
            QuestLogComponent* const pLog    = pPlayer != nullptr ? pPlayer->getComponent<QuestLogComponent>() : nullptr;
            if ( pLog != nullptr && pLog->isOpen() )
                listLog.push_back( pLog );
        }
        if ( listLog.size() < 2 )
            return;
        for ( const hashed_string& questID : _listSharedQuest )
        {
            for ( QuestLogComponent* const pLog : listLog )
            {
                QuestLog& log = pLog->requireQuestLog();
                if ( log.getStatus( questID ) != QuestStatus::NotStarted )
                    continue;
                bool bCopied = false;
                for ( const QuestLogComponent* const pOther : listLog )
                {
                    if ( pOther != pLog && log.copyProgressFrom( pOther->requireQuestLog(), questID ) )
                    {
                        bCopied = true;
                        break;
                    }
                }
                if ( bCopied == false && log.start( questID, 1 ) != QuestStartResult::Ok )
                    SW_LOG_ERROR_ID( "Coop.SharedQuestNotStarted", "협동 파티가 함께 하는 퀘스트 '%#' 을 받지 못했습니다", questID.c_str() );
            }
        }
    }

    void CoopGroupComponent::ensurePawn( GameObjectManager& manager, uint32 seat )
    {
        const GameObject* const    pPlayer     = manager.resolveGameObject( findPlayerHandle( seat ) );
        ControllerComponent* const pController = pPlayer != nullptr ? pPlayer->getComponent<ControllerComponent>() : nullptr;
        const bool                 bNeedsPawn  = pController != nullptr && pController->findPawn() == nullptr;
        if ( bNeedsPawn == false || _pawnPrefab.path().empty() )
            return;
        fixed_string<constant::buffer::kMax32> name;
        formatstring( name, "CoopPawn%#", seat );
        GameObject* const    pObject = PrefabCache::spawnInScene( manager, _pawnPrefab.path(), SpawnLifetime::Persistent, name.c_str() );
        PawnComponent* const pPawn   = pObject != nullptr ? pObject->getComponent<PawnComponent>() : nullptr;
        if ( pPawn == nullptr )
        {
            SW_LOG_ERROR_ID( "Coop.PawnNotSpawned", "협동 파티 폰 프리팹 '%#' 을 세우지 못했거나 PawnComponent 가 없습니다", _pawnPrefab.path().c_str() );
            if ( pObject != nullptr )
                manager.destroyGameObject( pObject );
            return;
        }
        pObject->setTransient( true );
        SceneComponent* const       pRoot        = pObject->getPrimarySceneComponent();
        const GameObject* const     pStartObject = manager.resolveGameObject( _pawnStart );
        const SceneComponent* const pStart       = ( pStartObject != nullptr ? *pStartObject : getOwner() ).getPrimarySceneComponent();
        if ( pRoot != nullptr && pStart != nullptr )
            pRoot->setWorldPosition( pStart->getWorldPosition() );
        pController->possess( *pPawn );
    }

    bool CoopGroupComponent::useByConnection( int32 connectionID, const hashed_string& targetName )
    {
        GameObjectManager* const         pManager    = findMutableManager();
        const optional<uint32>           seat        = findSeatOf( connectionID );
        const GameObject* const          pPlayer     = pManager != nullptr && seat.has_value() ? pManager->resolveGameObject( findPlayerHandle( *seat ) ) : nullptr;
        const ControllerComponent* const pController = pPlayer != nullptr ? pPlayer->getComponent<ControllerComponent>() : nullptr;
        const PawnComponent* const       pPawn       = pController != nullptr ? pController->findPawn() : nullptr;
        const GameObject* const          pTarget     = pPawn != nullptr ? pManager->findGameObjectByName( targetName ) : nullptr;
        InteractableComponent* const     pUsable     = pTarget != nullptr ? pTarget->getComponent<InteractableComponent>() : nullptr;
        const InteractionDef* const      pDef        = pUsable != nullptr ? pUsable->getDefinition() : nullptr;
        const SceneComponent* const      pFrom       = pDef != nullptr ? pPawn->findOwnerScene() : nullptr;
        const SceneComponent* const      pTo         = pFrom != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
        const bool                       bInside     = pTo != nullptr && float3::getDistance( pFrom->getWorldPosition(), pTo->getWorldPosition() ) <= pDef->_maxDistance;
        if ( bInside == false )
            return false;
        pUsable->completeInteraction( pPawn->getOwner() );
        return true;
    }

    bool CoopGroupComponent::canGrantLoot() const
    {
        const GameObjectManager* const pManager = findManager();
        return _lootRule == CoopLootRule::Collector || pManager == nullptr || GameplayAuthorityRule::hasAuthority( GameplayAuthority::Server, *pManager );
    }

    optional<uint32> CoopGroupComponent::findSeatOfController( const GameObject& object ) const
    {
        const GameObjectHandle handle = object.getHandle();
        for ( uint32 index = 0; index < getSeatCount(); ++index )
        {
            if ( findPlayerHandle( index ) == handle || _listSeatDef[index]._aiController == handle )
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
        // 빈 자리의 플레이어 오브젝트가 폰을 쥐고 있어도 세지 않는다 - 지금 그 자리를 쥔 조종자(`findControllerOf`)만 센다
        const bool bHolding  = instigatorSeat.has_value() && findControllerOf( *instigatorSeat ) == pController->getHandle();
        const bool bSameSide = ownerSeat.has_value() && bHolding && *ownerSeat != *instigatorSeat;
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
            const GameObject* const pPlayer = pManager->resolveGameObject( findPlayerHandle( index ) );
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
        return *listEligible[_lootCursor % static_cast<uint32>( count )];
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
