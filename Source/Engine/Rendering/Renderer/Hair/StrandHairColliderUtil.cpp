#include "pch.h"

#include "Engine/Rendering/Renderer/Hair/StrandHairColliderUtil.h"

#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Physics/Asset/PhysicsAsset.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/Scene.h"

namespace sw
{
    namespace
    {
        struct StrandHairColliderUtilInternal
        {
            /** @brief @p object 와 그 부모 가운데 처음 래그돌을 가진 것의 구 · 캡슐 바디를 @p headCenter 에 겉이 가까운 차례로 상한까지 @p outData 에 담습니다(`StrandHairCapsulePicker`). */
            static void gatherNearestRagdoll( const GameObject& object, const IPhysicsScene3D& physics, const float3& headCenter, StrandHairDrawData& outData )
            {
                const RagdollComponent* pRagdoll = nullptr;
                for ( const GameObject* pObject = &object; pObject != nullptr && pRagdoll == nullptr; pObject = pObject->getParent() )
                {
                    pRagdoll = pObject->getComponent<RagdollComponent>();
                }
                if ( pRagdoll == nullptr || pRagdoll->findPhysicsAsset() == nullptr )
                    return;
                const vector<PhysicsAssetBodyDef>& listBody = pRagdoll->findPhysicsAsset()->_listBody;
                const vector<PhysicsBodyHandle>&   listID   = pRagdoll->getRagdoll()._listBody;
                StrandHairCapsulePicker            picker{ headCenter };
                for ( size_t bodyIndex = 0; bodyIndex < listID.size() && bodyIndex < listBody.size(); ++bodyIndex )
                {
                    float3     position;
                    quaternion rotation;
                    if ( physics.getBodyTransform( listID[bodyIndex], position, rotation ) == false )
                        continue;
                    for ( const PhysicsShapeDesc3D& shape : listBody[bodyIndex]._listShape )
                    {
                        StrandHairCapsule capsule{};
                        if ( StrandHairColliderUtil::tryMakeCapsule( shape, position, rotation, capsule ) )
                            picker.offer( capsule );
                    }
                }
                picker.writeTo( outData );
            }
        };
    } // namespace

    void StrandHairCapsulePicker::offer( const StrandHairCapsule& capsule )
    {
        _nearest.offer( StrandHairColliderUtil::computeSurfaceDistance( _headCenter, capsule ), capsule );
    }

    void StrandHairCapsulePicker::writeTo( StrandHairDrawData& outData ) const
    {
        outData._capsuleCount = _nearest.size();
        for ( uint32 capsuleIndex = 0; capsuleIndex < _nearest.size(); ++capsuleIndex )
        {
            outData._arrCapsule[capsuleIndex] = _nearest[capsuleIndex];
        }
    }

    void StrandHairColliderUtil::collectDrawData( Scene& scene, vector<StrandHairDrawData>& outList )
    {
        outList.clear();
        GameObjectManager* pObjects = scene.getObjectManager();
        if ( pObjects == nullptr )
            return;
        const IPhysicsScene3D* pPhysics = pObjects->getSubsystem<ScenePhysicsSubsystem>().findScene3D();
        for ( const StrandHairComponent* pComponent : pObjects->getComponentRegistry().getAll<StrandHairComponent>() )
        {
            if ( pComponent == nullptr || pComponent->isActiveInHierarchy() == false )
                continue;
            StrandHairDrawData& data = outList.emplace_back();
            pComponent->writeDrawData( data );
            if ( pPhysics != nullptr )
                StrandHairColliderUtilInternal::gatherNearestRagdoll( pComponent->getOwner(), *pPhysics, data._world.getTranslation(), data );
        }
    }

    bool StrandHairColliderUtil::tryMakeCapsule( const PhysicsShapeDesc3D& shape, const float3& bodyPosition, const quaternion& bodyRotation, StrandHairCapsule& outCapsule )
    {
        if ( shape._type != PhysicsShapeType3D::Sphere && shape._type != PhysicsShapeType3D::Capsule )
            return false;
        const float3     center   = bodyPosition + float3::transform( shape._localPosition, bodyRotation );
        const quaternion rotation = bodyRotation * quaternion::makeFromYawPitchRoll( shape._localRotation );
        const float32    reach    = shape._type == PhysicsShapeType3D::Capsule ? shape._halfHeight : 0.0f;
        const float3     axis     = float3::transform( float3{ 0.0f, reach, 0.0f }, rotation );
        outCapsule._start         = center - axis;
        outCapsule._end           = center + axis;
        outCapsule._radius        = shape._radius;
        return true;
    }

    float32 StrandHairColliderUtil::computeSurfaceDistance( const float3& point, const StrandHairCapsule& capsule )
    {
        return ( point - float3::getClosestPointOnSegment( point, capsule._start, capsule._end ) ).getLength() - capsule._radius;
    }
} // namespace sw
