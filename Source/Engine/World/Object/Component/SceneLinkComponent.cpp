#include "pch.h"

#include "Engine/World/Object/Component/SceneLinkComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/SubLevelMemberComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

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

    SceneLinkComponent::SceneLinkComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _bPreloadSignal{ SW_FALSE }
        , _bSeeThrough{ SW_TRUE }
    {
    }

    void SceneLinkComponent::connectSeamless( const OtherSide& otherSide )
    {
        const float32 scale = _preloadDistance > 0.0f ? otherSide._preloadDistance / _preloadDistance : 1.0f;
        _transition         = SceneLinkTransition::Seamless;
        _destination        = GameObjectHandle{};
        _worldName          = otherSide._worldName;
        _worldScene         = otherSide._worldScene;
        _worldPosition      = otherSide._worldPosition;
        _worldRotation      = otherSide._worldRotation;
        _exitName           = otherSide._exitName;
        _preloadDistance    = otherSide._preloadDistance;
        _openDistance *= scale;
        _releaseDistance *= scale;
        _bSeeThrough = otherSide._bSeeThrough ? SW_TRUE : SW_FALSE;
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
        return findCrossingLocal( boundary, halfExtents, previous, current ).has_value();
    }

    optional<float32> SceneLinkComponent::findCrossingLocal( SceneLinkBoundary boundary, const float3& halfExtents, const float3& previous, const float3& current )
    {
        const float3 half = halfExtents + float3{ kBoundaryTolerance, kBoundaryTolerance, kBoundaryTolerance };
        if ( boundary == SceneLinkBoundary::Box )
        {
            const bool bFromInside = SceneLinkComponentInternal::isInside( half, previous );
            if ( bFromInside == SceneLinkComponentInternal::isInside( half, current ) )
                return nullopt;
            // 축마다의 판(slab) 구간을 겹친다: 안에서 나가면 끝, 밖에서 들어가면 처음이 넘는 자리다
            float32       enter      = 0.0f;
            float32       leave      = 1.0f;
            const float3  delta      = current - previous;
            const float32 arrStart[] = { previous._x, previous._y, previous._z };
            const float32 arrDelta[] = { delta._x, delta._y, delta._z };
            const float32 arrHalf[]  = { half._x, half._y, half._z };
            for ( uint32 axis = 0; axis < 3; ++axis )
            {
                if ( MathUtil::abs( arrDelta[axis] ) <= MathUtil::kEpsilon )
                    continue;
                const float32 toLow  = ( -arrHalf[axis] - arrStart[axis] ) / arrDelta[axis];
                const float32 toHigh = ( arrHalf[axis] - arrStart[axis] ) / arrDelta[axis];
                enter                = MathUtil::max( enter, MathUtil::min( toLow, toHigh ) );
                leave                = MathUtil::min( leave, MathUtil::max( toLow, toHigh ) );
            }
            return bFromInside ? leave : enter;
        }

        if ( previous._z < 0.0f || current._z >= 0.0f )
            return nullopt;
        // 평면을 지난 점이 사각형 안이어야 한다 — 문 옆으로 돌아 평면을 지난 것은 넘은 것이 아니다.
        const float32 fraction = previous._z / ( previous._z - current._z );
        const float3  hit      = float3::lerp( previous, current, fraction );
        if ( MathUtil::abs( hit._x ) > half._x || MathUtil::abs( hit._y ) > half._y )
            return nullopt;
        return fraction;
    }

    optional<SceneLinkComponent::Path> SceneLinkComponent::findPath( const float3& from, const float3& target ) const
    {
        const optional<SceneLinkTransform> link = computeTransform();
        if ( link.has_value() == false )
            return nullopt;
        const float3  apparent = link->inverseTransformPoint( target );
        const float32 length   = ( apparent - from ).getLength();
        if ( length >= ( target - from ).getLength() )
            return nullopt;
        float3     position{};
        quaternion rotation{};
        SceneLinkComponentInternal::readPose( *this, position, rotation );
        const quaternion        toLocal  = rotation.conjugate();
        const optional<float32> fraction = findCrossingLocal( _boundary, _halfExtents, toLocal.rotateVector( from - position ), toLocal.rotateVector( apparent - position ) );
        if ( fraction.has_value() == false )
            return nullopt;
        optional<Path> path{ std::in_place };
        path->_apparentPosition = apparent;
        path->_entryPoint       = float3::lerp( from, apparent, *fraction );
        path->_exitPoint        = link->transformPoint( path->_entryPoint );
        path->_length           = length;
        return path;
    }

    optional<SceneLinkComponent::Path> SceneLinkComponent::findShortestPath( const GameObjectManager& manager, const float3& from, const float3& target )
    {
        optional<Path> shortest;
        for ( const SceneLinkComponent* pLink : manager.getComponentRegistry().getAll<SceneLinkComponent>() )
        {
            if ( pLink->_state != SceneLinkState::Open || pLink->isActiveInHierarchy() == false )
                continue;
            const optional<Path> path = pLink->findPath( from, target );
            if ( path.has_value() == false )
                continue;
            if ( shortest.has_value() == false || path->_length < shortest->_length )
                shortest = path;
        }
        return shortest;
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
            VectorUtil::addUniqueBy<&SceneLinkPendingTraveler::_traveler>( _listPending, SceneLinkPendingTraveler{ traveler.getHandle(), position } );
            return true;
        }
        const optional<SceneLinkTransform> link     = computeTransform();
        GameObjectManager* const           pManager = findMutableManager();
        if ( link.has_value() == false || pManager == nullptr )
            return false;
        pManager->traverseLink( traveler, *link );
        // 핸들 출구(`_destination`)는 같은 세계 안이다. 세계를 올리는 링크 · 이름 출구만 든 세계를 바꾼다(빈 이름 = 바탕 씬).
        if ( isWorldLink() || _exitName.empty() == false )
            SubLevelMemberComponent::assign( traveler, _worldName );
        return true;
    }
} // namespace sw
