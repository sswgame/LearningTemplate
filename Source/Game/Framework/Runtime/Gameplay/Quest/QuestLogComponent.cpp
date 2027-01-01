#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Core/Event/EventDispatcherSubsystem.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEventData.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickCueEvent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/IInteractionAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    /** @brief 퀘스트 일지를 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다 — 형제 `PlayerStateComponent` 와 같다). */
    SW_COMPONENT_STATE_CODEC( QuestLogComponent )

    QuestLogComponent::QuestLogComponent( GameObject& owner )
        : Component{ owner }
        , _catalog{}
        , _restore{}
        , _ownerDiedSubscription{}
        , _interactionCompletedSubscription{}
        , _cueSubscription{}
        , _bOpenAtBeginPlay{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    QuestLogComponent::~QuestLogComponent() = default;

    GameStateInitResult QuestLogComponent::initialize( const QuestCatalog& catalog )
    {
        if ( _restore.isOpen() )
            return GameStateInitResult::AlreadyInitialized; // 앞 디렉터가 연 일지를 다시 비우지 않는다
        _catalog.bindLive( catalog );
        _questLog.emplace( catalog );
        const GameStateInitResult result = _restore.open( *this );
        bindActionContext( *_questLog, findManager(), &getOwner() ); // 첫 틱 전에 디렉터가 퀘스트를 시작해도 보상 동작이 세계를 본다
        return result;
    }

    void QuestLogComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _catalog.deferRelinkWhenStale<&QuestLogComponent::relinkCatalog>( context, *this );
        if ( _restore.isOpen() == false )
            return;
        bindActionContext( *_questLog, findManager(), &getOwner() );
        if ( _questLog->getHeldItems().isEmpty() == false )
        {
            context.deferPostTickOnComponent( *this, []( QuestLogComponent& self )
            { self.deliverHeldItems(); } );
        }
        // 실패 동작은 남의 오브젝트(플래그 · 평판)를 쓰므로 제한을 넘긴 것이 있을 때만 틱 뒤로 미룬다
        if ( _questLog->advanceTime( context.getDeltaTime().count() ) )
        {
            context.deferPostTickOnComponent( *this, []( QuestLogComponent& self )
            { self.requireQuestLog().failExpired(); } );
        }
    }

    void QuestLogComponent::bindActionContext( QuestLog& log, const GameObjectManager* pManager, const GameObject* pPlayer )
    {
        GameplayContext world;
        GameConditions::fillWritableFlags( pManager, pPlayer, world );
        const ReputationComponent* const pReputation = pPlayer != nullptr ? pPlayer->getComponent<ReputationComponent>() : nullptr;
        if ( pReputation != nullptr && pReputation->isOpen() )
            world.set<ReputationContextKey>( &pReputation->requireReputation() );
        // 보상 동작(`item.give` · `reputation.add` · `quest.start` 등)은 일지 주인에게 한다. 틱에서도 부르므로 `getMutableManager`(틱 안 단언)를 지나지 않고,
        // 대상을 바꾸는 일은 보상을 부를 때(틱 밖 · 틱 뒤)다.
        GameplayAuthorityInfo::setActionTarget( world, const_cast<GameObject*>( pPlayer ) );
        log.setActionContext( world );
        log.setDecidesRewards( pManager == nullptr || GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager ) );
    }

    void QuestLogComponent::deliverHeldItems()
    {
        const GameObjectManager* const pManager = findManager();
        const bool                     bServer  = pManager != nullptr && GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager );
        IItemCollector* const          pBag     = bServer ? IItemCollector::findForTarget( getOwner() ) : nullptr;
        if ( pBag == nullptr )
            return;
        ItemStackList& held = requireQuestLog().getHeldItems();
        for ( const ItemStack& item : vector<ItemStack>( held.getItems() ) ) // 빼면서 도므로 사본을 돈다
        {
            const hashed_string itemID = item._item.key();
            if ( pBag->receiveItem( itemID, item._count ) == ItemGrantResult::Granted )
            {
                (void)held.removeItem( itemID, item._count );
                continue;
            }
            // 통째로는 안 들어가면 들어가는 만큼 하나씩 넣는다(가방보다 큰 묶음이 영영 남지 않게)
            while ( held.hasItem( itemID ) && pBag->receiveItem( itemID, 1 ) == ItemGrantResult::Granted )
            {
                (void)held.removeItem( itemID, 1 );
            }
        }
    }

    void QuestLogComponent::relinkCatalog()
    {
        _restore.relinkCatalog( *this, _catalog, [this]( const QuestCatalog& catalog )
        { _questLog.emplace( catalog ); } );
    }

    optional<QuestLog> QuestLogComponent::makeQuestLog() const
    {
        const QuestCatalog* const pBound = _catalog.findBound();
        return QuestLog{ pBound != nullptr ? *pBound : QuestCatalog::getEmpty() };
    }

    void QuestLogComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        // 퀘스트 진행은 선택적 일대다 알림이라 이벤트 버스로 받는다(docs/agents/Gameplay.md "시스템 사이 알림") — 일지 주인이 구독해야 플레이어마다 따로 센다.
        EventDispatcherSubsystem* const pDispatcher = GameInstanceSubsystem::findSubsystem<EventDispatcherSubsystem>();
        if ( pDispatcher == nullptr )
            return;
        _ownerDiedSubscription            = pDispatcher->subscribe<AbilityOwnerDiedEvent, &QuestLogComponent::handleOwnerDied>( GameEventUtil::getChannel(), this );
        _interactionCompletedSubscription = pDispatcher->subscribe<InteractionCompletedEvent, &QuestLogComponent::handleInteractionCompleted>( GameEventUtil::getChannel(), this );
        _cueSubscription                  = pDispatcher->subscribe<GimmickCueEvent, &QuestLogComponent::handleCue>( GameEventUtil::getChannel(), this );
    }

    void QuestLogComponent::onUnregister( GameObjectManager& manager )
    {
        _ownerDiedSubscription            = Subscription{};
        _interactionCompletedSubscription = Subscription{};
        _cueSubscription                  = Subscription{};
        Component::onUnregister( manager );
    }

    void QuestLogComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _bOpenAtBeginPlay == SW_FALSE || _restore.isOpen() )
            return; // 이미 열렸으면(디렉터가 카탈로그로 열었다) 그대로 둔다
        // 카탈로그를 빌리지 않은 일지다: 정의가 없어 퀘스트를 시작하지 못하고 읽은 진행은 그대로 둔다
        _questLog.emplace( QuestCatalog::getEmpty() );
        (void)_restore.open( *this );
    }

    bool QuestLogComponent::isOwnedPawn( const GameObjectHandle pawn ) const
    {
        const GameObject&              owner    = getOwner();
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pPawn    = pManager != nullptr ? pManager->resolveGameObject( pawn ) : nullptr;
        if ( pPawn == nullptr )
            return false;
        if ( PawnComponent::findControllerObject( *pManager, *pPawn ) == &owner )
            return true;
        // 협동 파티의 다른 자리가 한 일도 이 일지가 센다(퀘스트 진행 공유)
        const CoopGroupComponent* const pGroup = CoopGroupComponent::find( *pManager );
        return pGroup != nullptr && pGroup->isSharedCredit( owner, *pPawn );
    }

    void QuestLogComponent::handleOwnerDied( const AbilityOwnerDiedEvent& event )
    {
        if ( _restore.isOpen() == false || isOwnedPawn( event._instigator ) == false )
            return;
        const GameObjectManager* const pManager = getOwner().getManager();
        const GameObject* const        pTarget  = pManager->resolveGameObject( event._target );
        if ( pTarget == nullptr )
            return;
        const hashed_string defeatType = QuestObjective::getCountedTypeName( QuestTrackedObjectiveType::Defeat );
        for ( const TagID tag : pTarget->getTags().getTags() )
        {
            (void)_questLog->notifyTag( defeatType, tag );
        }
    }

    void QuestLogComponent::handleInteractionCompleted( const InteractionCompletedEvent& event )
    {
        const bool bOpenAndNamed = _restore.isOpen() && event._request._interaction.empty() == false;
        if ( bOpenAndNamed == false || isOwnedPawn( event._request._interactor ) == false )
            return;
        (void)_questLog->notify( QuestObjective::getCountedTypeName( QuestTrackedObjectiveType::Interact ), event._request._interaction );
    }

    void QuestLogComponent::handleCue( const GimmickCueEvent& event )
    {
        const bool bOpenAndNamed = _restore.isOpen() && event._cue.empty() == false;
        if ( bOpenAndNamed == false || isOwnedPawn( event._target ) == false )
            return;
        (void)_questLog->notify( QuestObjective::getCountedTypeName( QuestTrackedObjectiveType::Cue ), event._cue );
    }

    void QuestLogComponent::serializeState( StateIO& io )
    {
        _restore.serializeSlot( io, *this, _questLog, [this]
        { return makeQuestLog(); } );
    }
} // namespace sw
