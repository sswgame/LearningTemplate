#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/CharacterController2DComponent.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/KinematicVehicleComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ConveyorComponent
     * @brief 컨베이어와 흐르는 물입니다. `_velocity`(월드, m/s)로 실어 나릅니다.
     * @details 같은 오브젝트의 막는 강체(벨트)에는 면 속도를 줘 닿은 동적 강체가 접촉 마찰로 실려 갑니다(언리얼 · Godot 의 벨트, 유니티 `SurfaceEffector2D`) —
     *          벽에 막히고, 벨트를 벗어나면 속도를 지닙니다. 트리거(`GimmickTriggerComponent`)에 겹친 것은 종류마다 다릅니다. 캐릭터 컨트롤러는 면 속도를 받고,
     *          동적 강체는 잠에서 깨우며(막는 벨트가 없는 흐름이면 흐름 방향 속도만 맞춘다), 나머지(물리가 움직이지 않는 것)는 틱 뒤에 위치를 옮깁니다.
     *          같은 오브젝트의 메시는 벨트 그림이고, 실제 이동 거리만큼 머티리얼 `_uvOffset`(`MATERIAL_UV_OFFSET`)을 흘립니다(멈춤 · 감속 · 역회전이 그림에 그대로 난다).
     */
    REFLECT( Category = "Gimmick", DisplayName = "Conveyor", Tooltip = "Carries objects at a surface velocity" )
    class ConveyorComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ConveyorComponent );

        /** @brief 벨트가 간 거리(상태 칸)를 코덱 상태로도 싣는다(`StateIO::reflected`). */
        static constexpr bool kStateBytesRoot = true;

        explicit ConveyorComponent( GameObject& owner );
        ~ConveyorComponent() override = default;

        /** @brief 실어 나를 것을 세는 트리거와 감지체가 같은 오브젝트에 있는지 봅니다(없으면 오류 — 컨트롤러 · 잠든 상자가 실리지 않는다). */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );

    private:
        /** @brief @p seconds 동안 간 거리를 벨트 그림에 반영합니다(게임 스레드). */
        void scrollBelt( float32 seconds );
        /** @brief 자기 오브젝트의 막는 강체에 이번 프레임의 면 속도를 줍니다. 하나라도 있으면 true 입니다. */
        bool driveBelt() const;
        /** @brief 겹친 것 하나를 옮깁니다(틱 뒤). @p offset 은 물리가 움직이지 않는 것이 이번에 갈 거리입니다. */
        void carry( const GameObject& occupant, const float3& offset ) const;

        /** @brief @p object 의 막는 강체입니다. 동적이 있으면 그것을, 없으면 정적 · 키네마틱을 돌려줍니다(막는 것이 없으면 nullptr). */
        template <typename TBody>
        static TBody* findSolidBody( const GameObject& object )
        {
            TBody* pFound = nullptr;
            object.forEachComponentOfType<TBody>( [&pFound]( TBody* pBody )
            {
                const bool bPreferred = pFound == nullptr || pBody->getBodyType() == PhysicsBodyType::Dynamic;
                if ( pBody->isTrigger() == false && bPreferred )
                    pFound = pBody;
            } );
            return pFound;
        }

        /** @brief 동적 강체를 실어 나릅니다. 벨트가 있으면 접촉이 옮기므로 깨우기만 합니다(잠든 바디는 접촉을 풀지 않는다). */
        template <typename TBody, typename TVector>
        static void carryBody( TBody& body, const TVector& flowVelocity, bool bSolidBelt )
        {
            const float32 speedSquared = flowVelocity.getLengthSquared();
            if ( speedSquared <= 0.0f )
                return;
            if ( bSolidBelt )
            {
                body.wake();
                return;
            }
            // 막는 벨트가 없는 흐름: 흐름 방향 성분만 흐름 속도로 맞추고 나머지(낙하)는 둔다. 위치를 덮어쓰지 않아 벽은 물리가 막는다.
            const TVector velocity = body.getLinearVelocity();
            body.setLinearVelocity( velocity + flowVelocity * ( 1.0f - velocity.dot( flowVelocity ) / speedSquared ) );
        }

    private:
        PROPERTY( Category = "Conveyor", DisplayName = "Velocity", Units = "m/s" )
        float3 _velocity{ 2.0f, 0.0f, 0.0f };

        PROPERTY( RuntimeState )
        float32 _beltTravel{ 0.0f }; ///< 벨트가 간 거리(m)를 그림 한 바퀴(메시 X 배율)로 감은 값

        PROPERTY( NoSave )
        float32 _pendingSeconds; ///< 틱이 쌓고 틱 뒤 옮기기가 쓰는 시간
        PROPERTY( NoSave )
        uint8 _bSolidBelt : 1; ///< 이번 틱에 면 속도를 준 막는 강체가 있다
    };

    namespace
    {
        /** @brief 벨트 그림 위치를 모든 게임의 상태 스냅샷에 싣는다. */
        const StatefulComponentAutoRegister<ConveyorComponent> s_conveyorComponentStateRegistration{ "ConveyorComponent" };
    } // namespace

    ConveyorComponent::ConveyorComponent( GameObject& owner )
        : Component{ owner }
        , _pendingSeconds{ 0.0f }
        , _bSolidBelt{ SW_FALSE }
    {
    }

    void ConveyorComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        OccupantIndex::requireOverlapSensor( getOwner(), "ConveyorComponent" );
    }

    void ConveyorComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _bSolidBelt                             = driveBelt() ? SW_TRUE : SW_FALSE;
        const GimmickTriggerComponent* pTrigger = getOwner().getComponent<GimmickTriggerComponent>();
        // 겹친 것도 벨트 그림도 없으면 틱 뒤 큐에 일을 올리지 않는다(겹침 목록은 게임 스레드의 겹침 사건만 바꾸고 틱은 읽어도 된다 — `kTickReadSafe`). 들어온 프레임은 다음 틱부터 옮긴다.
        const bool bOccupied = pTrigger != nullptr && pTrigger->getOccupants().empty() == false;
        if ( bOccupied == false && getOwner().getComponent<MeshComponent>() == nullptr )
        {
            _pendingSeconds = 0.0f;
            return;
        }
        // 겹친 것이 자기 틱에서 쓴 값 위에 더한다. 틱 뒤의 게임 스레드에서 처리한다. 같은 틱에서 쓰면 그쪽의 쓰기와 순서가 정해지지 않기 때문이다.
        _pendingSeconds += context.getDeltaTime().count();
        context.deferPostTickOnComponent( *this, []( ConveyorComponent& conveyor, GameObjectManager& manager )
        {
            const float32 seconds    = conveyor._pendingSeconds;
            conveyor._pendingSeconds = 0.0f;
            conveyor.scrollBelt( seconds );
            const GimmickTriggerComponent* pBeltTrigger = conveyor.getOwner().getComponent<GimmickTriggerComponent>();
            if ( pBeltTrigger == nullptr )
                return;
            for ( const GameObjectHandle& handle : pBeltTrigger->getOccupants() )
            {
                const GameObject* pOccupant = manager.resolveGameObject( handle );
                if ( pOccupant != nullptr )
                    conveyor.carry( *pOccupant, conveyor._velocity * seconds );
            }
        } );
    }

    void ConveyorComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void ConveyorComponent::scrollBelt( float32 seconds )
    {
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return;
        float3     position{};
        float3     scale{};
        quaternion rotation{};
        // shortcut: UV U 가 메시 X 폭 전체에 한 번 걸리는 상자 메시 전제, 다른 벨트 메시를 쓰면 타일 길이 칸을 더한다.
        const bool bUsable = pMesh->decomposeWorldMatrix( position, rotation, scale ) && scale._x > 0.0f;
        if ( bUsable == false )
            return;
        _beltTravel = MathUtil::repeat( _beltTravel + _velocity.dot( rotation.getRightVector() ) * seconds, scale._x );
        // 머티리얼이 없는 메시(헤드리스)는 거리만 센다. 같은 값이면 인스턴스는 사본을 다시 만들지 않는다.
        MaterialInstance* pMaterial = pMesh->getOrCreateMaterialInstance();
        if ( pMaterial != nullptr )
            pMaterial->setVectorParameter( hashed_string( "_uvOffset" ), float4{ -_beltTravel / scale._x, 0.0f, 0.0f, 0.0f } );
    }

    bool ConveyorComponent::driveBelt() const
    {
        bool bSolid = false;
        getOwner().forEachComponentOfType<RigidBodyComponent>( [this, &bSolid]( RigidBodyComponent* pBody )
        {
            if ( pBody->isTrigger() )
                return;
            pBody->addSurfaceVelocity( _velocity );
            bSolid = true;
        } );
        getOwner().forEachComponentOfType<RigidBody2DComponent>( [this, &bSolid]( RigidBody2DComponent* pBody )
        {
            if ( pBody->isTrigger() )
                return;
            pBody->addSurfaceVelocity( float2{ _velocity._x, _velocity._y } );
            bSolid = true;
        } );
        return bSolid;
    }

    void ConveyorComponent::carry( const GameObject& occupant, const float3& offset ) const
    {
        const bool bSolidBelt = _bSolidBelt == SW_TRUE;
        // 컨트롤러 · 동적 강체는 트랜스폼을 쓰지 않는다. 쓰면 순간이동이라 벽을 통과하고, 낙하 속도가 쌓이고, 잠 · 관성이 어긋난다.
        CharacterControllerComponent* pController = occupant.getComponent<CharacterControllerComponent>();
        if ( pController != nullptr )
        {
            pController->addSurfaceVelocity( _velocity );
            return;
        }
        CharacterController2DComponent* pController2D = occupant.getComponent<CharacterController2DComponent>();
        if ( pController2D != nullptr )
        {
            pController2D->addSurfaceVelocity( _velocity._x );
            return;
        }
        // 운동학 차는 자리를 모터가 든다. 트랜스폼만 옮기면 다음 틱이 되돌린다.
        KinematicVehicleComponent* pKinematicVehicle = occupant.getComponent<KinematicVehicleComponent>();
        if ( pKinematicVehicle != nullptr )
        {
            pKinematicVehicle->carryBy( offset );
            return;
        }
        // 막는 정적 · 키네마틱 바디는 지형이라 옮기지 않는다(Box2D 센서는 벨트 곁 벽 같은 정적 셰이프도 겹침으로 알린다).
        RigidBodyComponent* pBody = findSolidBody<RigidBodyComponent>( occupant );
        if ( pBody != nullptr )
        {
            if ( pBody->getBodyType() == PhysicsBodyType::Dynamic )
                carryBody( *pBody, _velocity, bSolidBelt );
            return;
        }
        RigidBody2DComponent* pBody2D = findSolidBody<RigidBody2DComponent>( occupant );
        if ( pBody2D != nullptr )
        {
            if ( pBody2D->getBodyType() == PhysicsBodyType::Dynamic )
                carryBody( *pBody2D, float2{ _velocity._x, _velocity._y }, bSolidBelt );
            return;
        }
        SceneComponent* pScene = occupant.getPrimarySceneComponent();
        if ( pScene != nullptr )
            pScene->setWorldPosition( pScene->getWorldPosition() + offset );
    }
} // namespace sw

#include "ConveyorComponent.cpp.gen.inl"
