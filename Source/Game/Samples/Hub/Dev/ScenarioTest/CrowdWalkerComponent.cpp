#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class CrowdWalkerComponent
     * @brief 같은 오브젝트의 캐릭터 컨트롤러를 세워진 자리에서 목표점 쪽으로 곧장 걷게 합니다(부하 시나리오 `load/character_move`).
     * @details 플레이를 시작할 때 속도를 한 번 정하고 틱하지 않는다. 재려는 것은 컨트롤러의 일괄 이동이라 걷는 쪽의 비용을 섞지 않는다.
     */
    REFLECT()
    class CrowdWalkerComponent : public Component
    {
    public:
        // 감시 값(`SW_AUTOMATION_WATCH`)은 이름 공간 범위에서 이 함수의 주소를 잡는다.
        /** @brief 씬에 선 캐릭터 수입니다. 씬이 없으면 false 입니다. */
        [[nodiscard]] static bool countWalkers( const GameObjectManager* pManager, float64& outValue )
        {
            if ( pManager == nullptr )
                return false;
            uint32 count = 0;
            for ( const CrowdWalkerComponent* pWalker : pManager->getComponentRegistry().getAll<CrowdWalkerComponent>() )
            {
                count += pWalker->hasBegunPlay() ? 1u : 0u;
            }
            outValue = static_cast<float64>( count );
            return true;
        }

        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CrowdWalkerComponent );

        explicit CrowdWalkerComponent( GameObject& owner );
        ~CrowdWalkerComponent() override = default;

        void onBeginPlay() override;

    private:
        PROPERTY( Category = "Crowd", Tooltip = "Point the character walks toward", Units = m, Meta = "Shape=Point, ShapeOrigin=Scene" )
        float3 _goal{};
        PROPERTY( Category = "Crowd", Min = 0.0, Tooltip = "Walking speed toward the goal", Units = "m/s" )
        float32 _walkSpeed{ 1.5f };
    };

    CrowdWalkerComponent::CrowdWalkerComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void CrowdWalkerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        CharacterControllerComponent* const pCharacter = getOwner().getComponent<CharacterControllerComponent>();
        if ( pCharacter == nullptr )
            return;
        const float3  goal     = getOwner().getManager()->getWorldOrigin().toLocal( _goal ); // 데이터가 적은 절대 자리다
        const float3  position = pCharacter->getWorldPosition();
        const float3  offset{ goal._x - position._x, 0.0f, goal._z - position._z };
        const float32 distance = offset.getLength();
        const float32 scale    = distance > 0.0f ? _walkSpeed / distance : 0.0f;
        pCharacter->setMoveVelocity( float3{ offset._x * scale, 0.0f, offset._z * scale } );
    }

    SW_AUTOMATION_WATCH( testbedCrowdCharacters, "TestbedLoad.CrowdCharacters", "Walking crowd characters that have begun play in the scene",
                         &CrowdWalkerComponent::countWalkers, Simulation );
} // namespace sw

#include "CrowdWalkerComponent.cpp.gen.inl"
