/**
 * @file SceneWorldEnvironmentComponent.h
 * @brief 이 오브젝트는 자기 세계의 환경(해 · 하늘 · 안개 · 날씨 · 후처리)이라, 보는 자가 그 세계에 있을 때만 켭니다.
 * @details 세계는 공간에 평평하게 놓여 함께 살아 있지만 방향광 · 하늘 · 안개는 거리로 갈리지 않는다. `SceneLinkSubsystem` 이 보는 자(첫 `SignificanceSourceComponent`)의
 *          세계를 보고 오브젝트를 켜고 끈다. 그 세계에 환경이 없으면 바탕 씬의 것을 쓴다. 세계 씬의 환경 오브젝트는 `_bActive="false"` 로 저작한다(짓는 프레임에 두 벌이 켜지지 않게).
 *          언리얼 레벨 인스턴스의 조명 레벨 · 유니티 Additive 씬의 `SetActiveScene` 환경 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SceneWorldEnvironmentComponent
     * @brief 파일 머리말 참고.
     */
    REFLECT( Category = "Gameplay", DisplayName = "World Environment", Tooltip = "Keeps this object (sun, sky, fog, weather) on only while the viewer is in its world", Meta = "Icon=LightGlobal" )
    class SW_API SceneWorldEnvironmentComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SceneWorldEnvironmentComponent );

        explicit SceneWorldEnvironmentComponent( GameObject& owner )
            : Component{ owner }
            , _bShown{ SW_FALSE }
        {
        }
        ~SceneWorldEnvironmentComponent() override = default;

        /** @brief 지금 보는 세계의 환경이라 켜 둔 상태면 true 입니다. */
        bool isShown() const { return _bShown == SW_TRUE; }

    private:
        friend class SceneLinkSubsystem; ///< 켠 상태를 쓴다

        PROPERTY( Transient, ReadOnly )
        uint8 _bShown : 1;
    };
} // namespace sw
