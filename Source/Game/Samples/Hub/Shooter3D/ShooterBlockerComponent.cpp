#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterBlockerComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Ray.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

namespace sw
{
    bool ShooterArenaBox::intersectRay( const Ray& ray, float32 maxDistance, float32& outDistance, float3& outNormal ) const
    {
        Ray local;
        local._origin    = toBoxSpace( ray._origin );
        local._direction = toBoxDirection( ray._direction );
        float32 distance = 0.0f;
        if ( Ray::intersectAABB( local, _halfSize * -1.0f, _halfSize, maxDistance, distance ) == false )
            return false;
        // 닿은 면은 반 크기로 나눈 자리가 가장 큰 축이다(비스듬히 맞아도 그 면의 법선이다).
        const float3  point = local.getPoint( distance );
        const float3  ratio{ _halfSize._x > 0.0f ? point._x / _halfSize._x : 0.0f, _halfSize._y > 0.0f ? point._y / _halfSize._y : 0.0f,
                             _halfSize._z > 0.0f ? point._z / _halfSize._z : 0.0f };
        const float32 sizeX = MathUtil::abs( ratio._x );
        const float32 sizeY = MathUtil::abs( ratio._y );
        const float32 sizeZ = MathUtil::abs( ratio._z );
        float3        localNormal{ 0.0f, 0.0f, ratio._z >= 0.0f ? 1.0f : -1.0f };
        if ( sizeX >= sizeY && sizeX >= sizeZ )
            localNormal = float3{ ratio._x >= 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f };
        else if ( sizeY >= sizeZ )
            localNormal = float3{ 0.0f, ratio._y >= 0.0f ? 1.0f : -1.0f, 0.0f };
        outDistance = distance;
        outNormal   = fromBoxDirection( localNormal );
        return true;
    }

    void ShooterBlockerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        syncBody();
    }

    void ShooterBlockerComponent::syncBody()
    {
        GameObject& owner = getOwner();
        // 강체는 이 상자의 런타임 사본이다 — 다시 시작(핫 리로드)하면 만든 것을 다시 맞춘다. 붙이지 않은 씬 컴포넌트라 월드 배율이 1 이고, 셰이프 반 크기가 곧 상자다.
        RigidBodyComponent* pBody = owner.getComponent<RigidBodyComponent>();
        if ( pBody == nullptr )
            pBody = owner.addComponent<RigidBodyComponent>();
        if ( pBody == nullptr )
        {
            SW_LOG_ERROR_ID( "ShooterBlockerComponent.BlockerCouldNotAdd", "Blocker '%#' could not add its static body - shots and ragdolls pass through it", owner.getName().c_str() );
            return;
        }
        const ShooterArenaBox box = computeBox();
        PhysicsShapeDesc3D    shape;
        shape._type        = PhysicsShapeType3D::Box;
        shape._halfExtents = _halfSize;
        pBody->setBodyType( PhysicsBodyType::Static );
        pBody->setLayer( _bodyLayer );
        pBody->setShape( shape );
        // 강체는 씬 자리이고 상자와 같은 축이다(행 0 · 1 · 2 가 상자의 X · 위 · Z) — 판정 상자와 물리 질의 · 래그돌이 같은 벽을 본다.
        const GameObjectManager* const pManager = owner.getManager();
        float4x4                       world    = float4x4::Identity;
        world._11                               = box._axisX._x;
        world._12                               = box._axisX._y;
        world._13                               = box._axisX._z;
        world._31                               = box._axisZ._x;
        world._32                               = box._axisZ._y;
        world._33                               = box._axisZ._z;
        world.setTranslation( pManager->getWorldOrigin().toLocal( box._center ) );
        pBody->setWorldTransform( world );
    }

    bool ShooterBlockerComponent::isBlocking() const
    {
        const SceneComponent* pScene = findOwnerScene();
        return pScene == nullptr || pScene->isActiveInHierarchy();
    }

    ShooterArenaBox ShooterBlockerComponent::computeBox() const
    {
        const GameObject&     owner  = getOwner();
        const SceneComponent* pScene = findOwnerScene();
        ShooterArenaBox       box{};
        box._halfSize = _halfSize;
        box._ownerID  = owner.getObjectID();
        if ( pScene == nullptr )
            return box;
        box._center = owner.getManager()->getWorldOrigin().toAbsolute( pScene->getWorldPosition() );
        // 요만 딴다 — 행 0 이 오브젝트 +X 의 월드 방향(배율 포함)이다. 위(행 1)가 세로가 아니면 몸 이동의 수평 판정과 어긋나므로 데이터 오류다.
        const float4x4 world = pScene->getWorldMatrix();
        const float3   axisX{ world._11, 0.0f, world._13 };
        const float3   axisUp        = float3{ world._21, world._22, world._23 };
        const float32  upLength      = axisUp.getLength();
        const bool     bAxisTooShort = axisX.getLengthSquared() <= MathUtil::kEpsilon || upLength <= MathUtil::kEpsilon;
        if ( bAxisTooShort || MathUtil::abs( axisUp._y ) < upLength * ( 1.0f - MathUtil::kLooseEpsilon ) )
        {
            SW_LOG_ERROR_ID( "ShooterBlockerComponent.BlockerTilted", "Blocker '%#' is tilted off the vertical axis - only its yaw turns the box", owner.getName().c_str() );
            if ( axisX.getLengthSquared() <= MathUtil::kEpsilon )
                return box;
        }
        box._axisX = float3{ axisX }.normalized();
        box._axisZ = box._axisX.cross( float3{ 0.0f, 1.0f, 0.0f } );
        return box;
    }
} // namespace sw
