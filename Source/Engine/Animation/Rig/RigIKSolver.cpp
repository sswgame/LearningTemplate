#include "pch.h"

#include "Engine/Animation/Rig/RigIKSolver.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Rig/RigPoseBuffer.h"

namespace sw
{
    namespace
    {
        struct RigIKSolverInternal
        {
            static constexpr float32 kMaxReachRatio           = 0.9999f;
            static constexpr float32 kDegenerateLengthSquared = 1e-10f;

            /**
             * @brief 굽는 쪽 방향(`RigIKSolver::TwoBoneSettings::_bendDirection`)을 지금 굽은 방향에 더하는 크기입니다(위 마디 길이 대비).
             * @details 위 마디가 사슬 축(뿌리 → 끝)에서 약 2.9 도(sin = 0.05)보다 덜 벌어진 사슬은 굽는 쪽이 이기고, 그보다 굽은 사슬은 지금 평면이 이긴다. 모캡의 조금 거꾸로 꺾인 무릎(1 ~ 2 도)을 덮는 값이다.
             */
            static constexpr float32 kBendHintRatio = 0.05f;
            /** @brief 방향으로 쓸 수 있는 벡터의 가장 작은 길이 제곱입니다(길이 0.1 mm). 이보다 짧으면 방향이 잡음이다. */
            static constexpr float32 kMinDirectionLengthSquared = 1e-8f;

            /**
             * @brief 목표 거리 @p distance 를 사슬 길이 @p reach 안으로 부드럽게 누릅니다.
             * @details @p softStart 까지는 그대로이고, 넘으면 `softStart + softRange * ( 1 - exp( -( distance - softStart ) / softRange ) )` 다
             *          (`softRange = reach - softStart`). 경계에서 값과 기울기가 이어지고 `reach` 에 한없이 다가간다. @p softStart 가 `reach` 면 누르지 않는다.
             */
            static float32 computeSoftDistance( float32 distance, float32 reach, float32 softStart )
            {
                const float32 softRange = reach - softStart;
                if ( distance <= softStart || softRange <= MathUtil::kEpsilon )
                    return distance;
                return softStart + softRange * ( 1.0f - MathUtil::exp( -( distance - softStart ) / softRange ) );
            }

            /** @brief @p direction 에 수직인 아무 단위 벡터입니다. */
            static float3 makePerpendicular( const float3& direction, const RigSolveSpace& space )
            {
                if ( space._bPlanar == SW_TRUE )
                    return space._planeNormal.cross( direction ).normalized();
                float3 perpendicular = direction.cross( float3::Up );
                if ( perpendicular.getLengthSquared() < MathUtil::kEpsilon )
                    perpendicular = direction.cross( float3::Right );
                return perpendicular.normalized();
            }

            /** @brief 회전을 @p fraction(0..1)만큼만 남깁니다(단위 회전에서 짧은 쪽 slerp). */
            static quaternion scaleRotation( const quaternion& rotation, float32 fraction )
            {
                if ( fraction >= 1.0f )
                    return rotation;
                if ( fraction <= 0.0f )
                    return quaternion::Identity;
                return quaternion::slerp( quaternion::Identity, rotation, fraction );
            }

            /** @brief 사슬의 위치와 길이를 읽습니다. */
            static void readChain( RigPoseBuffer& pose, span<const uint32> listChainBone, float3* pOutPosition, float32* pOutLength )
            {
                const uint32 count = static_cast<uint32>( listChainBone.size() );
                for ( uint32 index = 0; index < count; ++index )
                {
                    pOutPosition[index] = pose.getModelPosition( listChainBone[index] );
                }
                for ( uint32 index = 0; index + 1 < count; ++index )
                {
                    pOutLength[index] = ( pOutPosition[index + 1] - pOutPosition[index] ).getLength();
                }
            }

            /** @brief 풀어 낸 위치로 사슬을 돌리고(루트부터) 제한을 적용합니다. */
            static void applyChain( RigPoseBuffer& pose, span<const uint32> listChainBone, const float3* pPosition, span<const RigIKSolver::JointLimit> listLimit )
            {
                const uint32 count = static_cast<uint32>( listChainBone.size() );
                for ( uint32 index = 0; index + 1 < count; ++index )
                {
                    pose.aimBoneAt( listChainBone[index], listChainBone[index + 1], pPosition[index + 1] );
                    if ( index < listLimit.size() && listLimit[index]._type != RigJointLimitType::None )
                        RigIKSolverInternal::applyJointLimit( pose, listChainBone[index], listLimit[index] );
                }
            }

            static bool hasAnyLimit( span<const RigIKSolver::JointLimit> listLimit )
            {
                return ContainerUtil::containsIf( listLimit, []( const RigIKSolver::JointLimit& limit )
                { return limit._type != RigJointLimitType::None; } );
            }

            /** @brief 본의 지금 로컬 회전에 제한을 겁니다. */
            static void applyJointLimit( RigPoseBuffer& pose, uint32 bone, const RigIKSolver::JointLimit& limit )
            {
                if ( limit._type == RigJointLimitType::None )
                    return;
                const quaternion delta = ( limit._referenceRotation.inverse() * pose.getLocalRotation( bone ) ).normalized();
                quaternion       swing{};
                quaternion       twist{};
                quaternion       limited{};
                if ( limit._type == RigJointLimitType::Cone )
                {
                    delta.toSwingTwist( limit._boneAxis, swing, twist );
                    if ( swing._w < 0.0f )
                        swing = -swing;
                    swing                    = quaternion::rotateTowards( quaternion::Identity, swing, limit._swingLimit );
                    const float32 twistAngle = MathUtil::clamp( twist.getTwistAngle( limit._boneAxis ), -limit._twistLimit, limit._twistLimit );
                    limited                  = swing * quaternion::makeFromAxisAngle( limit._boneAxis, twistAngle );
                }
                else
                {
                    delta.toSwingTwist( limit._hingeAxis, swing, twist );
                    const float32 angle = MathUtil::clamp( twist.getTwistAngle( limit._hingeAxis ), limit._minAngle, limit._maxAngle );
                    limited             = quaternion::makeFromAxisAngle( limit._hingeAxis, angle );
                }
                pose.setLocalRotation( bone, ( limit._referenceRotation * limited ).normalized() );
            }
        };
    } // namespace

    float3 RigSolveSpace::projectVector( const float3& vector ) const
    {
        if ( _bPlanar == SW_FALSE )
            return vector;
        return vector - _planeNormal * vector.dot( _planeNormal );
    }

    float3 RigSolveSpace::projectPoint( const float3& point, const float3& origin ) const
    {
        return origin + projectVector( point - origin );
    }

    bool RigIKSolver::solveTwoBone( RigPoseBuffer& pose, uint32 rootBone, uint32 midBone, uint32 endBone, const float3& target, const float3* pPole,
                                    const TwoBoneSettings& settings, const RigSolveSpace& space )
    {
        const float3  rootPosition       = pose.getModelPosition( rootBone );
        const float3  midPosition        = pose.getModelPosition( midBone );
        const float3  endPosition        = pose.getModelPosition( endBone );
        const float32 upperLength        = ( midPosition - rootPosition ).getLength();
        const float32 lowerLength        = ( endPosition - midPosition ).getLength();
        const float3  goal               = space.projectPoint( target, rootPosition );
        const float3  toGoal             = goal - rootPosition;
        const float32 goalDistance       = toGoal.getLength();
        const bool    bDegenerateIKChain = goalDistance < MathUtil::kEpsilon || upperLength < MathUtil::kEpsilon || lowerLength < MathUtil::kEpsilon;
        if ( bDegenerateIKChain )
            return false;

        const float3  direction = toGoal / goalDistance;
        const float32 reach     = upperLength + lowerLength;
        // 부드러운 펴기는 애니메이션이 이미 편 거리까지는 누르지 않는다 — 목표가 지금 끝 자리면 포즈가 그대로다(평지에 곧게 선 다리를 굽히지 않는다).
        const float32 animatedDistance = MathUtil::min( ( endPosition - rootPosition ).getLength(), reach );
        const float32 softStart        = MathUtil::max( reach * MathUtil::saturate( settings._softRatio ), animatedDistance );
        const float32 softDistance     = RigIKSolverInternal::computeSoftDistance( goalDistance, reach, softStart );
        const bool    bReached         = goalDistance <= reach && softDistance >= goalDistance;
        // 곧게 펴진 무릎은 굽힘 방향을 잃는다. 아주 조금 남겨 다음 프레임도 같은 쪽으로 굽게 한다.
        const float32 minDistance = MathUtil::abs( upperLength - lowerLength ) + MathUtil::kLooseEpsilon;
        const float32 distance    = MathUtil::clamp( softDistance, minDistance, reach * RigIKSolverInternal::kMaxReachRatio );

        const float3 bendHint      = space.projectVector( ( pPole != nullptr ) ? ( *pPole - rootPosition ) : ( midPosition - rootPosition ) );
        float3       perpendicular = bendHint - direction * bendHint.dot( direction );
        if ( settings._bendDirection.getLengthSquared() > MathUtil::kEpsilon )
        {
            // 굽은 정도는 목표 방향이 아니라 사슬 축(뿌리 → 끝)에 대해 재고 목표 쪽으로 돌린다. 목표 방향에 대해 재면 목표가 앞에 있을 때 곧은 위 마디가 뒤로 굽은 것으로 보여 무릎이 거꾸로 꺾인다.
            const float3     chainAxis    = space.projectVector( endPosition - rootPosition ).normalizedOr( direction, MathUtil::kLooseEpsilon ); // 접힌 사슬은 축이 없어 돌리지 않는다
            const quaternion goalFromAxis = quaternion::fromToRotation( chainAxis, direction );
            const float3     jointForward = space.projectVector( float3::transform( settings._bendDirection, pose.getModelRotation( midBone ) ) );
            const float3     forward      = float3::perpendicular( jointForward, chainAxis ).normalizedOr( float3::Zero, MathUtil::kLooseEpsilon );
            // 극점이 없으면 지금 굽은 방향에 관절이 굽는 쪽을 조금 더한다. 굽은 사슬은 지금 평면을 지키고, 곧게 편 사슬은 잡음 대신 이 방향으로 굽는다.
            if ( pPole == nullptr )
            {
                const float3 bend = float3::perpendicular( bendHint, chainAxis ) + forward * ( upperLength * RigIKSolverInternal::kBendHintRatio );
                perpendicular     = float3::perpendicular( float3::transform( bend, goalFromAxis ), direction );
            }
            // 굽은 쪽이 정반대라 합이 0 이거나 극점이 목표 방향과 나란하면 관절이 굽는 쪽을 그대로 쓴다.
            if ( perpendicular.getLengthSquared() < RigIKSolverInternal::kMinDirectionLengthSquared )
                perpendicular = float3::perpendicular( float3::transform( forward, goalFromAxis ), direction );
        }
        if ( perpendicular.getLengthSquared() < RigIKSolverInternal::kMinDirectionLengthSquared )
            perpendicular = RigIKSolverInternal::makePerpendicular( direction, space );
        perpendicular = perpendicular.normalized();

        const float32 cosRoot = MathUtil::clamp( ( upperLength * upperLength + distance * distance - lowerLength * lowerLength ) / ( 2.0f * upperLength * distance ),
                                                 -1.0f, 1.0f );
        const float32 sinRoot = MathUtil::sqrt( MathUtil::max( 0.0f, 1.0f - cosRoot * cosRoot ) );
        const float3  newMid  = rootPosition + direction * ( upperLength * cosRoot ) + perpendicular * ( upperLength * sinRoot );
        const float3  newEnd  = rootPosition + direction * distance;
        pose.aimBoneAt( rootBone, midBone, newMid );
        pose.aimBoneAt( midBone, endBone, newEnd );
        return bReached;
    }

    bool RigIKSolver::solveFABRIK( RigPoseBuffer& pose, span<const uint32> listChainBone, const float3& target, span<const JointLimit> listLimit,
                                   const ChainSettings& settings, const RigSolveSpace& space )
    {
        const uint32 count = static_cast<uint32>( listChainBone.size() );
        SW_ASSERT( count <= kMaxChainBone ); // 읽는 쪽(리그 노드 · 리타깃)이 긴 사슬을 로드 오류로 거절한다
        if ( count < 2 || count > kMaxChainBone )
            return false;
        float3  arrPosition[kMaxChainBone];
        float32 arrLength[kMaxChainBone]{}; // `readChain` 이 앞 count - 1 칸을 채운다. 분석기가 그 짝을 몰라 빈 칸 읽기로 보므로 0 으로 시작한다
        RigIKSolverInternal::readChain( pose, listChainBone, arrPosition, arrLength );

        const float3 root  = arrPosition[0];
        const float3 goal  = space.projectPoint( target, root );
        float32      total = 0.0f;
        for ( uint32 index = 0; index + 1 < count; ++index )
        {
            total += arrLength[index];
        }

        const bool bLimited = RigIKSolverInternal::hasAnyLimit( listLimit );
        if ( ( goal - root ).getLength() >= total )
        {
            // 닿지 않는다. 목표 쪽으로 곧게 편다.
            const float3 direction = ( goal - root ).normalized();
            for ( uint32 index = 1; index < count; ++index )
            {
                arrPosition[index] = arrPosition[index - 1] + direction * arrLength[index - 1];
            }
            RigIKSolverInternal::applyChain( pose, listChainBone, arrPosition, listLimit );
            return false;
        }

        for ( uint32 iteration = 0; iteration < settings._iterationCount; ++iteration )
        {
            // 뒤로: 끝을 목표에 두고 루트 쪽으로 길이를 맞춘다.
            arrPosition[count - 1] = goal;
            for ( uint32 index = count - 1; index > 0; --index )
            {
                const float3 direction = space.projectVector( arrPosition[index - 1] - arrPosition[index] ).normalized();
                arrPosition[index - 1] = arrPosition[index] + direction * arrLength[index - 1];
            }
            // 앞으로: 루트를 제자리에 두고 끝 쪽으로 길이를 맞춘다.
            arrPosition[0] = root;
            for ( uint32 index = 1; index < count; ++index )
            {
                const float3 direction = space.projectVector( arrPosition[index] - arrPosition[index - 1] ).normalized();
                arrPosition[index]     = arrPosition[index - 1] + direction * arrLength[index - 1];
            }
            if ( bLimited )
            {
                // 제한은 회전에 적용한다. 위치를 회전으로 옮겨 제한하고, 제한된 위치에서 다음 반복을 시작한다.
                RigIKSolverInternal::applyChain( pose, listChainBone, arrPosition, listLimit );
                RigIKSolverInternal::readChain( pose, listChainBone, arrPosition, arrLength );
            }
            if ( ( arrPosition[count - 1] - goal ).getLength() <= settings._tolerance )
                break;
        }
        if ( bLimited == false )
            RigIKSolverInternal::applyChain( pose, listChainBone, arrPosition, listLimit );
        return ( pose.getModelPosition( listChainBone[count - 1] ) - goal ).getLength() <= settings._tolerance;
    }

    bool RigIKSolver::solveCCD( RigPoseBuffer& pose, span<const uint32> listChainBone, const float3& target, span<const JointLimit> listLimit,
                                const ChainSettings& settings, const RigSolveSpace& space )
    {
        const uint32 count = static_cast<uint32>( listChainBone.size() );
        if ( count < 2 )
            return false;
        const uint32 endBone = listChainBone[count - 1];
        const float3 goal    = space.projectPoint( target, pose.getModelPosition( listChainBone[0] ) );
        for ( uint32 iteration = 0; iteration < settings._iterationCount; ++iteration )
        {
            for ( uint32 index = count - 1; index > 0; --index )
            {
                const uint32 joint         = listChainBone[index - 1];
                const float3 jointPosition = pose.getModelPosition( joint );
                const float3 toEnd         = space.projectVector( pose.getModelPosition( endBone ) - jointPosition );
                const float3 toGoal        = space.projectVector( goal - jointPosition );
                if ( toEnd.getLengthSquared() < RigIKSolverInternal::kDegenerateLengthSquared || toGoal.getLengthSquared() < RigIKSolverInternal::kDegenerateLengthSquared )
                    continue;
                pose.rotateModel( joint, quaternion::rotateTowards( quaternion::Identity, quaternion::fromToRotation( toEnd, toGoal ), settings._maxStepAngle ) );
                if ( index - 1 < listLimit.size() && listLimit[index - 1]._type != RigJointLimitType::None )
                    RigIKSolverInternal::applyJointLimit( pose, joint, listLimit[index - 1] );
            }
            if ( ( pose.getModelPosition( endBone ) - goal ).getLength() <= settings._tolerance )
                return true;
        }
        return ( pose.getModelPosition( endBone ) - goal ).getLength() <= settings._tolerance;
    }

    float32 RigIKSolver::aimBone( RigPoseBuffer& pose, uint32 bone, const float3& localAxis, const float3& target, float32 maxAngle, float32 weight,
                                  const RigSolveSpace& space )
    {
        const float3     position = pose.getModelPosition( bone );
        const quaternion rotation = pose.getModelRotation( bone );
        const float3     current  = space.projectVector( float3::transform( localAxis, rotation ) );
        const float3     desired  = space.projectVector( target - position );
        if ( current.getLengthSquared() < RigIKSolverInternal::kDegenerateLengthSquared || desired.getLengthSquared() < RigIKSolverInternal::kDegenerateLengthSquared )
            return 0.0f;
        const quaternion limited = quaternion::rotateTowards( quaternion::Identity, quaternion::fromToRotation( current, desired ), maxAngle );
        const quaternion delta   = RigIKSolverInternal::scaleRotation( limited, weight );
        pose.rotateModel( bone, delta );
        return quaternion::getAngleBetween( quaternion::Identity, delta );
    }

    float3 RigIKSolver::computeOffsetAimAxis( const float3& axis, const float3& offset, float32 distance )
    {
        // 오프셋이 없으면 축을 그대로 돌려준다(다시 정규화한 값으로 바꾸지 않는다 — 오프셋을 쓰지 않는 리그의 결과가 비트까지 그대로다).
        if ( offset.getLengthSquared() <= 0.0f )
            return axis;
        // 목표가 오프셋 길이의 두 배보다 가까우면 오프셋을 줄여 오프셋 길이에서 0 으로 만든다. 줄이지 않으면 조준 축이 90 도 가까이 꺾였다가 그 안쪽에서 원래 축으로 튄다.
        const float32 offsetLength = offset.getLength();
        const float32 fade         = MathUtil::saturate( ( distance - offsetLength ) / offsetLength );
        if ( fade <= 0.0f )
            return axis;
        // 줄인 오프셋은 늘 목표 거리보다 짧아 제곱근 안과 선의 길이가 0 보다 크다.
        const float3  faded     = offset * fade;
        const float32 along     = faded.dot( axis );
        const float32 rayLength = MathUtil::sqrt( along * along - faded.getLengthSquared() + distance * distance ) - along;
        return ( faded + axis * rayLength ).normalized();
    }

    float32 RigIKSolver::alignUpAxis( RigPoseBuffer& pose, uint32 bone, const float3& localAxis, const float3& localUp, const float3& poleDirection )
    {
        const quaternion rotation    = pose.getModelRotation( bone );
        const float3     aim         = float3::transform( localAxis, rotation ).normalized();
        const float3     up          = float3::perpendicular( float3::transform( localUp, rotation ), aim );
        const float3     pole        = float3::perpendicular( poleDirection, aim );
        const bool       bDegenerate = up.getLengthSquared() < RigIKSolverInternal::kMinDirectionLengthSquared || pole.getLengthSquared() < RigIKSolverInternal::kMinDirectionLengthSquared;
        if ( bDegenerate )
            return 0.0f;
        // 조준 방향 n 둘레로 θ 만큼 돌리면 n 에 수직인 a 는 a cos θ + ( n × a ) sin θ 가 된다 — b 와 나란해지는 θ 는 atan2( n · ( a × b ), a · b ) 다.
        const float32 angle = MathUtil::atan2( aim.dot( up.cross( pole ) ), up.dot( pole ) );
        pose.rotateModel( bone, quaternion::makeFromAxisAngle( aim, angle ) );
        return angle;
    }
} // namespace sw
