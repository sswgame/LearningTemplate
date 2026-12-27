#include "pch.h"

#include "Engine/Audio/Scene/PhysicsAudioOcclusionQuery.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Physics/IPhysicsScene.h"

namespace sw
{
    namespace
    {
        struct PhysicsAudioOcclusionQueryInternal
        {
            /** @brief 레이 하나가 에미터 앞에서 막히는지입니다(3D · 2D 씬이 같은 식이다). */
            template <typename THit, typename TScene, typename TVector>
            static bool isBlocked( const TScene& scene, uint32 layerMask, const TVector& from, const TVector& to )
            {
                using Query             = PhysicsAudioOcclusionQuery;
                TVector       direction = to - from;
                const float32 distance  = direction.getLength();
                if ( distance <= Query::kListenerSkin + Query::kEmitterSkin )
                    return false;
                direction /= distance;
                PhysicsQueryFilter filter;
                filter._layerMask = layerMask;
                // 리스너 껍질만큼 앞에서 쏘고 에미터 껍질 앞에서 멈춘다 — 서 있는 캡슐 · 소리 내는 물체 자신은 세지 않는다.
                const TVector origin = from + direction * Query::kListenerSkin;
                THit          hit;
                return scene.raycast( origin, direction, distance - Query::kListenerSkin - Query::kEmitterSkin, filter, hit );
            }

            /** @brief 가운데 · 좌우 레이 셋 가운데 막힌 수를 가림 비율로 바꿉니다. */
            template <typename THit, typename TScene, typename TVector>
            static AudioPropagation computeRaySet( const TScene& scene, uint32 layerMask, const TVector& from, const TVector& to, const TVector& offset )
            {
                constexpr float32 kRayCount    = 3.0f;
                uint32            blockedCount = 0;
                blockedCount += isBlocked<THit>( scene, layerMask, from, to ) ? 1u : 0u;
                blockedCount += isBlocked<THit>( scene, layerMask, from + offset, to + offset ) ? 1u : 0u;
                blockedCount += isBlocked<THit>( scene, layerMask, from - offset, to - offset ) ? 1u : 0u;
                return AudioPropagation::makeOcclusion( static_cast<float32>( blockedCount ) / kRayCount );
            }
        };
    } // namespace

    PhysicsAudioOcclusionQuery::PhysicsAudioOcclusionQuery()
        : _pScene3D{ nullptr }
        , _pScene2D{ nullptr }
        , _layerMask{ PhysicsQueryFilter::kAllLayers }
    {
    }

    void PhysicsAudioOcclusionQuery::setScene( const IPhysicsScene3D* pScene, uint32 layerMask )
    {
        _pScene3D  = pScene;
        _pScene2D  = nullptr;
        _layerMask = layerMask;
    }

    void PhysicsAudioOcclusionQuery::setScene( const IPhysicsScene2D* pScene, uint32 layerMask )
    {
        _pScene3D  = nullptr;
        _pScene2D  = pScene;
        _layerMask = layerMask;
    }

    AudioPropagation PhysicsAudioOcclusionQuery::computePropagation( const float3& listener, const float3& emitter ) const
    {
        if ( _pScene3D != nullptr )
        {
            float3 forward = emitter - listener;
            if ( forward.getLengthSquared() <= MathUtil::kEpsilon )
                return AudioPropagation::makeOcclusion( 0.0f );
            forward = forward.normalized();
            // 수평으로 옆 방향(위 × 앞). 똑바로 위아래면 X 축을 옆으로 쓴다.
            float3 side = float3::Up.cross( forward );
            if ( side.getLengthSquared() <= MathUtil::kEpsilon )
                side = float3::Right;
            side                = side.normalized();
            const float3 offset = side * kSideOffset;

            return PhysicsAudioOcclusionQueryInternal::computeRaySet<PhysicsCastHit3D>( *_pScene3D, _layerMask, listener, emitter, offset );
        }
        if ( _pScene2D != nullptr )
        {
            const float2 from( listener._x, listener._y );
            const float2 to( emitter._x, emitter._y );
            float2       forward = to - from;
            if ( forward.getLengthSquared() <= MathUtil::kEpsilon )
                return AudioPropagation::makeOcclusion( 0.0f );
            forward             = forward.normalized();
            const float2 offset = float2( -forward._y, forward._x ) * kSideOffset;

            return PhysicsAudioOcclusionQueryInternal::computeRaySet<PhysicsCastHit2D>( *_pScene2D, _layerMask, from, to, offset );
        }
        return AudioPropagation::makeOcclusion( 0.0f );
    }
} // namespace sw
