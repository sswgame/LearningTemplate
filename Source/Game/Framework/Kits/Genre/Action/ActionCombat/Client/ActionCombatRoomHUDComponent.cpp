#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionCombat/Client/ActionCombatRoomHUDComponent.h"

#include "Core/Event/EventDispatcherSubsystem.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/CameraShakeChannel.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/Action/ActionCombat/ActionCombatRoom.h"
#include "Game/Framework/Kits/Genre/Action/ActionCombat/Client/ActionCombatRoomHUDViewModel.h"
#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Base/GameMode/Interface/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEventData.h"

namespace sw
{
    ActionCombatRoomHUDComponent::ActionCombatRoomHUDComponent()
        : _viewModel{}
        , _gateSubscription{}
        , _clearedSubscription{}
        , _defeatedSubscription{}
        , _damageSubscription{}
        , _notificationLeft{}
        , _notification{ Notification::None }
        , _bGateLocked{ SW_FALSE }
        , _bHUDStale{ SW_TRUE }
    {
    }

    ActionCombatRoomHUDComponent::~ActionCombatRoomHUDComponent() = default;

    void ActionCombatRoomHUDComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        // 시작(beginPlay)이 아니라 등록에서 구독한다 — 디렉터가 먼저 시작해 첫 룸의 문을 잠그면 그 이벤트를 놓친다.
        EventDispatcherSubsystem* const pDispatcher = game::findSubsystem<EventDispatcherSubsystem>();
        if ( pDispatcher == nullptr )
            return;
        _gateSubscription     = pDispatcher->subscribe<ClearGateStateChangedEvent, &ActionCombatRoomHUDComponent::onGateStateChanged>( gameEventChannel(), this );
        _clearedSubscription  = pDispatcher->subscribe<RoomClearedEvent, &ActionCombatRoomHUDComponent::onRoomCleared>( gameEventChannel(), this );
        _defeatedSubscription = pDispatcher->subscribe<PlayerDefeatedInRoomEvent, &ActionCombatRoomHUDComponent::onPlayerDefeated>( gameEventChannel(), this );
        _damageSubscription   = pDispatcher->subscribe<DamageAppliedEvent, &ActionCombatRoomHUDComponent::onDamageApplied>( gameEventChannel(), this );
    }

    void ActionCombatRoomHUDComponent::onUnregister( GameObjectManager& manager )
    {
        _gateSubscription.reset();
        _clearedSubscription.reset();
        _defeatedSubscription.reset();
        _damageSubscription.reset();
        Component::onUnregister( manager );
    }

    void ActionCombatRoomHUDComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        updateHUD(); // 첫 프레임부터 접힌 채로 건다
    }

    void ActionCombatRoomHUDComponent::onEndPlay()
    {
        _notificationLeft.clear();
        _notification                              = Notification::None;
        _bGateLocked                               = SW_FALSE;
        _bHUDStale                                 = SW_TRUE;
        IHUDViewModelBinder* const pBinder         = game::findSubsystem<IHUDViewModelBinder>();
        const bool                 bViewModelBound = pBinder != nullptr && _viewModel != nullptr;
        if ( bViewModelBound && getOwner() != nullptr )
            (void)pBinder->bindHUDViewModel( *getOwner(), nullptr ); // 뷰모델은 이 컴포넌트와 함께 사라진다 — HUD 에서 먼저 뗀다
        _viewModel.reset();
        Component::onEndPlay();
    }

    void ActionCombatRoomHUDComponent::onGateStateChanged( const ClearGateStateChangedEvent& event )
    {
        if ( _zoneID.empty() == false && event._zoneID != _zoneID )
            return; // 다른 존의 문이다
        _bGateLocked = event._bLocked;
        _bHUDStale   = SW_TRUE;
    }

    void ActionCombatRoomHUDComponent::onRoomCleared( const RoomClearedEvent& event )
    {
        SW_LOG_INFO_ID( "ActionCombat.HUDRoomCleared", "[ActionCombatHUD] room '%#' cleared%#", event._mapPath, event._bBossDefeated ? " - the boss fell" : "" );
        showNotification( Notification::Cleared, event._bBossDefeated ? _clearShake * _bossShakeScale : _clearShake );
    }

    void ActionCombatRoomHUDComponent::onPlayerDefeated( const PlayerDefeatedInRoomEvent& event )
    {
        SW_LOG_INFO_ID( "ActionCombat.HUDPlayerDefeated", "[ActionCombatHUD] the player fell - back to '%#'", event._returnMapPath );
        showNotification( Notification::Defeated, _defeatShake );
    }

    void ActionCombatRoomHUDComponent::onDamageApplied( const DamageAppliedEvent& event )
    {
        if ( _damageShake <= 0.0f )
            return; // 피해 이벤트마다 오는 길이라 흔들림을 끈 데이터는 오브젝트를 찾지 않는다
        GameObjectManager* const    pManager = findMutableManager();
        const GameObject* const     pTarget  = pManager != nullptr ? pManager->resolveGameObject( event._target ) : nullptr;
        const SceneComponent* const pRoot    = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
        if ( pRoot == nullptr )
            return;
        CameraShakeRequest shake;
        shake._origin         = pRoot->getWorldPosition();
        shake._sourceObjectID = pTarget->getObjectID();
        shake._amplitude      = _damageShake;
        shake._duration       = _shakeDuration;
        shake._falloffRadius  = _damageShakeRadius;
        pManager->getCameraRegistry().getShakeChannel().broadcast( shake );
    }

    void ActionCombatRoomHUDComponent::showNotification( Notification notification, float32 shakeAmplitude )
    {
        _notification = notification;
        _bHUDStale    = SW_TRUE;
        _notificationLeft.start( _notificationDuration );
        GameObject* const        pOwner   = getOwner();
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr || shakeAmplitude <= 0.0f )
            return;
        const SceneComponent* const pRoot = pOwner->getPrimarySceneComponent();
        CameraShakeRequest          shake; // 거리 감쇠는 없다 — 룸의 일은 어디서 보든 같다
        shake._origin         = pRoot != nullptr ? pRoot->getWorldPosition() : float3{};
        shake._sourceObjectID = pOwner->getObjectID();
        shake._amplitude      = shakeAmplitude;
        shake._duration       = _shakeDuration;
        pManager->getCameraRegistry().getShakeChannel().broadcast( shake );
    }

    void ActionCombatRoomHUDComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        (void)_notificationLeft.update( context.getDeltaTime() );
        if ( _notificationLeft.isActive() == false && _notification != Notification::None )
        {
            _notification = Notification::None;
            _bHUDStale    = SW_TRUE;
        }
        if ( _bHUDStale == SW_FALSE )
            return; // 바뀐 것이 없는 프레임(거의 전부)은 틱 뒤 일감을 올리지 않는다
        context.deferPostTickOnComponent( *this, []( ActionCombatRoomHUDComponent& hud )
        { hud.updateHUD(); } );
    }

    void ActionCombatRoomHUDComponent::updateHUD()
    {
        if ( _viewModel == nullptr )
            _viewModel = make_unique<ActionCombatRoomHUDViewModel>();
        // HUD 가 없는 씬이면 값만 들고 보일 곳이 없다 — 걸지 못한 동안은 다음 프레임에 다시 건다.
        IHUDViewModelBinder* const pBinder = game::findSubsystem<IHUDViewModelBinder>();
        const bool                 bBound  = pBinder != nullptr && getOwner() != nullptr && pBinder->bindHUDViewModel( *getOwner(), _viewModel.get() );
        _bHUDStale                         = bBound ? SW_FALSE : SW_TRUE;
        _viewModel->setGateLockedShown( _bGateLocked != SW_FALSE );
        _viewModel->setClearedShown( _notification == Notification::Cleared );
        _viewModel->setDefeatedShown( _notification == Notification::Defeated );
    }
} // namespace sw
