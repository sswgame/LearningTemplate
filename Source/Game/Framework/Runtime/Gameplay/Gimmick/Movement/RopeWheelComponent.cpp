#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/JointComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class RopeWheelComponent
     * @brief 도르래 바퀴 · 윈치 드럼 그림입니다. 부모의 도르래 관절에서 제 쪽 짐까지의 로프 길이를 반지름으로 나눈 각으로 Z 축을 돕니다.
     * @details 각이 지금 자리에서 곧바로 나와 상태가 없습니다(감기 · 풀기 · 되감기가 그대로 난다). 바퀴 점에 놓은 강체 없는 자식 오브젝트에 답니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Rope Wheel", Tooltip = "Turns with the rope length of the parent's pulley joint" )
    class RopeWheelComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit RopeWheelComponent( GameObject& owner )
            : Component{ owner }
        {
        }
        ~RopeWheelComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        /** @brief 지금 짐 자리로 바퀴를 돌립니다(게임 스레드). */
        void turn() const;

    private:
        PROPERTY( Category = "Rope Wheel", DisplayName = "Radius", Units = "m", Min = 0.01 )
        float32 _radius{ 0.5f };
        PROPERTY( Category = "Rope Wheel", DisplayName = "Load Index", Tooltip = "0 = load A, 1 = load B (turns the other way)" )
        uint32 _loadIndex{ 0 };
    };
} // namespace sw

namespace sw
{
    void RopeWheelComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( RopeWheelComponent& wheel, GameObjectManager& )
        { wheel.turn(); } );
    }

    void RopeWheelComponent::turn() const
    {
        const GameObject*     pPulley = getOwner().getParent();
        const JointComponent* pJoint  = pPulley != nullptr ? pPulley->getComponent<JointComponent>() : nullptr;
        if ( pJoint == nullptr || _radius <= 0.0f )
            return;
        const RigidBodyComponent* pLoad  = pJoint->findPulleyLoad( _loadIndex );
        SceneComponent*           pScene = getOwner().getPrimarySceneComponent();
        if ( pLoad == nullptr || pScene == nullptr )
            return;
        const float32 rope     = float3::getDistance( pScene->getWorldPosition(), pLoad->getWorldPosition() );
        const float32 sign     = _loadIndex == 0 ? 1.0f : -1.0f;
        float3        rotation = pScene->getLocalRotation();
        rotation._z            = sign * rope / _radius;
        pScene->setLocalRotation( rotation );
    }
} // namespace sw

#include "RopeWheelComponent.cpp.gen.inl"
