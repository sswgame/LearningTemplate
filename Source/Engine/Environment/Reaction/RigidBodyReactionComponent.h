/**
 * @file RigidBodyReactionComponent.h
 * @brief 이 오브젝트의 강체 접촉이 끌림 · 구름 반응을 내게 유지 사건을 켭니다(충돌 반응은 붙이지 않아도 난다).
 */
#pragma once
#include "Core/Delegate/Subscription.h"
#include "Core/Foundation/Macros.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class RigidBodyReactionComponent
     * @brief 끌림 · 구름 반응의 opt-in 입니다. 유지 사건은 듣는 쪽이 있는 몸만 만든다(`ScenePhysicsSubsystem::registerContactStayListener`, 언리얼 bNotifyRigidBodyCollision 자리).
     * @details 판정은 이 컴포넌트가 아니라 `SurfaceReactionSubsystem` 이 프레임 사건에서 한다 — 이 컴포넌트는 듣기만 켠다.
     */
    REFLECT( Category = "Physics", DisplayName = "Rigid Body Reactions", Tooltip = "Lets this body's contacts play Slide and Roll reactions from the surface kind table (impacts play without it)" )
    class SW_API RigidBodyReactionComponent : public Component
    {
    public:
        REFLECT_BODY();

        RigidBodyReactionComponent();
        ~RigidBodyReactionComponent() override = default;

        /** @brief 물리 씬에 이 오브젝트의 유지 사건을 켭니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 유지 사건 구독을 놓습니다. */
        void onUnregister( GameObjectManager& manager ) override;

    private:
        Subscription _staySubscription; ///< 유지 듣기 구독
    };
} // namespace sw
