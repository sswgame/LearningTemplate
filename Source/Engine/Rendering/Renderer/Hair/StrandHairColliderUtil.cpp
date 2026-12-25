#include "pch.h"

#include "Engine/Rendering/Renderer/Hair/StrandHairColliderUtil.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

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
            /** @brief @p object 와 그 부모 가운데 처음 래그돌을 가진 것의 구 · 캡슐 바디를 @p outList 에 싣습니다. */
            static void gatherRagdoll( const GameObject& object, const IPhysicsScene3D& physics, vector<StrandHairCapsule>& outList )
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
                            outList.push_back( capsule );
                    }
                }
            }

            /** @brief @p point 에서 캡슐 겉까지의 거리입니다(안이면 음수). */
            static float32 computeSurfaceDistance( const float3& point, const StrandHairCapsule& capsule )
            {
                return ( point - float3::getClosestPointOnSegment( point, capsule._start, capsule._end ) ).getLength() - capsule._radius;
            }
        };
    } // namespace

    void StrandHairColliderUtil::collectDrawData( Scene& scene, vector<StrandHairDrawData>& outList )
    {
        outList.clear();
        GameObjectManager* pObjects = scene.getObjectManager();
        if ( pObjects == nullptr )
            return;
        const IPhysicsScene3D*    pPhysics = pObjects->getSubsystem<ScenePhysicsSubsystem>().findScene3D();
        vector<StrandHairCapsule> listCapsule;
        for ( const StrandHairComponent* pComponent : pObjects->getComponentRegistry().getAll<StrandHairComponent>() )
        {
            if ( pComponent == nullptr || pComponent->isActiveInHierarchy() == false )
                continue;
            StrandHairDrawData& data = outList.emplace_back();
            pComponent->writeDrawData( data );
            if ( pPhysics == nullptr )
                continue;
            listCapsule.clear();
            StrandHairColliderUtilInternal::gatherRagdoll( pComponent->getOwner(), *pPhysics, listCapsule );
            assignNearest( data._world.getTranslation(), listCapsule, data );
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

    void StrandHairColliderUtil::assignNearest( const float3& headCenter, vector<StrandHairCapsule>& listCapsule, StrandHairDrawData& outData )
    {
        VectorUtil::sort<SortStability::Stable>( listCapsule, [&headCenter]( const StrandHairCapsule& left, const StrandHairCapsule& right )
        {
            return StrandHairColliderUtilInternal::computeSurfaceDistance( headCenter, left ) < StrandHairColliderUtilInternal::computeSurfaceDistance( headCenter, right );
        } );
        outData._capsuleCount = MathUtil::min( static_cast<uint32>( listCapsule.size() ), static_cast<uint32>( SW_STRAND_HAIR_CAPSULE_CAPACITY ) );
        for ( uint32 capsuleIndex = 0; capsuleIndex < outData._capsuleCount; ++capsuleIndex )
        {
            outData._arrCapsule[capsuleIndex] = listCapsule[capsuleIndex];
        }
    }
} // namespace sw
