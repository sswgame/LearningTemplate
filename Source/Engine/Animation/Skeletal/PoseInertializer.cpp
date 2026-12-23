#include "pch.h"

#include "Engine/Animation/Skeletal/PoseInertializer.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Animation/Skeletal/Pose.h"

namespace sw
{
    namespace
    {
        struct PoseInertializerInternal
        {
            /** @brief ln 2 입니다. 반감기를 감쇠 계수로 바꿀 때 씁니다(Holden 의 `halflife_to_damping` = 4 ln2 / 반감기, 그 절반이 지수의 계수). */
            static constexpr float32 kLn2 = 0.693147181f;

            /** @brief 짧은 쪽(w >= 0)으로 맞춘 정규화 쿼터니언입니다. q 와 -q 는 같은 회전이지만 축-각 벡터는 짧은 쪽이어야 오프셋이 최소입니다. */
            static quaternion makeShortest( const quaternion& rotation )
            {
                const quaternion normalized = rotation.normalize();
                return normalized._w < 0.0f ? -normalized : normalized;
            }

            /** @brief 단위 쿼터니언을 축-각 벡터(축 * 각, 라디안)로 바꿉니다(쿼터니언 로그의 두 배). */
            static float3 makeScaledAngleAxis( const quaternion& rotation )
            {
                const quaternion shortest = makeShortest( rotation );
                const float3     axis{ shortest._x, shortest._y, shortest._z };
                const float32    sinHalf = axis.getLength();
                if ( sinHalf < MathUtil::kEpsilon )
                    return axis * 2.0f;
                const float32 angle = 2.0f * MathUtil::atan2( sinHalf, shortest._w );
                return axis * ( angle / sinHalf );
            }

            /** @brief 축-각 벡터를 단위 쿼터니언으로 바꿉니다(`makeScaledAngleAxis` 의 역). */
            static quaternion makeFromScaledAngleAxis( const float3& scaledAngleAxis )
            {
                const float32 angle = scaledAngleAxis.getLength();
                if ( angle < MathUtil::kEpsilon )
                    return quaternion{ scaledAngleAxis * 0.5f, 1.0f }.normalize();
                const float32 halfAngle = angle * 0.5f;
                return quaternion{ scaledAngleAxis * ( MathUtil::sin( halfAngle ) / angle ), MathUtil::cos( halfAngle ) };
            }

            /** @brief @p from 에서 @p to 로 가는 회전 차이(왼쪽에 곱하는 쪽, `to * inverse( from )`)를 축-각 벡터로 구합니다. */
            static float3 computeRotationDelta( const quaternion& from, const quaternion& to ) { return makeScaledAngleAxis( to * from.inverse() ); }

            /** @brief 임계 감쇠 스프링의 닫힌 식 x(t) = e^(-y t) * ( x0 + ( v0 + y x0 ) t ), y = 2 ln2 / 반감기 입니다. @p decay 는 e^(-y t) 입니다. */
            static float3 computeDecayedOffset( const float3& initialOffset, const float3& initialVelocity, float32 damping, float32 decay, float32 elapsedSeconds )
            {
                const float3 slope = initialVelocity + initialOffset * damping;
                return ( initialOffset + slope * elapsedSeconds ) * decay;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    PoseInertializer::PoseInertializer()
        : _listTranslationOffset{}
        , _listTranslationVelocity{}
        , _listRotationOffset{}
        , _listRotationVelocity{}
        , _halfLife{}
        , _elapsedSeconds{ 0.0f }
        , _bActive{ SW_FALSE }
    {
    }

    bool PoseInertializer::begin( const Pose& sourcePose, const Pose* pSourcePreviousPose, const Pose& targetPose, const Pose* pTargetPreviousPose, float32 deltaSeconds,
                                  Duration halfLifeSeconds )
    {
        reset();
        const uint32 boneCount = targetPose.getBoneCount();
        if ( halfLifeSeconds <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "PoseInertializer.InertializationHalfLifeMust", "Inertialization half life must be positive (got %#)", halfLifeSeconds.toSeconds() );
            return false;
        }
        const bool bSourcePreviousMismatch = pSourcePreviousPose != nullptr && pSourcePreviousPose->getBoneCount() != boneCount;
        const bool bTargetPreviousMismatch = pTargetPreviousPose != nullptr && pTargetPreviousPose->getBoneCount() != boneCount;
        const bool bPreviousMismatch       = bSourcePreviousMismatch || bTargetPreviousMismatch;
        if ( sourcePose.getBoneCount() != boneCount || bPreviousMismatch )
        {
            SW_LOG_ERROR_ID( "PoseInertializer.InertializationPosesDifferentBone", "Inertialization poses have different bone counts (source %#, target %#)", sourcePose.getBoneCount(), boneCount );
            return false;
        }

        _listTranslationOffset.assign( boneCount, float3{} );
        _listTranslationVelocity.assign( boneCount, float3{} );
        _listRotationOffset.assign( boneCount, float3{} );
        _listRotationVelocity.assign( boneCount, float3{} );
        const bool                bHasDelta      = deltaSeconds > 0.0f;
        const float32             inverseDelta   = bHasDelta ? 1.0f / deltaSeconds : 0.0f;
        const vector<float3>&     listSourceMove = sourcePose.getTranslations();
        const vector<quaternion>& listSourceTurn = sourcePose.getRotations();
        const vector<float3>&     listTargetMove = targetPose.getTranslations();
        const vector<quaternion>& listTargetTurn = targetPose.getRotations();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            _listTranslationOffset[boneIndex] = listSourceMove[boneIndex] - listTargetMove[boneIndex];
            _listRotationOffset[boneIndex]    = PoseInertializerInternal::computeRotationDelta( listTargetTurn[boneIndex], listSourceTurn[boneIndex] );
            if ( bHasDelta == false )
                continue;
            // 속도 차이 = source 속도 - target 속도. 기록이 없는 쪽의 속도는 0 이다(새 재생의 속도를 모르면 Bollo 원안처럼 source 속도만 이어진다).
            float3 velocity{};
            float3 angularVelocity{};
            if ( pSourcePreviousPose != nullptr )
            {
                velocity        = ( listSourceMove[boneIndex] - pSourcePreviousPose->getTranslations()[boneIndex] ) * inverseDelta;
                angularVelocity = PoseInertializerInternal::computeRotationDelta( pSourcePreviousPose->getRotations()[boneIndex], listSourceTurn[boneIndex] ) * inverseDelta;
            }
            if ( pTargetPreviousPose != nullptr )
            {
                velocity        = velocity - ( listTargetMove[boneIndex] - pTargetPreviousPose->getTranslations()[boneIndex] ) * inverseDelta;
                angularVelocity = angularVelocity - PoseInertializerInternal::computeRotationDelta( pTargetPreviousPose->getRotations()[boneIndex], listTargetTurn[boneIndex] ) * inverseDelta;
            }
            _listTranslationVelocity[boneIndex] = velocity;
            _listRotationVelocity[boneIndex]    = angularVelocity;
        }
        _halfLife       = halfLifeSeconds;
        _elapsedSeconds = 0.0f;
        _bActive        = SW_TRUE;
        return true;
    }

    void PoseInertializer::update( float32 deltaSeconds )
    {
        if ( _bActive == SW_FALSE )
            return;
        _elapsedSeconds += MathUtil::max( deltaSeconds, 0.0f );
        if ( _elapsedSeconds >= _halfLife.toSecondsFloat32() * kSettleHalfLifeCount )
            reset();
    }

    void PoseInertializer::apply( Pose& inoutPose ) const
    {
        const uint32 boneCount = getBoneCount();
        if ( _bActive == SW_FALSE || inoutPose.getBoneCount() != boneCount )
            return;
        float3*     pTranslation = inoutPose.getTranslationData();
        quaternion* pRotation    = inoutPose.getRotationData();
        // 감쇠 계수 · 지수는 본마다 같다 — 한 번만 구한다(본 수 × 2 번의 나눗셈 · exp 를 없앤다).
        const float32 damping = 2.0f * PoseInertializerInternal::kLn2 / _halfLife.toSecondsFloat32(); // 감쇠 식이 float 초다
        const float32 decay   = MathUtil::exp( -damping * _elapsedSeconds );
        // 본마다 `vector` 를 다시 읽지 않는다(검사 빌드의 접근마다 원자 연산, `Pose.cpp` 머리 주석).
        const float3* const pTranslationOffset   = _listTranslationOffset.data();
        const float3* const pTranslationVelocity = _listTranslationVelocity.data();
        const float3* const pRotationOffset      = _listRotationOffset.data();
        const float3* const pRotationVelocity    = _listRotationVelocity.data();
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            pTranslation[boneIndex] += PoseInertializerInternal::computeDecayedOffset( pTranslationOffset[boneIndex], pTranslationVelocity[boneIndex], damping, decay, _elapsedSeconds );
            const quaternion offset = PoseInertializerInternal::makeFromScaledAngleAxis(
                PoseInertializerInternal::computeDecayedOffset( pRotationOffset[boneIndex], pRotationVelocity[boneIndex], damping, decay, _elapsedSeconds ) );
            pRotation[boneIndex] = ( offset * pRotation[boneIndex] ).normalize();
        }
    }

    void PoseInertializer::reset()
    {
        _listTranslationOffset.clear();
        _listTranslationVelocity.clear();
        _listRotationOffset.clear();
        _listRotationVelocity.clear();
        _halfLife       = Duration::zero();
        _elapsedSeconds = 0.0f;
        _bActive        = SW_FALSE;
    }

} // namespace sw
