/**
 * @file DismountOnDeathComponent.h
 * @brief 탑승자가 쓰러지면 강제로 내리게 하고, 부활하면 다시 걷게 합니다. 같은 오브젝트의 체력 신호(`IHealthListener`)를 듣습니다. `VehicleSeatComponent::mount` 가 탑승자에게 이 컴포넌트를 붙입니다.
 */
#pragma once
#include "Core/Delegate/Subscription.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Reflection/ReflectionMacros.h"

#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Runtime/Character/Combat/Health/IHealthListener.h"

namespace sw
{
    /**
     * @class DismountOnDeathComponent
     * @brief 체력이 `Died` 로 바뀌면 앉아 있던 좌석에서 강제로 하차합니다(`VehicleSeatComponent::dismount( bForced = true )`). 하차 위치를 찾지 않고 지금 위치에서 분리하며,
     *        물리 바디가 있으면 물리로 분리합니다. 체력 원천이 틱 안에서 알릴 수 있으므로 내리기는 틱 뒤로 미룹니다.
     * @details 탑승 중에도 탑승자의 히트박스는 소켓 계층을 따라가므로 그대로 맞는다. 탈것의 체력은 탈것의 것이다. 탑승 중이라고 무적이 되지는 않는다.
     */
    REFLECT( Category = "Vehicle", DisplayName = "Rider Down Watcher", Tooltip = "Forces the rider off its seat when its health reports death" )
    class SW_GF_API DismountOnDeathComponent : public Component
    {
    public:
        REFLECT_BODY();
        REFLECT_INTERFACE( IHealthListener, _healthListenerPort );

        DismountOnDeathComponent();
        ~DismountOnDeathComponent() override = default;

        void onHealthChanged( const HealthChangedEvent& event );
        /** @brief 탑승자가 사라지면 좌석을 비웁니다. 끊긴 핸들을 든 좌석은 다시 탈 수 없습니다. */
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 물리로 떨어진 탑승자의 걷기 멈춤을 쥡니다(`VehicleSeatComponent` 가 내릴 때 넘긴다). 부활(`HealthChangeKind::Reset`)이 물리를 끝내고 놓습니다. */
        void holdFall( Subscription&& suspension );

    private:
        /** @brief 틱 뒤에 실행합니다. 앉아 있으면 강제로 내립니다. */
        void forceDismount();
        /** @brief 틱 뒤에 실행합니다. 물리로 떨어진 채면 다시 걷게 합니다. */
        void resumeAfterFall();

    private:
        /** @brief 체력 변화 계약을 주인의 `onHealthChanged` 로 넘기는 포트입니다(`REFLECT_INTERFACE`). */
        struct HealthListenerPort final : IHealthListener
        {
            void onHealthChanged( const HealthChangedEvent& event ) override;
        };
        HealthListenerPort _healthListenerPort;
        Subscription       _movementSuspension; ///< 물리로 떨어진 뒤 부활까지 쥔 걷기 멈춤
        PROPERTY( RuntimeState )
        uint8                  _bFallen  : 1; ///< 물리로 떨어져 걷기가 꺼져 있다
        [[maybe_unused]] uint8 _reserved : 7;
    };
} // namespace sw
