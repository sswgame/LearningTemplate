#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/VisionConeComponent.h"

#include "Core/Math/Math.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/ThreatComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 남의 오브젝트를 숨기는 일이라 틱이 아니라 프레임 시스템에서 돈다. */
        class VisionConeSystem final : public ComponentFrameSystem<VisionConeSystem, VisionConeComponent, &VisionConeComponent::applyVisibility>
        {
        public:
            /** @brief 매니저의 프레임 시스템 키입니다. */
            static constexpr const utf8* kFrameSystemKey = "VisionConeSystem";
        };

        struct VisionConeInternal
        {
            /** @brief 렌더에서만 뺍니다(`SetActorHiddenInGame`). 외형 · 절단이 정한 메시 가시성은 건드리지 않고, 붙은 부품 오브젝트도 함께 뺍니다. */
            static void setHidden( GameObject& object, bool bHidden )
            {
                if ( object.isRenderHidden() == bHidden )
                    return;
                object.setRenderHidden( bHidden );
                object.forEachComponentOfType<MeshComponent>( []( MeshComponent* pMesh )
                { pMesh->markRenderStateDirty(); } );
                vector<GameObject*> listChild;
                object.getChildren( listChild );
                for ( GameObject* pChild : listChild )
                {
                    setHidden( *pChild, bHidden );
                }
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    VisionConeComponent::VisionConeComponent( GameObject& owner )
        : Component{ owner }
        , _listScratch{}
    {
        setCanEverTick( false );
    }

    bool VisionConeComponent::isVisible( const float3& eye, const float3& forward, const float3& target, float32 range, float32 halfAngleDegrees, float32 nearRadius )
    {
        const float32 distance = float3{ target._x - eye._x, 0.0f, target._z - eye._z }.getLength();
        if ( distance <= nearRadius )
            return true;
        return distance <= range && ThreatComponent::isFacing( eye, forward, target, Radians::fromDegrees( halfAngleDegrees ) );
    }

    void VisionConeComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        (void)VisionConeSystem::getOrCreate( manager );
    }

    void VisionConeComponent::onUnregister( GameObjectManager& manager )
    {
        VisionConeSystem::releaseIfUnused( manager );
        Component::onUnregister( manager );
    }

    void VisionConeComponent::applyVisibility( GameObjectManager& manager )
    {
        const SceneComponent* const pEye = getOwner().getPrimarySceneComponent();
        if ( pEye == nullptr )
            return;
        const float3 eye     = pEye->getWorldPosition();
        const float3 forward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pEye->getWorldMatrix() );
        int32        hidden  = 0;
        manager.forEachActiveRegistered<ThreatComponent>( _listScratch, [this, &eye, &forward, &hidden]( ThreatComponent& threat )
        {
            const SceneComponent* const pRoot = threat.getOwner().getPrimarySceneComponent();
            if ( pRoot == nullptr )
                return;
            const bool bHidden = threat.isDead() == false && isVisible( eye, forward, pRoot->getWorldPosition(), _range, _halfAngle, _nearRadius ) == false;
            if ( bHidden )
                ++hidden;
            VisionConeInternal::setHidden( threat.getOwner(), bHidden );
        } );
        _hiddenCount = hidden;
    }
} // namespace sw
