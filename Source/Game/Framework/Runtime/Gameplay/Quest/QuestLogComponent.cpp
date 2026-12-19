#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Event/EventDispatcherSubsystem.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Event/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEventData.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickCueEvent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/IInteractionAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        /** @brief 퀘스트 일지를 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다 — 형제 `PlayerStateComponent` 와 같다). */
        const StatefulComponentRegistrar<QuestLogComponent> s_questLogStateRegistration{ "QuestLogComponent" };
    } // namespace

    QuestLogComponent::QuestLogComponent()
        : _catalog{}
        , _restore{}
        , _ownerDiedSubscription{}
        , _interactionCompletedSubscription{}
        , _cueSubscription{}
        , _bOpenAtBeginPlay{ SW_FALSE }
        , _reserved{ 0 }
    {
        setCanEverTick( build::kShipping == false );
    }

    QuestLogComponent::~QuestLogComponent() = default;

    GameStateInitResult QuestLogComponent::initialize( const QuestCatalog& catalog )
    {
        if ( _restore.isOpen() )
            return GameStateInitResult::AlreadyInitialized; // 앞 디렉터가 연 일지를 다시 비우지 않는다
        _catalog.bindLive( catalog );
        _questLog.initialize( catalog );
        return _restore.open( *this );
    }

    void QuestLogComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _catalog.isStale() )
        {
            context.deferPostTickOnComponent( *this, []( QuestLogComponent& log )
            { log.relinkCatalog(); } );
        }
    }

    void QuestLogComponent::relinkCatalog()
    {
        _restore.relinkCatalog( *this, _catalog, [this]( const QuestCatalog& catalog )
        { _questLog.initialize( catalog ); } );
    }

    void QuestLogComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        // 퀘스트 진행은 선택적 일대다 알림이라 이벤트 버스로 받는다(docs/agents/Gameplay.md "시스템 사이 알림") — 일지 주인이 구독해야 플레이어마다 따로 센다.
        EventDispatcherSubsystem* const pDispatcher = game::findSubsystem<EventDispatcherSubsystem>();
        if ( pDispatcher == nullptr )
            return;
        _ownerDiedSubscription            = pDispatcher->subscribe<AbilityOwnerDiedEvent>( gameEventChannel(),
                                                                                           SW_DELEGATE_METHOD( Delegate<void( const AbilityOwnerDiedEvent& )>, &QuestLogComponent::handleOwnerDied, this ) );
        _interactionCompletedSubscription = pDispatcher->subscribe<InteractionCompletedEvent>(
            gameEventChannel(), SW_DELEGATE_METHOD( Delegate<void( const InteractionCompletedEvent& )>, &QuestLogComponent::handleInteractionCompleted, this ) );
        _cueSubscription = pDispatcher->subscribe<GimmickCueEvent>( gameEventChannel(), SW_DELEGATE_METHOD( Delegate<void( const GimmickCueEvent& )>, &QuestLogComponent::handleCue, this ) );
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
        if ( _bOpenAtBeginPlay == SW_TRUE )
            (void)_restore.open( *this ); // 카탈로그를 빌리지 않은 일지다. 이미 열렸으면 open 이 그대로 둔다
    }

    bool QuestLogComponent::isOwnedPawn( const GameObjectHandle pawn ) const
    {
        const GameObject* const        pOwner   = getOwner();
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pPawn    = pManager != nullptr ? pManager->resolveGameObject( pawn ) : nullptr;
        return pPawn != nullptr && PawnComponent::findControllerObject( *pManager, *pPawn ) == pOwner;
    }

    void QuestLogComponent::handleOwnerDied( const AbilityOwnerDiedEvent& event )
    {
        if ( _restore.isOpen() == false || isOwnedPawn( event._instigator ) == false )
            return;
        const GameObjectManager* const pManager = getOwner()->getManager();
        const GameObject* const        pTarget  = pManager->resolveGameObject( event._target );
        if ( pTarget == nullptr )
            return;
        const hashed_string defeatKind = QuestObjective::getCountedKindName( QuestCountedKind::Defeat );
        for ( const TagID tag : pTarget->getTags().getTags() )
        {
            (void)_questLog.notifyTag( defeatKind, tag );
        }
    }

    void QuestLogComponent::handleInteractionCompleted( const InteractionCompletedEvent& event )
    {
        const bool bOpenAndNamed = _restore.isOpen() && event._request._interaction.empty() == false;
        if ( bOpenAndNamed == false || isOwnedPawn( event._request._interactor ) == false )
            return;
        (void)_questLog.notify( QuestObjective::getCountedKindName( QuestCountedKind::Interact ), event._request._interaction );
    }

    void QuestLogComponent::handleCue( const GimmickCueEvent& event )
    {
        const bool bOpenAndNamed = _restore.isOpen() && event._cue.empty() == false;
        if ( bOpenAndNamed == false || isOwnedPawn( event._target ) == false )
            return;
        (void)_questLog.notify( QuestObjective::getCountedKindName( QuestCountedKind::Cue ), event._cue );
    }

    void QuestLogComponent::serializeState( StateIO& io )
    {
        const bool bNothingToWrite = io.isWriting() && ( _restore.writeHeldBytes( io ) || _restore.isOpen() == false );
        if ( bNothingToWrite )
            return; // 들고 있던 바이트를 썼거나 아직 열지 않았다(빈 판을 실으면 다음 열기가 새 판 대신 복원이 되어 시작값을 건너뛴다)
        io.reflected( *this );
        io.end();
    }
} // namespace sw
