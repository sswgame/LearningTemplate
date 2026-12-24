#include "pch.h"

#include "Engine/World/Object/Component/SceneLinkComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/SceneWorldMemberComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    namespace
    {
        struct SceneLinkComponentInternal
        {
            /** @brief 링크 자세입니다. 배율 축이 0 이어도 자리는 있으므로 회전은 항등으로 둡니다. */
            static void readPose( const SceneComponent& component, float3& outPosition, quaternion& outRotation )
            {
                float3 scale{};
                if ( component.decomposeWorldMatrix( outPosition, outRotation, scale ) )
                    return;
                outPosition = component.getWorldPosition();
                outRotation = quaternion::Identity;
            }

            static bool isInside( const float3& halfExtents, const float3& local )
            {
                return MathUtil::abs( local._x ) <= halfExtents._x && MathUtil::abs( local._y ) <= halfExtents._y && MathUtil::abs( local._z ) <= halfExtents._z;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    SceneLinkComponent::SceneLinkComponent( GameObject& owner )
        : SceneComponent{ owner }
    {
    }

    optional<SceneLinkTransform> SceneLinkComponent::computeTransform() const
    {
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pExit    = pManager != nullptr ? pManager->resolveGameObject( getExit() ) : nullptr;
        if ( pExit == nullptr )
            return nullopt;
        const SceneComponent* pExitPose = pExit->getComponent<SceneLinkComponent>();
        if ( pExitPose == nullptr )
            pExitPose = pExit->getPrimarySceneComponent();
        if ( pExitPose == nullptr )
            return nullopt;
        float3     entryPosition{};
        float3     exitPosition{};
        quaternion entryRotation{};
        quaternion exitRotation{};
        SceneLinkComponentInternal::readPose( *this, entryPosition, entryRotation );
        SceneLinkComponentInternal::readPose( *pExitPose, exitPosition, exitRotation );
        return SceneLinkTransform::make( entryPosition, entryRotation, exitPosition, exitRotation, _boundary == SceneLinkBoundary::Rectangle );
    }

    bool SceneLinkComponent::isCrossing( const float3& previous, const float3& current ) const
    {
        float3     position{};
        quaternion rotation{};
        SceneLinkComponentInternal::readPose( *this, position, rotation );
        const quaternion toLocal = rotation.conjugate();
        return isCrossingLocal( _boundary, _halfExtents, toLocal.rotateVector( previous - position ), toLocal.rotateVector( current - position ) );
    }

    bool SceneLinkComponent::isCrossingLocal( SceneLinkBoundary boundary, const float3& halfExtents, const float3& previous, const float3& current )
    {
        const float3 half = halfExtents + float3{ kBoundaryTolerance, kBoundaryTolerance, kBoundaryTolerance };
        if ( boundary == SceneLinkBoundary::Box )
            return SceneLinkComponentInternal::isInside( half, previous ) != SceneLinkComponentInternal::isInside( half, current );

        if ( previous._z < 0.0f || current._z >= 0.0f )
            return false;
        // 평면을 지난 점이 사각형 안이어야 한다 — 문 옆으로 돌아 평면을 지난 것은 넘은 것이 아니다.
        const float32 fraction = previous._z / ( previous._z - current._z );
        const float3  hit      = float3::lerp( previous, current, fraction );
        return MathUtil::abs( hit._x ) <= half._x && MathUtil::abs( hit._y ) <= half._y;
    }

    bool SceneLinkComponent::traverse( GameObject& traveler )
    {
        const bool bWaitForOtherSide = _transition == SceneLinkTransition::Loading && needsLoad() && _state != SceneLinkState::Open;
        if ( bWaitForOtherSide )
        {
            const SceneComponent* const    pRoot    = traveler.getPrimarySceneComponent();
            const GameObjectManager* const pOrigins = findManager();
            if ( pRoot == nullptr || pOrigins == nullptr )
                return false;
            // 기다리는 동안 다시 넘어도 처음 넘은 자리를 둔다
            const float3 position = pOrigins->getWorldOrigin().toAbsolute( pRoot->getWorldPosition() );
            VectorUtil::addUniqueBy<&PendingTraveler::_traveler>( _listPending, PendingTraveler{ traveler.getHandle(), position } );
            return true;
        }
        const optional<SceneLinkTransform> link     = computeTransform();
        GameObjectManager* const           pManager = findMutableManager();
        if ( link.has_value() == false || pManager == nullptr )
            return false;
        pManager->traverseLink( traveler, *link );
        // 핸들 출구(`_destination`)는 같은 세계 안이다. 세계를 올리는 링크 · 이름 출구만 든 세계를 바꾼다(빈 이름 = 바탕 씬).
        if ( isWorldLink() || _exitName.empty() == false )
        {
            SceneWorldMemberComponent* pMember = traveler.getComponent<SceneWorldMemberComponent>();
            if ( pMember == nullptr )
                pMember = traveler.addComponent<SceneWorldMemberComponent>();
            if ( pMember != nullptr )
                pMember->setWorldName( _worldName );
        }
        return true;
    }
} // namespace sw
