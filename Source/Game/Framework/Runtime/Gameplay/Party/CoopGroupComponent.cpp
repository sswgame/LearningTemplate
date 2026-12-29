#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/FormatString.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Character/Hit/IHittable.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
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
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/RaisingComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        struct CoopGroupComponentInternal
        {
            static constexpr float32 kPawnSpacing = 0.8f; ///< 자리마다 폰을 x 로 비켜 세운다(m, 캡슐이 겹치지 않는 폭)

            static bool isServerWorld( const GameObjectManager* pManager )
            {
                return pManager != nullptr && GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager );
            }

            /** @brief @p object 의 조종자입니다. 원격 조종자가 있으면 그것입니다 — 씬의 플레이어 오브젝트는 로컬 조종자와 함께 든다. */
            static ControllerComponent* findController( const GameObject& object )
            {
                RemoteControllerComponent* const pRemote = object.getComponent<RemoteControllerComponent>();
                return pRemote != nullptr ? static_cast<ControllerComponent*>( pRemote ) : object.getComponent<ControllerComponent>();
            }

            static PawnComponent* findPawnOf( const GameObjectManager& manager, const GameObjectHandle& controllerObject )
            {
                const GameObject* const          pObject     = manager.resolveGameObject( controllerObject );
                const ControllerComponent* const pController = pObject != nullptr ? findController( *pObject ) : nullptr;
                return pController != nullptr ? pController->findPawn() : nullptr;
            }

            /** @brief 새로 세운 표식 하나가 편성 @p pParty 의 동료에게 내는 명령입니다. */
            static void commandParty( PartyComponent* pParty, const GameObjectManager& manager, PingType type, const float3& position, const GameObjectHandle& target )
            {
                if ( pParty == nullptr )
                    return;
                if ( type == PingType::Move || type == PingType::Item )
                    pParty->sendTo( manager.getWorldOrigin().toAbsolute( position ) );
                else if ( type == PingType::Enemy && target.isValid() )
                    pParty->orderAttack( target );
                else if ( type == PingType::Help )
                    pParty->orderFollow();
            }
        };
    } // namespace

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
        return pSelf != nullptr && pOther != nullptr && TeamAttitudeInfo::isFriendlyTeam( pSelf->getTeam(), pOther->getTeam() );
    }

    bool CoopGroupComponent::placePing( int32 connectionID, PingType type, const float3& position, const GameObjectHandle& target )
    {
        const GameObjectManager* const pManager   = findManager();
        const optional<uint32>         seat       = findSeatOf( connectionID );
        const bool                     bAuthority = CoopGroupComponentInternal::isServerWorld( pManager );
        const bool                     bKnownType = type < PingType::Count;
        const bool                     bAccepted  = bAuthority && seat.has_value();
        if ( bAccepted == false || bKnownType == false )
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
        const MarkResult result = _listSeat[*seat]._marks.place( type, spot, _markRules, target );
        if ( result == MarkResult::TooSoon )
            return false;
        if ( result == MarkResult::Placed )
            CoopGroupComponentInternal::commandParty( findParty( *seat ), *pManager, type, spot, target );
        return true;
    }

    void CoopGroupComponent::commandHostParty( PingType type, const float3& position, const GameObjectHandle& target )
    {
        const GameObjectManager* const pManager   = findManager();
        const int32                    holder     = _listSeat.empty() ? kNoConnection : _listSeat[0]._connectionID;
        const bool                     bSeatTaken = holder != kNoConnection && holder != kHostConnection;
        if ( pManager == nullptr || bSeatTaken )
            return;
        CoopGroupComponentInternal::commandParty( findParty( 0 ), *pManager, type, position, target );
    }

    void CoopGroupComponent::takeOutgoingMarks( vector<CoopPing>& outListMark )
    {
        outListMark = std::move( _listOutgoingMark );
        _listOutgoingMark.clear();
    }

    void CoopGroupComponent::appendSeatMarks( vector<CoopPing>& outListMark ) const
    {
        const GameObjectManager* const pManager = findManager();
        for ( const Seat& seat : _listSeat )
        {
            for ( const PingBoard::Mark& mark : seat._marks.getMarks() )
            {
                const bool bGone = mark._target.isValid() && ( pManager == nullptr || pManager->resolveGameObject( mark._target ) == nullptr );
                if ( bGone == false )
                    outListMark.push_back( CoopPing{ mark._position, mark._type, mark._target } );
            }
        }
    }

    vector<CoopPing> CoopGroupComponent::collectMarks() const
    {
        vector<CoopPing> listMark;
        appendSeatMarks( listMark );
        for ( const CoopPing& mark : _listHostMark )
        {
            listMark.push_back( mark );
        }
        return listMark;
    }

    vector<CoopPing> CoopGroupComponent::collectVisibleMarks() const
    {
        if ( CoopGroupComponentInternal::isServerWorld( findManager() ) == false )
            return _listReplicatedMark;
        vector<CoopPing> listMark;
        appendSeatMarks( listMark );
        return listMark;
    }

    int32 CoopGroupComponent::countMarks() const
    {
        const bool bAuthority = CoopGroupComponentInternal::isServerWorld( findManager() );
        return static_cast<int32>( bAuthority ? collectMarks().size() : _listReplicatedMark.size() );
    }

    bool CoopGroupComponent::markByName( int32 connectionID, const hashed_string& typeName, const hashed_string& targetName )
    {
        const GameObjectManager* const pManager = findManager();
        const optional<PingType>       type     = EnumNameCache::tryParseEnum<PingType>( typeName.c_str() );
        const GameObject* const        pTarget  = pManager != nullptr ? pManager->findGameObjectByName( targetName ) : nullptr;
        const SceneComponent* const    pRoot    = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
        const bool                     bFound   = type.has_value() && pRoot != nullptr;
        if ( bFound == false )
            return false;
        const bool bTag = *type == PingType::Enemy && canTag( *pTarget );
        return placePing( connectionID, *type, pRoot->getWorldPosition(), bTag ? pTarget->getHandle() : GameObjectHandle{} );
    }

    CoopGroupComponent* CoopGroupComponent::find( const GameObjectManager& manager )
    {
        for ( CoopGroupComponent* pGroup : manager.getComponentRegistry().getAll<CoopGroupComponent>() )
        {
            return pGroup;
        }
        return nullptr;
    }

    hashed_string CoopGroupComponent::makePawnName( uint32 seat )
    {
        fixed_string<constant::buffer::kMax32> name;
        formatstring( name, "CoopPawn%#", seat );
        return hashed_string( name.c_str() );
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
        if ( _listSeatSave.size() != getSeatCount() ) // 세이브에서 온 목록은 자리 수가 다를 수 있다
            _listSeatSave.resize( getSeatCount() );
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
        optional<uint32> seated = findSeatOf( connectionID );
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
            const uint64 owner    = _listSeatSave[index]._principal;
            const bool   bOwnSeat = principal != 0 && owner == principal;
            const bool   bUnused  = seat._bClaimed == false && owner == 0;
            if ( bOwnSeat && own.has_value() == false )
                own = index;
            if ( bUnused && fresh.has_value() == false )
                fresh = index;
            if ( open.has_value() == false )
                open = index;
        }
        optional<uint32> chosen = own.has_value() ? own : ( fresh.has_value() ? fresh : open );
        if ( chosen.has_value() == false )
            return nullopt;
        occupySeat( *chosen, connectionID, principal );
        SW_LOG_INFO_ID( "Coop.Joined", "연결 %#이(가) 협동 파티 자리 %#에 앉았습니다", connectionID, *chosen );
        return chosen;
    }

    bool CoopGroupComponent::joinHost()
    {
        // 접속이 세운 플레이어 오브젝트(`_spawnedPlayer`)는 이 기계의 것이 아니라 씬에 적은 것만 본다
        const GameObjectManager* const pManager = findManager();
        const bool                     bPlayer  = pManager != nullptr && getSeatCount() > 0 && pManager->resolveGameObject( _listSeatDef[0]._player ) != nullptr;
        if ( bPlayer == false )
            return false; // 이 기계의 플레이어가 자리의 것이 아닌 배치다
        ensureSeats();
        if ( _listSeat[0]._connectionID == kHostConnection )
            return true;
        if ( _listSeat[0]._connectionID != kNoConnection )
            return false;
        occupySeat( 0, kHostConnection, 0 );
        SW_LOG_INFO_ID( "Coop.HostJoined", "호스트가 협동 파티 자리 0에 앉았습니다" );
        return true;
    }

    void CoopGroupComponent::occupySeat( uint32 seat, int32 connectionID, uint64 principal )
    {
        _listSeat[seat]._connectionID       = connectionID;
        _listSeat[seat]._bClaimed           = true;
        _listSeatSave[seat]._principal      = principal;
        GameObjectManager* const pManager   = findMutableManager();
        const bool               bAuthority = CoopGroupComponentInternal::isServerWorld( pManager );
        if ( bAuthority && connectionID != kHostConnection )
            preparePlayer( *pManager, seat, connectionID ); // 호스트는 씬의 플레이어 조종자로 바로 조종한다
        handOver( seat, true );
        if ( bAuthority )
        {
            ensurePawn( *pManager, seat );
            shareQuests( *pManager );
        }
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
        _listSeat[*seat]._marks        = PingBoard{};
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
        ControllerComponent* const pController = CoopGroupComponentInternal::findController( *pNext );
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

    RaisingComponent* CoopGroupComponent::findRaising( uint32 seat ) const
    {
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pPlayer  = pManager != nullptr ? pManager->resolveGameObject( findPlayerHandle( seat ) ) : nullptr;
        return pPlayer != nullptr ? pPlayer->getComponent<RaisingComponent>() : nullptr;
    }

    bool CoopGroupComponent::executeFrom( int32 connectionID, const PartyCommand& command ) const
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
        return seat < _listSeatSave.size() ? _listSeatSave[seat]._spawnedPlayer : GameObjectHandle{};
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
            _listSeatSave[seat]._spawnedPlayer = pPlayer->getHandle();
        }
        if ( _listSeatDef[seat]._player.isValid() == false )
            openPlayerState( manager, *pPlayer ); // 되살린 플레이어의 보관 중인 세이브 바이트도 여기서 적용된다
        RemoteControllerComponent* const pRemote = pPlayer->getComponent<RemoteControllerComponent>();
        if ( pRemote != nullptr )
        {
            pRemote->transferToConnection( connectionID ); // 돌아온 사람 또는 새 연결이 맡는다
            return;
        }
        // 넷 서버에서는 씬의 플레이어 오브젝트(로컬 조종자가 든)에도 원격 조종자를 단다 — 없으면 그 자리 연결의 입력이 폰에 닿지 않는다.
        const SceneNetContextSubsystem& link       = manager.getSubsystem<SceneNetContextSubsystem>();
        const bool                      bNetServer = link.isBound() && link.get()._role == NetPeerRole::Server;
        if ( pPlayer->getComponent<ControllerComponent>() != nullptr && bNetServer == false )
            return;
        RemoteControllerComponent* const pAttached = RemoteControllerComponent::attachForConnection( *pPlayer, connectionID ); // 거절하면 까닭을 남긴다
        if ( pAttached != nullptr )
            pAttached->setTransient( true ); // 연결이 정하는 것이라 저장하지 않는다
    }

    PawnComponent* CoopGroupComponent::findPawn( uint32 seat ) const
    {
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr || seat >= getSeatCount() )
            return nullptr;
        PawnComponent* const pPawn = CoopGroupComponentInternal::findPawnOf( *pManager, findControllerOf( seat ) );
        if ( pPawn != nullptr )
            return pPawn;
        // 대신 조종할 것이 없는 빈 자리의 폰은 떠난 연결의 원격 조종자가 계속 쥔다(서버에 서 있으니 클라이언트에도 보인다)
        const RemoteControllerComponent* const pRemote = findRemoteController( seat );
        return pRemote != nullptr ? pRemote->findPawn() : nullptr;
    }

    RemoteControllerComponent* CoopGroupComponent::findRemoteController( uint32 seat ) const
    {
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pPlayer  = pManager != nullptr ? pManager->resolveGameObject( findPlayerHandle( seat ) ) : nullptr;
        return pPlayer != nullptr ? pPlayer->getComponent<RemoteControllerComponent>() : nullptr;
    }

    void CoopGroupComponent::openPlayerState( const GameObjectManager& manager, const GameObject& player ) const
    {
        QuestLogComponent* const   pQuestLog   = player.getComponent<QuestLogComponent>();
        InventoryComponent* const  pBag        = player.getComponent<InventoryComponent>();
        ReputationComponent* const pReputation = player.getComponent<ReputationComponent>();
        RaisingComponent* const    pRaising    = player.getComponent<RaisingComponent>();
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
            const ReputationComponent* const pOtherReputation  = pOther->getComponent<ReputationComponent>();
            const RaisingComponent* const    pOtherRaising     = pOther->getComponent<RaisingComponent>();
            const bool                       bReputationWaits  = pReputation != nullptr && pReputation->isOpen() == false;
            const bool                       bReputationSource = pOtherReputation != nullptr && pOtherReputation->isOpen();
            const bool                       bRaisingWaits     = pRaising != nullptr && pRaising->getActivities().empty();
            if ( bReputationWaits && bReputationSource )
                (void)pReputation->initializeLike( *pOtherReputation );
            if ( bRaisingWaits && pOtherRaising != nullptr )
                pRaising->initializeLike( *pOtherRaising );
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
        ControllerComponent* const pController = pPlayer != nullptr ? CoopGroupComponentInternal::findController( *pPlayer ) : nullptr;
        const bool                 bNeedsPawn  = pController != nullptr && pController->findPawn() == nullptr;
        if ( bNeedsPawn == false || _pawnPrefab.path().empty() )
            return;
        GameObject* const    pObject = PrefabCache::spawnInScene( manager, _pawnPrefab.path(), SpawnLifetime::Persistent, makePawnName( seat ).c_str() );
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
            pRoot->teleportTo( pStart->getWorldPosition() + float3{ CoopGroupComponentInternal::kPawnSpacing * static_cast<float32>( seat ), 0.0f, 0.0f } );
        pController->possess( *pPawn );
    }

    bool CoopGroupComponent::useByConnection( int32 connectionID, const hashed_string& targetName )
    {
        GameObjectManager* const     pManager = findMutableManager();
        const optional<uint32>       seat     = findSeatOf( connectionID );
        const bool                   bSeated  = pManager != nullptr && seat.has_value();
        const PawnComponent* const   pPawn    = bSeated ? CoopGroupComponentInternal::findPawnOf( *pManager, findPlayerHandle( *seat ) ) : nullptr;
        const GameObject* const      pTarget  = pPawn != nullptr ? pManager->findGameObjectByName( targetName ) : nullptr;
        InteractableComponent* const pUsable  = pTarget != nullptr ? pTarget->getComponent<InteractableComponent>() : nullptr;
        const InteractionDef* const  pDef     = pUsable != nullptr ? pUsable->getDefinition() : nullptr;
        const SceneComponent* const  pFrom    = pDef != nullptr ? pPawn->findOwnerScene() : nullptr;
        const SceneComponent* const  pTo      = pFrom != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
        const bool                   bInside  = pTo != nullptr && float3::getDistance( pFrom->getWorldPosition(), pTo->getWorldPosition() ) <= pDef->_maxDistance;
        if ( bInside == false )
            return false;
        pUsable->completeInteraction( pPawn->getOwner() );
        return true;
    }

    bool CoopGroupComponent::canGrantLoot() const
    {
        const GameObjectManager* const pManager = findManager();
        return pManager == nullptr || GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager );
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

    const GameObject* CoopGroupComponent::chooseLootRecipient( const GameObject& collector )
    {
        const GameObjectManager* const pManager = findManager();
        const bool                     bDecides = CoopGroupComponentInternal::isServerWorld( pManager );
        if ( bDecides == false || _lootRule == CoopLootRule::Collector )
            return nullptr;
        const GameObject* const pController = PawnComponent::findControllerObject( *pManager, collector );
        const bool              bMember     = findSeatOfController( collector ).has_value() || ( pController != nullptr && findSeatOfController( *pController ).has_value() );
        if ( bMember == false )
            return nullptr;
        vector<const GameObject*> listEligible;
        for ( uint32 index = 0; index < static_cast<uint32>( _listSeat.size() ); ++index )
        {
            if ( _listSeat[index]._connectionID == kNoConnection )
                continue;
            const GameObject* const pPlayer = pManager->resolveGameObject( findPlayerHandle( index ) );
            if ( pPlayer != nullptr && IItemCollector::findBagObject( *pPlayer ) != nullptr ) // 받을 가방이 없는 자리에 차례가 멈추면 아무도 줍지 못한다
                listEligible.push_back( pPlayer );
        }
        const int32 count = static_cast<int32>( listEligible.size() );
        if ( count < 2 )
            return nullptr;
        if ( _lootRule == CoopLootRule::Roll )
        {
            ensureSeeded();
            return listEligible[static_cast<size_t>( _random.nextInt( 0, count - 1 ) )];
        }
        return listEligible[_lootCursor % static_cast<uint32>( count )];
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
