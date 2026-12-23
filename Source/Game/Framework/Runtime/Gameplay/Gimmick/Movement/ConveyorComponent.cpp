#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ConveyorComponent
     * @brief 컨베이어와 흐르는 물입니다. 같은 오브젝트의 트리거에 겹친 것을 `_velocity`(월드, m/s)로 옮깁니다. 틱 쓰기 큐를 거쳐 다른 오브젝트의 위치를 세터로 씁니다.
     *        캐릭터 컨트롤러는 면 속도로 받는다(`CharacterControllerComponent::addSurfaceVelocity`).
     */
    REFLECT( Category = "Gimmick", DisplayName = "Conveyor", Tooltip = "Carries overlapping objects at a surface velocity" )
    class ConveyorComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit ConveyorComponent( GameObject& owner );
        ~ConveyorComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        PROPERTY( Category = "Conveyor", DisplayName = "Velocity", Units = "m/s" )
        float3 _velocity{ 2.0f, 0.0f, 0.0f };

        PROPERTY( Transient )
        float32 _pendingSeconds; ///< 틱이 쌓고 틱 뒤 옮기기가 쓰는 시간
    };

    ConveyorComponent::ConveyorComponent( GameObject& owner )
        : Component{ owner }
        , _pendingSeconds{ 0.0f }
    {
    }

    void ConveyorComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const GimmickTriggerComponent* pTrigger = getOwner().getComponent<GimmickTriggerComponent>();
        if ( pTrigger == nullptr )
            return;
        // 겹친 것이 없으면 틱 뒤 큐에 일을 올리지 않는다(겹침 목록은 게임 스레드의 겹침 사건만 바꾸고 틱은 읽어도 된다 — `kTickReadSafe`). 들어온 프레임은 다음 틱부터 옮긴다.
        if ( pTrigger->getOccupants().empty() )
        {
            _pendingSeconds = 0.0f;
            return;
        }
        // 겹친 것이 자기 틱에서 쓴 위치 위에 더한다. 틱 뒤의 게임 스레드에서 처리한다. 같은 틱에서 쓰면 그쪽의 쓰기와 순서가 정해지지 않기 때문이다.
        _pendingSeconds += context.getDeltaTime().count();
        context.deferPostTickOnComponent( *this, []( ConveyorComponent& conveyor, GameObjectManager& manager )
        {
            const float3 offset                         = conveyor._velocity * conveyor._pendingSeconds;
            conveyor._pendingSeconds                    = 0.0f;
            const GimmickTriggerComponent* pBeltTrigger = conveyor.getOwner().getComponent<GimmickTriggerComponent>();
            if ( pBeltTrigger == nullptr )
                return;
            for ( const GameObjectHandle& handle : pBeltTrigger->getOccupants() )
            {
                GameObject*                   pOccupant   = manager.resolveGameObject( handle );
                CharacterControllerComponent* pController = pOccupant != nullptr ? pOccupant->getComponent<CharacterControllerComponent>() : nullptr;
                SceneComponent*               pScene      = pOccupant != nullptr ? pOccupant->getPrimarySceneComponent() : nullptr;
                // 컨트롤러에는 면 속도로 넘긴다. 트랜스폼을 직접 옮기면 순간이동이 되어 벽을 통과하기 때문이다.
                if ( pController != nullptr )
                    pController->addSurfaceVelocity( conveyor._velocity );
                else if ( pScene != nullptr )
                    pScene->setWorldPosition( pScene->getWorldPosition() + offset );
            }
        } );
    }
} // namespace sw

#include "ConveyorComponent.cpp.gen.inl"
