/**
 * @file LaunchPadComponent.h
 * @brief 겹치기 시작한 것을 쏘는 스프링 · 점프대입니다.
 */
#pragma once
#include "Core/Math/Math.h"

#include "Engine/Reflection/ReflectionMacros.h"

#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Runtime/Foundation/Trigger/TriggerComponent.h"

namespace sw
{
    /**
     * @class LaunchPadComponent
     * @brief 스프링과 점프대입니다. 들어온 것(`TriggerComponent`: 겹침 또는 거리, 활성자 태그로 거름)을 `_launchVelocity`(월드)로 쏩니다. 캐릭터 컨트롤러(3D · 2D)면 발사 · 점프로,
     *        동적 강체(3D · 2D)면 선속도로 겁니다. 받는 쪽이 쏜 대상 하나라 이벤트를 내지 않고 그 몸을 직접 부릅니다. 쏜 횟수는 발동 수(`_fireCount`)입니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Launch Pad", Tooltip = "Spring / jump pad: launches whatever starts overlapping" )
    class SW_GF_API LaunchPadComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        LaunchPadComponent();
        ~LaunchPadComponent() override = default;

        /** @brief @p target 을 쏩니다. 움직이는 몸(컨트롤러 · 동적 강체)이라 쐈으면 true 입니다. 진입이 부르고 스크립트도 부를 수 있습니다(직접 부르면 발동 수는 세지 않는다). */
        bool launch( GameObject& target );

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        PROPERTY( Category = "Launch", DisplayName = "Launch Velocity", Units = "m/s" )
        float3 _launchVelocity;
    };
} // namespace sw
