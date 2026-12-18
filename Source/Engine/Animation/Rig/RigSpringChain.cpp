#include "pch.h"

#include "Engine/Animation/Rig/RigSpringChain.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Rig/RigIKSolver.h"
#include "Engine/Animation/Rig/RigPoseBuffer.h"

namespace sw
{
    namespace
    {
        struct RigSpringChainInternal
        {
            /** @brief 선분 위에서 @p point 에 가장 가까운 점입니다. */
            static float3 findClosestOnSegment( const float3& point, const float3& start, const float3& end )
            {
                const float3  segment       = end - start;
                const float32 lengthSquared = segment.getLengthSquared();
                if ( lengthSquared < 1e-12f )
                    return start;
                const float32 ratio = MathUtil::clamp( ( point - start ).dot( segment ) / lengthSquared, 0.0f, 1.0f );
                return start + segment * ratio;
            }

            /** @brief 입자를 부모에서 @p length 만큼 떨어지게 둡니다. */
            static float3 keepLength( const float3& parent, const float3& child, float32 length )
            {
                const float3  offset  = child - parent;
                const float32 current = offset.getLength();
                if ( current < 1e-8f )
                    return child;
                return parent + offset * ( length / current );
            }

            /** @brief 충돌체를 월드로 옮겨 @p outListWorld 에 씁니다(점이 월드). 없는 본에 붙은 충돌체는 뺀다. 프레임마다 한 번 부른다. */
            static void transformColliders( span<const RigSpringCollider> listCollider, RigPoseBuffer& pose, const float4x4& worldFromModel, vector<RigSpringCollider>& outListWorld )
            {
                outListWorld.clear();
                for ( const RigSpringCollider& collider : listCollider )
                {
                    const bool bModelSpace = collider._bone == RigSpringCollider::kModelSpaceBone;
                    if ( bModelSpace == false && collider._bone >= pose.getBoneCount() )
                        continue;
                    const float4x4    boneWorld = bModelSpace ? worldFromModel : pose.getModelMatrix( collider._bone ) * worldFromModel;
                    RigSpringCollider world     = collider;
                    world._pointA               = float3::transform( collider._pointA, boneWorld );
                    world._pointB               = float3::transform( collider._pointB, boneWorld );
                    world._bone                 = RigSpringCollider::kModelSpaceBone;
                    outListWorld.push_back( world );
                }
            }

            /** @brief 입자 위치 @p next 를 월드 충돌체(구 · 캡슐, `transformColliders` 의 결과) 밖으로 밀어냅니다. 입자 반지름만큼 띄운다. */
            static float3 pushOutOfColliders( const float3& next, float32 particleRadius, span<const RigSpringCollider> listWorldCollider )
            {
                float3 result = next;
                for ( const RigSpringCollider& collider : listWorldCollider )
                {
                    const float3  closest  = ( collider._shape == RigSpringColliderShape::Capsule ) ? findClosestOnSegment( result, collider._pointA, collider._pointB ) : collider._pointA;
                    const float3  away     = result - closest;
                    const float32 distance = away.getLength();
                    const float32 minimum  = collider._radius + particleRadius;
                    if ( distance < minimum && distance > 1e-8f )
                        result = closest + away * ( minimum / distance );
                }
                return result;
            }

            static constexpr float32 kSwingMinLength = 1e-8f; ///< 이보다 짧은 방향은 각을 잴 수 없어 벌어짐 제한을 건너뛴다

            /** @brief 부모 → @p next 방향이 애니메이션 방향 @p animatedOffset 에서 @p maxRadians 넘게 벌어지면 그 각까지 되돌립니다(길이는 뒤의 `keepLength` 가 맞춘다). */
            static float3 limitSwing( const float3& parent, const float3& next, const float3& animatedOffset, float32 maxRadians )
            {
                const float3  offset = next - parent;
                const float32 length = offset.getLength();
                if ( length < kSwingMinLength || animatedOffset.getLength() < kSwingMinLength )
                    return next;
                const float3     animatedDirection = animatedOffset.normalize();
                const quaternion swing             = quaternion::fromToRotation( animatedDirection, offset.normalize() );
                const quaternion limited           = quaternion::rotateTowards( quaternion::Identity, swing, maxRadians );
                return parent + float3::transform( animatedDirection, limited ) * length;
            }

            /** @brief 쌓인 스텝 @p inoutAccumulator 에서 고정 스텝 수를 꺼냅니다. 상한(@p maxSubStep)을 넘는 시간은 버린다. 히치 뒤에 한꺼번에 따라잡느라 튀지 않게 하려는 것이다. */
            static uint32 consumeSubSteps( RateAccumulator& inoutAccumulator, float32 deltaSeconds, float32 step, uint32 maxSubStep )
            {
                // 상한 하나 위에서 자른다 — 넘으면 어차피 버리고, 긴 멈춤 뒤의 큰 몫이 누적기 상한(2^24)에 닿지 않는다.
                const float32 stepsDue = MathUtil::min( MathUtil::max( deltaSeconds, 0.0f ) / step, static_cast<float32>( maxSubStep ) + 1.0f );
                inoutAccumulator.add( stepsDue );
                const uint32 stepCount = static_cast<uint32>( inoutAccumulator.takeWhole() );
                if ( stepCount <= maxSubStep )
                    return stepCount;
                inoutAccumulator.reset();
                return maxSubStep;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    RigSpringChain::RigSpringChain()
        : _listPosition{}
        , _listPreviousPosition{}
        , _listAnimated{}
        , _listLength{}
        , _listWorldCollider{}
        , _lastRootPosition{}
        , _stepAccumulator{}
        , _lastStep{ 0.0f }
        , _bInitialized{ SW_FALSE }
    {
    }

    void RigSpringChain::reset()
    {
        _bInitialized = SW_FALSE;
        _stepAccumulator.reset();
    }

    float32 RigSpringChain::computeMaxSpeed() const
    {
        if ( _bInitialized == SW_FALSE || _lastStep <= 0.0f )
            return 0.0f;
        float32 largest = 0.0f;
        for ( size_t index = 1; index < _listPosition.size(); ++index )
        {
            largest = MathUtil::max( largest, ( _listPosition[index] - _listPreviousPosition[index] ).getLength() );
        }
        return largest / _lastStep;
    }

    float32 RigSpringChain::computeMaxOffset() const
    {
        if ( _bInitialized == SW_FALSE || _listAnimated.size() != _listPosition.size() )
            return 0.0f;
        float32 largest = 0.0f;
        for ( size_t index = 1; index < _listPosition.size(); ++index )
        {
            largest = MathUtil::max( largest, ( _listPosition[index] - _listAnimated[index] ).getLength() );
        }
        return largest;
    }

    void RigSpringChain::addVelocity( const float3& worldVelocity, float32 fixedStep )
    {
        const size_t count = _listPosition.size();
        if ( _bInitialized == SW_FALSE || count < 2 )
            return;
        for ( size_t index = 1; index < count; ++index )
        {
            const float32 reach = static_cast<float32>( index ) / static_cast<float32>( count - 1 );
            _listPreviousPosition[index] -= worldVelocity * ( fixedStep * reach );
        }
    }

    void RigSpringChain::applyWorldOffset( const float3& delta )
    {
        for ( uint32 index = 0; index < static_cast<uint32>( _listPosition.size() ); ++index )
        {
            _listPosition[index] += delta;
            _listPreviousPosition[index] += delta;
        }
        _lastRootPosition += delta;
    }

    void RigSpringChain::simulate( RigPoseBuffer& pose, span<const uint32> listBone, const RigSpringSettings& settings, span<const RigSpringCollider> listCollider,
                                   const float4x4& worldFromModel, const float3& worldGravity, float32 deltaSeconds, const RigSolveSpace& space )
    {
        const uint32 count = static_cast<uint32>( listBone.size() );
        if ( count < 2 )
            return;
        _listAnimated.resize( count );
        _listLength.resize( count );
        for ( uint32 index = 0; index < count; ++index )
        {
            _listAnimated[index] = float3::transform( pose.getModelPosition( listBone[index] ), worldFromModel );
        }
        _listLength[0] = 0.0f;
        for ( uint32 index = 1; index < count; ++index )
        {
            _listLength[index] = ( _listAnimated[index] - _listAnimated[index - 1] ).getLength();
        }

        const float3 root              = _listAnimated[0];
        const bool   bTeleport         = _bInitialized == SW_TRUE && ( root - _lastRootPosition ).getLength() > settings._teleportDistance;
        const bool   bNeedsSpringReset = _bInitialized == SW_FALSE || bTeleport || _listPosition.size() != count;
        if ( bNeedsSpringReset )
        {
            _listPosition         = _listAnimated;
            _listPreviousPosition = _listAnimated;
            _stepAccumulator.reset();
            _bInitialized     = SW_TRUE;
            _lastRootPosition = root;
        }

        const float32 step      = MathUtil::max( settings._fixedStep, MathUtil::kLooseEpsilon );
        const uint32  stepCount = RigSpringChainInternal::consumeSubSteps( _stepAccumulator, deltaSeconds, step, settings._maxSubStep );

        const float3 planeNormal = ( space._bPlanar == SW_TRUE ) ? float3::transformVector( space._planeNormal, worldFromModel ).normalize() : float3::Zero;
        // 입자마다 물성 — "joints" 가 있으면 그 값, 없으면 사슬 값 하나. 길이가 맞지 않는 데이터는 노드가 읽을 때 거른다(RigSpringChainNode::parse).
        const bool   bPerParticle = settings._listParticle.size() + 1 == count;
        const float3 chainGravity = ( settings._bUseGravityOverride == SW_TRUE ) ? settings._gravityOverride : worldGravity * settings._gravityScale;
        auto         particleAt   = [&]( uint32 index ) -> RigSpringParticleSettings
        {
            if ( bPerParticle )
            {
                RigSpringParticleSettings particle = settings._listParticle[index - 1];
                particle._gravity                  = ( settings._bUseGravityOverride == SW_TRUE ) ? particle._gravity : chainGravity + particle._gravity;
                return particle;
            }
            return RigSpringParticleSettings{ chainGravity, settings._stiffness, settings._axisPull, settings._damping, settings._particleRadius };
        };
        const float3 previousRoot = _lastRootPosition;
        RigSpringChainInternal::transformColliders( listCollider, pose, worldFromModel, _listWorldCollider );
        for ( uint32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            // 루트는 애니메이션을 따른다. 스텝마다 지난 프레임 위치에서 이번 위치까지 나눠 옮겨서, 빠른 움직임에도 끝이 튀지 않게 한다.
            const float32 ratio      = static_cast<float32>( stepIndex + 1 ) / static_cast<float32>( stepCount );
            _listPosition[0]         = float3::lerp( previousRoot, root, ratio );
            _listPreviousPosition[0] = _listPosition[0];
            for ( uint32 index = 1; index < count; ++index )
            {
                const RigSpringParticleSettings particle = particleAt( index );
                const float32                   retain   = 1.0f - MathUtil::saturate( particle._damping );
                const float3                    velocity = ( _listPosition[index] - _listPreviousPosition[index] ) * retain;
                _listPreviousPosition[index]             = _listPosition[index];
                float3 next                              = _listPosition[index] + velocity + particle._gravity * ( step * step );
                // 애니메이션 자세 쪽으로: 부모 입자에서 애니메이션의 상대 방향만큼(비율), 그리고 그 방향으로 미는 속도(VRM stiffness — 스텝마다 속도 × 스텝).
                const float3 animatedOffset = _listAnimated[index] - _listAnimated[index - 1];
                const float3 goal           = _listPosition[index - 1] + animatedOffset;
                next                        = next + ( goal - next ) * MathUtil::saturate( particle._stiffness );
                if ( particle._axisPull != 0.0f && _listLength[index] > 1e-8f )
                    next = next + animatedOffset * ( particle._axisPull * step / _listLength[index] );
                if ( space._bPlanar == SW_TRUE )
                    next = next - planeNormal * ( next - root ).dot( planeNormal );
                next = RigSpringChainInternal::keepLength( _listPosition[index - 1], next, _listLength[index] );
                next = RigSpringChainInternal::pushOutOfColliders( next, particle._radius, _listWorldCollider );
                if ( settings._maxSwing > Radians{} )
                    next = RigSpringChainInternal::limitSwing( _listPosition[index - 1], next, animatedOffset, settings._maxSwing.radians() );
                _listPosition[index] = RigSpringChainInternal::keepLength( _listPosition[index - 1], next, _listLength[index] );
            }
        }
        _lastRootPosition = root;
        _lastStep         = step;

        // 본을 루트부터 입자 쪽으로 돌린다(부모를 돌리면 자식 위치가 바뀌므로 차례로 돌린다).
        const float4x4 modelFromWorld = worldFromModel.inverse();
        for ( uint32 index = 0; index + 1 < count; ++index )
        {
            pose.aimBoneAt( listBone[index], listBone[index + 1], float3::transform( _listPosition[index + 1], modelFromWorld ) );
        }
    }
} // namespace sw
