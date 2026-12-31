#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/PhysicsComponent.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class Water2DComponent
     * @brief 옆 시점(2D 물리)의 물 하나입니다(유니티 `BuoyancyEffector2D`). 사각 구역 안의 2D 동적 강체에 잠긴 넓이만큼의 부력과 물 저항 · 흐름을 줍니다.
     * @details 구역의 가운데는 이 컴포넌트의 월드 자리, 윗변이 수면이다. 3D 물(`WaterBodyComponent`)은 XZ 평면의 면이라 옆에서 보이지 않고 2D 씬의 바디를 모른다.
     *          그림은 같은 오브젝트의 반투명 스프라이트가 맡는다(배율 = `_size`). 부력은 바디의 셰이프를 수면에서 자른 넓이 × 밀도 × 중력이라 뜨고 가라앉기가 밀도 비로 정해지고,
     *          힘이 잠긴 넓이의 무게 중심에 걸려 기운 상자가 바로 선다. 수면이 평평하고 흐름이 일정해 잠든 바디는 그대로 재워 두고, 물이 바뀌면 깨운다.
     *          shortcut: 강체 컴포넌트가 있는 바디만 본다 — 파괴 조각(`Fracture2DComponent`)은 셰이프가 컴포넌트에 없다. 뜨는 조각이 필요하면 씬(`IPhysicsScene`)이 바디의 모양을 내준다.
     */
    REFLECT( Category = "Environment", DisplayName = "Water 2D", Tooltip = "Side-view water region that floats 2D rigid bodies", Meta = "Icon=Water, IconColor=Environment" )
    class Water2DComponent : public PhysicsComponent
    {
    public:
        REFLECT_BODY();

        explicit Water2DComponent( GameObject& owner )
            : PhysicsComponent{ owner, PhysicsComponentPhase::Joint }
        {
        }
        ~Water2DComponent() override = default;

    protected:
        void onRegister( GameObjectManager& manager ) override;
        void onPrePhysicsStep( const FixedStepContext& context );

    private:
        /** @brief 구역 안의 바디 @p body 하나에 부력 · 저항을 줍니다. 수면 높이는 @p surfaceHeight 입니다. */
        void applyBodyBuoyancy( const GameObjectManager& manager, IPhysicsScene2D& scene, PhysicsBodyHandle body, float32 surfaceHeight, float32 deltaTime ) const;

    private:
        PROPERTY( Category = "Water", Units = "m", Min = 0.01, Tooltip = "Region size (XY). The top edge is the water surface; the component position is the center", Meta = "Shape=None" )
        float2 _size{ 4.0f, 2.0f };
        PROPERTY( Category = "Water", Units = "m/s", Tooltip = "Flow velocity (XY); submerged bodies drift toward it" )
        float2 _flowVelocity{};
        PROPERTY( Category = "Water", Min = 0.0, Tooltip = "Same unit as the 2D material density: a body lighter than its area times this floats", Meta = "Units=kg/m2" )
        float32 _density{ PhysicsMaterialDef::kWaterDensity };
        PROPERTY( Category = "Water", Min = 0.0, Tooltip = "Share of the velocity relative to the flow that a fully submerged body loses per second", Meta = "Units=1/s" )
        float32 _linearDrag{ 2.0f };
        PROPERTY( Category = "Water", Min = 0.0, Tooltip = "Share of the spin that a fully submerged body loses per second", Meta = "Units=1/s" )
        float32 _angularDrag{ 2.0f };

        PROPERTY( NoSave )
        float2 _lastCenter{}; ///< 지난 걸음의 구역 가운데. 달라지면 구역의 잠든 바디를 깨운다
    };

    namespace
    {
        struct Water2DComponentInternal
        {
            static constexpr uint32  kRoundPointCount = 16; ///< 원을 대신하는 다각형의 점 수(넓이가 2.6 % 작다)
            static constexpr uint32  kMaxOutlinePoint = kRoundPointCount + 2;
            static constexpr float32 kCentroidShare   = 1.0f / 3.0f; ///< 삼각형의 무게 중심은 두 변 합의 1/3 이다

            /** @brief 셰이프의 볼록 윤곽입니다(월드). 수면에서 자르면 점이 하나 는다. */
            struct Outline
            {
                float2 _arrPoint[kMaxOutlinePoint + 1]{};
                uint32 _count{ 0 };

                void add( const float2& point ) { _arrPoint[_count++] = point; }
            };

            /** @brief 넓이와 그 무게 중심에 넓이를 곱한 값입니다(셰이프 여럿을 더한다). */
            struct AreaSum
            {
                float32 _area{ 0.0f };
                float2  _moment{};
            };

            static float2 rotate( const float2& value, float32 cosine, float32 sine ) { return float2{ value._x * cosine - value._y * sine, value._x * sine + value._y * cosine }; }

            /** @brief 셰이프의 볼록 윤곽을 한 방향으로 도는 차례로 만듭니다(바디 로컬). 넓이가 없는 체인이면 빈 윤곽입니다. */
            static Outline makeOutline( const PhysicsShapeDesc2D& shape )
            {
                Outline outline;
                switch ( shape._type )
                {
                    case PhysicsShapeType2D::Box:
                    {
                        outline.add( float2{ -shape._halfExtents._x, -shape._halfExtents._y } );
                        outline.add( float2{ shape._halfExtents._x, -shape._halfExtents._y } );
                        outline.add( float2{ shape._halfExtents._x, shape._halfExtents._y } );
                        outline.add( float2{ -shape._halfExtents._x, shape._halfExtents._y } );
                        break;
                    }
                    case PhysicsShapeType2D::Circle:
                    case PhysicsShapeType2D::Capsule:
                    {
                        // 캡슐은 원을 가로로 갈라 위 반쪽을 올리고 아래 반쪽을 내린 것이다.
                        const float32 halfHeight = shape._type == PhysicsShapeType2D::Capsule ? shape._halfHeight : 0.0f;
                        for ( uint32 index = 0; index < kRoundPointCount; ++index )
                        {
                            const float32 angle  = MathUtil::kTwoPi * ( static_cast<float32>( index ) + 0.5f ) / static_cast<float32>( kRoundPointCount );
                            const float32 offset = index < kRoundPointCount / 2 ? halfHeight : -halfHeight;
                            outline.add( float2{ MathUtil::cos( angle ) * shape._radius, MathUtil::sin( angle ) * shape._radius + offset } );
                        }
                        break;
                    }
                    case PhysicsShapeType2D::Polygon:
                    {
                        // 점의 차례는 저작한 대로라 섞여 있을 수 있다(Box2D 는 볼록 껍질을 쓴다) — 가운데에서 본 각으로 세운다.
                        float2 center{};
                        for ( const float2& point : shape._listPoint )
                        {
                            outline.add( point );
                            center += point * ( 1.0f / static_cast<float32>( shape._listPoint.size() ) );
                        }
                        VectorUtil::sortRange( outline._arrPoint, outline._arrPoint + outline._count, [&center]( const float2& left, const float2& right )
                        { return MathUtil::atan2( left._y - center._y, left._x - center._x ) < MathUtil::atan2( right._y - center._y, right._x - center._x ); } );
                        break;
                    }
                    case PhysicsShapeType2D::Chain:
                    {
                        break;
                    }
                }
                const float32 cosine = MathUtil::cos( shape._localAngle.radians() );
                const float32 sine   = MathUtil::sin( shape._localAngle.radians() );
                for ( uint32 index = 0; index < outline._count; ++index )
                {
                    outline._arrPoint[index] = shape._localPosition + rotate( outline._arrPoint[index], cosine, sine );
                }
                return outline;
            }

            /** @brief 윤곽에서 @p surfaceHeight 아래쪽만 남깁니다(반평면 하나로 자르기). */
            static Outline clipBelow( const Outline& outline, float32 surfaceHeight )
            {
                Outline clipped;
                for ( uint32 index = 0; index < outline._count; ++index )
                {
                    const float2& from       = outline._arrPoint[index];
                    const float2& to         = outline._arrPoint[( index + 1 ) % outline._count];
                    const bool    bFromBelow = from._y <= surfaceHeight;
                    if ( bFromBelow )
                        clipped.add( from );
                    if ( bFromBelow != ( to._y <= surfaceHeight ) )
                        clipped.add( from + ( to - from ) * ( ( surfaceHeight - from._y ) / ( to._y - from._y ) ) );
                }
                return clipped;
            }

            static void addArea( const Outline& outline, AreaSum& inoutSum )
            {
                for ( uint32 index = 2; index < outline._count; ++index )
                {
                    const float2& origin   = outline._arrPoint[0];
                    const float2  edgeA    = outline._arrPoint[index - 1] - origin;
                    const float2  edgeB    = outline._arrPoint[index] - origin;
                    const float32 triangle = MathUtil::abs( edgeA._x * edgeB._y - edgeA._y * edgeB._x ) * 0.5f;
                    inoutSum._area += triangle;
                    inoutSum._moment += ( origin + ( edgeA + edgeB ) * kCentroidShare ) * triangle;
                }
            }
        };
    } // namespace

    void Water2DComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStep<&Water2DComponent::onPrePhysicsStep>( manager, FixedStepGroup::PreStep );
    }

    void Water2DComponent::onPrePhysicsStep( const FixedStepContext& context )
    {
        IPhysicsScene2D* const         pScene   = context.getPhysics().findScene2D();
        const GameObjectManager* const pManager = findManager();
        if ( isSimulated() == false || pScene == nullptr )
            return;
        const float3 position = getWorldPosition();
        const float2 center{ position._x, position._y };
        const bool   bRebuilt = consumeRebuild();
        const bool   bChanged = bRebuilt || center != _lastCenter;
        _lastCenter           = center;

        PhysicsShapeDesc2D region;
        region._halfExtents = _size * 0.5f;
        vector<PhysicsBodyHandle> listBody;
        (void)pScene->overlapShape( region, center, 0.0f, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, listBody ); // 수는 목록에 있다
        for ( const PhysicsBodyHandle& body : listBody )
        {
            if ( pScene->getBodyType( body ) != PhysicsBodyType::Dynamic )
                continue;
            if ( bChanged )
                pScene->wakeBody( body );
            if ( pScene->isBodySleeping( body ) == false )
                applyBodyBuoyancy( *pManager, *pScene, body, center._y + region._halfExtents._y, context.getFixedDeltaTime().count() );
        }
    }

    void Water2DComponent::applyBodyBuoyancy( const GameObjectManager& manager, IPhysicsScene2D& scene, PhysicsBodyHandle body, float32 surfaceHeight, float32 deltaTime ) const
    {
        using Internal                     = Water2DComponentInternal;
        const GameObject* const     pOwner = manager.findGameObjectByID( scene.getBodyUserData( body ) );
        const RigidBody2DComponent* pRigid = nullptr;
        if ( pOwner != nullptr )
        {
            pOwner->forEachComponentOfType<RigidBody2DComponent>( [&pRigid, body]( const RigidBody2DComponent* pCandidate )
            {
                if ( pCandidate->getBodyHandle() == body )
                    pRigid = pCandidate;
            } );
        }
        float2     position{};
        float32    angle{ 0.0f };
        float3     worldPosition{};
        quaternion worldRotation{};
        float3     worldScale{};
        const bool bHasShape = pRigid != nullptr && PhysicsComponent::readWorldPose( *pRigid, worldPosition, worldRotation, worldScale );
        if ( bHasShape == false || scene.tryGetBodyTransform( body, position, angle ) == false )
            return;

        const float32     cosine = MathUtil::cos( angle );
        const float32     sine   = MathUtil::sin( angle );
        Internal::AreaSum whole;
        Internal::AreaSum submerged;
        for ( const PhysicsShapeDesc2D& shape : pRigid->getShapes() )
        {
            Internal::Outline outline = Internal::makeOutline( PhysicsComponent::makeScaledShape( shape, worldScale ) );
            for ( uint32 index = 0; index < outline._count; ++index )
            {
                outline._arrPoint[index] = position + Internal::rotate( outline._arrPoint[index], cosine, sine );
            }
            Internal::addArea( outline, whole );
            Internal::addArea( Internal::clipBelow( outline, surfaceHeight ), submerged );
        }
        if ( submerged._area <= 0.0f )
            return;
        const float2  lift             = scene.getGravity() * ( -_density * submerged._area * pRigid->getGravityFactor() * deltaTime );
        const float32 submergedShare   = submerged._area / whole._area;
        const float32 linearKeep       = 1.0f / ( 1.0f + _linearDrag * submergedShare * deltaTime ); // 걸음 크기와 무관하게 속도를 뒤집지 않는다
        const float2  relativeVelocity = scene.getLinearVelocity( body ) - _flowVelocity;
        scene.addImpulseAtPoint( body, lift, submerged._moment * ( 1.0f / submerged._area ) );
        scene.addImpulse( body, relativeVelocity * ( ( linearKeep - 1.0f ) * scene.getBodyMass( body ) ) );
        scene.setAngularVelocity( body, scene.getAngularVelocity( body ) / ( 1.0f + _angularDrag * submergedShare * deltaTime ) );
    }
} // namespace sw

#include "Water2DComponent.cpp.gen.inl"
