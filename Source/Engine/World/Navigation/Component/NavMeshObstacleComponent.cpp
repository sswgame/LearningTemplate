#include "pch.h"

#include "Engine/World/Navigation/Component/NavMeshObstacleComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    namespace
    {
        struct NavMeshObstacleComponentInternal
        {
            /** @brief 원기둥을 뚫는 다각형의 꼭짓점 수입니다. */
            static constexpr uint32 kCylinderSideCount = 8;
            /** @brief 회전이 이보다 바뀌면 다시 뚫습니다(라디안). */
            static constexpr float32 kTurnThreshold = 0.1f;

            /** @brief 장애물 크기에 쓰는 월드 배율입니다. 행렬 축 길이 대신 계층 배율로 맞춘 값이라 회전해도 저작한 크기 그대로 뚫는다. */
            static float3 readWorldScale( const SceneComponent& scene )
            {
                float3     position{};
                quaternion rotation{};
                float3     scale{};
                (void)scene.decomposeWorldMatrix( position, rotation, scale ); // 축이 0 이면 행렬 배율 그대로 — 납작한 부피다
                return scale;
            }

            /** @brief 저작한 반 크기 @p halfExtents 에 월드 배율 @p scale 을 곱한 반 크기입니다. 원기둥은 X 반지름을 XZ 배율 중 큰 쪽으로 늘려 X · Z 에 같이 둔다. */
            static float3 computeScaledHalfExtents( NavObstacleShape shape, const float3& halfExtents, const float3& scale )
            {
                const float32 halfHeight = halfExtents._y * MathUtil::abs( scale._y );
                if ( shape == NavObstacleShape::Cylinder )
                {
                    const float32 radius = halfExtents._x * MathUtil::max( MathUtil::abs( scale._x ), MathUtil::abs( scale._z ) );
                    return float3{ radius, halfHeight, radius };
                }
                return float3{ halfExtents._x * MathUtil::abs( scale._x ), halfHeight, halfExtents._z * MathUtil::abs( scale._z ) };
            }

            /**
             * @brief 월드 행렬 @p world 의 +X 축이 XZ 평면에서 향하는 각입니다 — 장애물 캐시 상자의 요(`NavCacheObstacleDesc::_yaw`, Detour `addBoxObstacle` 의 yRadians).
             * @details Detour 는 요 a 인 상자의 +X 축을 월드 (cos a, -sin a) 에 둔다. 그래서 축 (x, z) 의 요는 atan2( -z, x ) 다.
             */
            static float32 computeBoxYaw( const float4x4& world )
            {
                // 오브젝트의 +X 축이 XZ 평면에서 향하는 각 — 요(Y 축 회전)다.
                const float3 axisX = float3::transformVector( float3{ 1.0f, 0.0f, 0.0f }, world );
                return MathUtil::atan2( -axisX._z, axisX._x );
            }
        };
    } // namespace

    NavMeshObstacleComponent::NavMeshObstacleComponent( GameObject& owner )
        : Component{ owner }
        , _bCarved{ SW_FALSE }
        , _bShapeDirty{ SW_FALSE }
        , _reserved{ 0 }
        , _carvedYaw{ 0.0f }
        , _volume{}
        , _pSeenScene{ nullptr }
        , _carvedBounds{}
        , _carvedPosition{}
        , _seenTransformVersion{ 0 }
    {
    }

    void NavMeshObstacleComponent::onUnregister( GameObjectManager& manager )
    {
        manager.getSubsystem<SceneNavigationSubsystem>().releaseObstacle( *this );
        Component::onUnregister( manager );
    }

    void NavMeshObstacleComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        _bShapeDirty = SW_TRUE;
    }

    void NavMeshObstacleComponent::setShape( NavObstacleShape shape )
    {
        _shape       = shape;
        _bShapeDirty = SW_TRUE;
    }

    void NavMeshObstacleComponent::setHalfExtents( const float3& halfExtents )
    {
        _halfExtents = halfExtents;
        _bShapeDirty = SW_TRUE;
    }

    void NavMeshObstacleComponent::setCenter( const float3& center )
    {
        _center      = center;
        _bShapeDirty = SW_TRUE;
    }

    bool NavMeshObstacleComponent::tryMakeVolume( NavConvexVolume& outVolume ) const
    {
        outVolume._listPoint.clear();
        const SceneComponent* pScene = findOwnerScene();
        if ( pScene == nullptr )
            return false;
        const float4x4 world       = pScene->getWorldMatrix();
        const float3   worldCenter = float3::transform( _center, world );
        const float3   scaledHalf  = NavMeshObstacleComponentInternal::computeScaledHalfExtents( _shape, _halfExtents, NavMeshObstacleComponentInternal::readWorldScale( *pScene ) );
        outVolume._minY            = worldCenter._y - scaledHalf._y;
        outVolume._maxY            = worldCenter._y + scaledHalf._y;
        outVolume._area            = NavigationConstant::kNotWalkableArea;
        if ( _shape == NavObstacleShape::Box )
        {
            // 발자국 네 모서리 — 오브젝트 회전 · 배율을 따른다(기울면 XZ 로 눌린 사각형).
            const float32 arrSignX[4] = { -1.0f, 1.0f, 1.0f, -1.0f };
            const float32 arrSignZ[4] = { -1.0f, -1.0f, 1.0f, 1.0f };
            for ( uint32 cornerIndex = 0; cornerIndex < 4; ++cornerIndex )
            {
                const float3 local{ _center._x + arrSignX[cornerIndex] * _halfExtents._x, _center._y, _center._z + arrSignZ[cornerIndex] * _halfExtents._z };
                outVolume._listPoint.push_back( float3::transform( local, world ) );
            }
        }
        else
        {
            const float32 radius = scaledHalf._x;
            for ( uint32 sideIndex = 0; sideIndex < NavMeshObstacleComponentInternal::kCylinderSideCount; ++sideIndex )
            {
                const float32 angle = 2.0f * MathUtil::kPi * static_cast<float32>( sideIndex ) / static_cast<float32>( NavMeshObstacleComponentInternal::kCylinderSideCount );
                outVolume._listPoint.push_back( float3{ worldCenter._x + MathUtil::cos( angle ) * radius, worldCenter._y, worldCenter._z + MathUtil::sin( angle ) * radius } );
            }
        }
        // 무한 · NaN 변환(폭주한 물리 · 0 배율의 역행렬)이면 부피를 내지 않는다. 내면 그 장애물이 베이크 칠하기까지 간다.
        if ( outVolume.isValid() )
            return true;
        outVolume._listPoint.clear();
        return false;
    }

    bool NavMeshObstacleComponent::refreshVolume()
    {
        const GameObject&     owner  = getOwner();
        const SceneComponent* pScene = findOwnerScene();
        if ( pScene == nullptr )
        {
            _volume._listPoint.clear();
            _pSeenScene = nullptr;
            return false;
        }
        const uint32 version    = pScene->getWorldTransformVersion();
        const bool   bUnchanged = pScene == _pSeenScene && version == _seenTransformVersion && _bShapeDirty == SW_FALSE;
        if ( bUnchanged )
            return false;
        _pSeenScene           = pScene;
        _seenTransformVersion = version;
        if ( tryMakeVolume( _volume ) == false )
            return false;
        // 든 부피는 내비메시와 같은 절대 자리다 — 원점을 옮겨도(루트가 옮겨져 변경 번호가 바뀐다) 같은 값이라 다시 뚫지 않는다.
        const WorldOrigin& origin = owner.getManager()->getWorldOrigin();
        for ( float3& point : _volume._listPoint )
        {
            point = origin.toAbsolute( point );
        }
        _volume._minY = static_cast<float32>( static_cast<float64>( _volume._minY ) + origin._position._y );
        _volume._maxY = static_cast<float32>( static_cast<float64>( _volume._maxY ) + origin._position._y );
        return true;
    }

    bool NavMeshObstacleComponent::tryCarve( float32 moveThreshold, AABB& outReleasedBounds )
    {
        // 따르는 트랜스폼(칸의 변경 번호)도 모양도 그대로인 뚫린 장애물은 부피를 다시 만들지 않고 건너뛴다 — 정수 비교 하나다.
        const bool bVolumeChanged = refreshVolume();
        if ( bVolumeChanged == false && _bCarved == SW_TRUE )
            return false;
        if ( _volume._listPoint.size() < 2 )
            return false;
        const AABB    bounds   = _volume.computeBounds();
        const float3  center   = ( bounds._min + bounds._max ) * 0.5f;
        const float32 yaw      = OrientationUtil::computeYaw( _volume._listPoint[1] - _volume._listPoint[0] );
        const bool    bMoved   = ( center - _carvedPosition ).getLength() > moveThreshold;
        const bool    bTurned  = MathUtil::abs( MathUtil::wrapAngle( yaw - _carvedYaw ) ) > NavMeshObstacleComponentInternal::kTurnThreshold;
        const bool    bChanged = _bCarved == SW_FALSE || _bShapeDirty == SW_TRUE || bMoved || bTurned;
        if ( bChanged == false )
            return false;
        outReleasedBounds = _bCarved == SW_TRUE ? _carvedBounds : AABB::empty();
        _carvedBounds     = bounds;
        _carvedPosition   = center;
        _carvedYaw        = yaw;
        _bCarved          = SW_TRUE;
        _bShapeDirty      = SW_FALSE;
        return true;
    }

    bool NavMeshObstacleComponent::tryMakeCacheObstacle( NavCacheObstacleDesc& outDesc ) const
    {
        const GameObject&     owner  = getOwner();
        const SceneComponent* pScene = findOwnerScene();
        if ( pScene == nullptr )
            return false;
        // 뚫는 부피(`tryMakeVolume`)와 같은 자세 규칙이다 — 상자는 오브젝트의 요만 따른다(장애물 캐시의 상자는 Y 축으로만 돈다).
        const float4x4 world = pScene->getWorldMatrix();
        outDesc._center      = owner.getManager()->getWorldOrigin().toAbsolute( float3::transform( _center, world ) ); // 캐시는 내비메시처럼 절대 자리다
        outDesc._bCylinder   = _shape == NavObstacleShape::Cylinder;
        outDesc._halfExtents = NavMeshObstacleComponentInternal::computeScaledHalfExtents( _shape, _halfExtents, NavMeshObstacleComponentInternal::readWorldScale( *pScene ) );
        outDesc._yaw         = outDesc._bCylinder ? 0.0f : NavMeshObstacleComponentInternal::computeBoxYaw( world );
        return true;
    }
} // namespace sw
