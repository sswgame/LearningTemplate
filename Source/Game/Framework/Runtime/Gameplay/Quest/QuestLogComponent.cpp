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

namespace sw
{
    namespace
    {
        /** @brief 퀘스트 일지를 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다 — 형제 `PlayerStateComponent` 와 같다). */
        const StatefulComponentRegistrar<QuestLogComponent> s_questLogStateRegistration{ "QuestLogComponent" };
        static_assert( string_view( QuestLogComponent::kDefeatKind ) == string_view( QuestObjective::kDefeatKind ), "the quest log counts the kind whose targets the catalog checks as tags" );
    } // namespace

    QuestLogComponent::QuestLogComponent()
        : _catalog{}
        , _pBoundCatalog{}
        , _questLog{}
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
        _catalog       = SharedAssetRef<QuestCatalog>::shareLive( &catalog );
        _pBoundCatalog = _catalog.snapshot();
        _questLog.initialize( catalog );
        return _restore.open( *this );
    }

    void QuestLogComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _catalog.get() != _pBoundCatalog.get() )
        {
            context.deferPostTickOnComponent( *this, []( QuestLogComponent& log )
            { log.relinkCatalog(); } );
        }
    }

    void QuestLogComponent::relinkCatalog()
    {
        shared_ptr<const QuestCatalog> pLatest = _catalog.snapshot();
        if ( pLatest == nullptr || pLatest == _pBoundCatalog )
            return;
        const shared_ptr<const QuestCatalog> pPrevious = std::move( _pBoundCatalog ); // 다시 묶을 때까지 앞 판을 쥔다 — 일지가 그 정의를 가리킨다
        _pBoundCatalog                                 = std::move( pLatest );
        _restore.rebind( *this, [this]()
        { _questLog.initialize( *_pBoundCatalog ); } );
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
        if ( _bOpenAtBeginPlay == SW_TRUE && _restore.isOpen() == false )
            (void)_restore.open( *this ); // 카탈로그를 빌리지 않은 일지다 — 결과는 새 판 · 복원뿐이다
    }

    bool QuestLogComponent::isOwnedPawn( const GameObjectHandle pawn ) const
    {
        const GameObject* const        pOwner   = getOwner();
        const GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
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
        static const hashed_string s_defeatKind( kDefeatKind );
        for ( const TagID tag : pTarget->getTags().getTags() )
        {
            (void)_questLog.notify( s_defeatKind, hashed_string( tag.getString() ) );
        }
    }

    void QuestLogComponent::handleInteractionCompleted( const InteractionCompletedEvent& event )
    {
        if ( _restore.isOpen() == false || event._request._interaction.empty() || isOwnedPawn( event._request._interactor ) == false )
            return;
        static const hashed_string s_interactKind( kInteractKind );
        (void)_questLog.notify( s_interactKind, event._request._interaction );
    }

    void QuestLogComponent::handleCue( const GimmickCueEvent& event )
    {
        if ( _restore.isOpen() == false || event._cue.empty() || isOwnedPawn( event._target ) == false )
            return;
        static const hashed_string s_cueKind( kCueKind );
        (void)_questLog.notify( s_cueKind, event._cue );
    }

    void QuestLogComponent::serializeState( StateIO& io )
    {
        _restore.serialize( io, kStateFormat, _questLog, "the quest log" );
    }
} // namespace sw
