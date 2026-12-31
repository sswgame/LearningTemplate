/**
 * @file ActionCombatRoomHUDComponent.h
 * @brief 액션 룸 이벤트(`ActionCombatRoom.h` 의 룸 이벤트)와 유닛 피해(`DamageAppliedEvent`)를 받아 HUD 알림과 카메라 흔들림으로 보입니다 — 룸을 든 디렉터가 무엇이든(키트의 디렉터 · 게임의 전투) 같은 이벤트 하나로 이어진다.
 * @details 같은 오브젝트의 HUD(`HUDControllerComponent` — `action_room.ui.xml`)에 뷰모델을 건다. 문이 잠겨 있는 동안 잠김 표시를, 방을 비우거나 쓰러지면 알림을 `_notificationDuration` 동안 보인다.
 *          카메라는 씬의 흔들림 채널(`CameraShakeChannel`)로 흔든다 — 카메라 매니저 · 디렉터가 없는 씬이면 듣는 쪽이 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ClearGateStateChangedEvent;
    struct DamageAppliedEvent;
    struct PlayerDefeatedInRoomEvent;
    struct RoomClearedEvent;

    class ActionCombatRoomHUDViewModel;
    class GameObjectManager;

    /** @brief 방 HUD 에 지금 보이는 알림입니다(시나리오 감시 값 `ActionCombat.HUDNotification` 이 이름을 읽는다). */
    ENUM()
    enum class ActionCombatRoomNotification : uint8
    {
        None = 0,
        Cleared,
        Defeated,
    };

    /** @class ActionCombatRoomHUDComponent @brief 파일 머리말 참고. 이벤트는 게임 스레드에서 받고 HUD 는 틱 뒤 게임 스레드에서 쓴다. */
    REFLECT( TickMode = Main, Category = "ActionCombat", DisplayName = "Action Room HUD", Tooltip = "Shows room events (gate locked, cleared, defeated) on the HUD of this object and shakes the camera" )
    class SW_KIT_CLIENT_API ActionCombatRoomHUDComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ActionCombatRoomHUDComponent );

        using Notification = ActionCombatRoomNotification;

        explicit ActionCombatRoomHUDComponent( GameObject& owner );
        ~ActionCombatRoomHUDComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        // 반환 형식은 별칭(Notification) 대신 열거 이름으로 적는다. 감시 값이 반환 형식 이름으로 열거자 이름을 찾는다.
        FUNCTION( Watch = "ActionCombat.HUDNotification", Tooltip = "ActionCombatRoomNotification name of the room notification on the HUD" )
        ActionCombatRoomNotification getNotification() const { return _notification; }
        FUNCTION( Watch = "ActionCombat.HUDGateLocked", Tooltip = "1 while the HUD shows the locked clear gate" )
        int32 getGateLockedValue() const { return _bGateLocked != SW_FALSE ? 1 : 0; }
        /** @brief 걸어 둔 뷰모델입니다. 시작하지 않았으면 nullptr 입니다. */
        const ActionCombatRoomHUDViewModel* findViewModel() const { return _viewModel.get(); }

    protected:
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        void onGateStateChanged( const ClearGateStateChangedEvent& event );
        void onRoomCleared( const RoomClearedEvent& event );
        void onPlayerDefeated( const PlayerDefeatedInRoomEvent& event );
        /** @brief 이 씬의 유닛이 맞았습니다 — 맞은 자리에서 흔들림을 냅니다(거리로 약해진다). 다른 월드의 유닛이면 아무 일도 없습니다. */
        void onDamageApplied( const DamageAppliedEvent& event );
        void showNotification( Notification notification, float32 shakeAmplitude );
        void updateHUD();

    private:
        PROPERTY( Category = "Room", DisplayName = "Zone ID", Tooltip = "Only the clear gate of this zone drives the lock mark (the room site of the director); empty follows every zone" )
        string _zoneID{};
        PROPERTY( Category = "Notification", DisplayName = "Notification Seconds", Min = 0.1, Tooltip = "How long the cleared and defeated notifications stay", Units = s )
        Duration _notificationDuration{ Duration::fromMilliseconds( 2500 ) };
        PROPERTY( Category = "Camera", DisplayName = "Clear Shake", Min = 0.0, Units = m, Tooltip = "Camera shake amplitude when the room is cleared; 0 = none" )
        float32 _clearShake{ 0.08f };
        PROPERTY( Category = "Camera", DisplayName = "Boss Shake Scale", Min = 0.0, Tooltip = "Clear Shake is multiplied by this when a boss fell" )
        float32 _bossShakeScale{ 2.0f };
        PROPERTY( Category = "Camera", DisplayName = "Defeat Shake", Min = 0.0, Units = m, Tooltip = "Camera shake amplitude when the player is defeated; 0 = none" )
        float32 _defeatShake{ 0.15f };
        PROPERTY( Category = "Camera", DisplayName = "Damage Shake", Min = 0.0, Units = m, Tooltip = "Camera shake amplitude at a unit that took damage; 0 = none" )
        float32 _damageShake{ 0.03f };
        PROPERTY( Category = "Camera", DisplayName = "Damage Shake Radius", Min = 0.01, Units = m, Tooltip = "Damage farther than this from the camera does not shake it", Meta = "Shape=None" )
        float32 _damageShakeRadius{ 12.0f };
        PROPERTY( Category = "Camera", DisplayName = "Shake Seconds", Min = 0.01, Units = s )
        Duration _shakeDuration{ Duration::fromMilliseconds( 350 ) };

        PROPERTY( NoSave )
        unique_ptr<ActionCombatRoomHUDViewModel> _viewModel;
        Subscription                             _gateSubscription;
        Subscription                             _clearedSubscription;
        Subscription                             _defeatedSubscription;
        Subscription                             _damageSubscription;
        PROPERTY( NoSave )
        Countdown _notificationLeft;
        PROPERTY( NoSave )
        Notification _notification;
        PROPERTY( NoSave )
        uint8 _bGateLocked;
        PROPERTY( NoSave )
        uint8 _bHUDStale; ///< 뷰모델에 아직 못 실은 변화가 있거나 HUD 에 걸지 못했다. 틱이 이 동안만 틱 뒤 `updateHUD` 를 올린다
    };
} // namespace sw
