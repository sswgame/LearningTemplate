#include "pch.h"

#include "Engine/Animation/Component/LocomotionWarpingComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

namespace sw
{
    namespace
    {
        constexpr float32 kMinMovingSpeed   = 0.1f;  ///< 이보다 느리면 서 있는 것으로 본다(m/s)
        constexpr float32 kMinAuthoredSpeed = 0.05f; ///< 클립 속도가 이보다 작으면 보폭을 맞추지 않는다
    } // namespace

    AnimationPoseAccess LocomotionWarpingComponent::getPoseAccess() const
    {
        return isOrientingPose() ? AnimationPoseAccess::Writes : AnimationPoseAccess::ReadsOnly;
    }

    void LocomotionWarpingComponent::runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context )
    {
        if ( phase == AnimationPhase::Time )
            _lastDeltaSeconds = context._deltaSeconds;
        else if ( phase == AnimationPhase::PostProcess )
            applyOrientation( skeletalMesh );
    }

    void LocomotionWarpingComponent::finishAnimationFrame( SkeletalMeshComponent& skeletalMesh )
    {
        updateFromMovement( skeletalMesh );
    }

    void LocomotionWarpingComponent::onAnimationMeshDetached( SkeletalMeshComponent& skeletalMesh )
    {
        _phaseTaskLink.onMeshDetached( skeletalMesh );
    }

    LocomotionWarpingComponent::LocomotionWarpingComponent( GameObject& owner )
        : Component{ owner }
        , _orientationAngle{ 0.0f }
        , _listResolvedBone{}
        , _boundSkeletonID{}
        , _phaseTaskLink{}
        , _previousPosition{}
        , _teleport{}
        , _measuredVelocity{}
        , _strideScale{ 1.0f }
        , _lastDeltaSeconds{ 0.0f }
        , _bHasPrevious{ SW_FALSE }
        , _bStrideWarping{ SW_TRUE }
        , _bOrientationWarping{ SW_TRUE }
        , _bPlayRateHeld{ SW_FALSE }
    {
        setCanEverTick( false );
    }

    LocomotionWarpingComponent::~LocomotionWarpingComponent()
    {
        _phaseTaskLink.unlink();
    }

    void LocomotionWarpingComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        linkToUnit();
    }

    void LocomotionWarpingComponent::onEndPlay()
    {
        _phaseTaskLink.unlink();
        Component::onEndPlay();
    }

    void LocomotionWarpingComponent::linkToUnit()
    {
        SkeletalMeshComponent*                   pSkeletalMesh = getOwner().getComponent<SkeletalMeshComponent>();
        static constexpr AnimationPhaseTaskTable kPhaseTask =
            AnimationPhaseTaskTable::make<&LocomotionWarpingComponent::isAnimationActive, &LocomotionWarpingComponent::getPoseAccess, &LocomotionWarpingComponent::runAnimationPhase>()
                .with<&AnimationPhaseTaskTable::_finish, &LocomotionWarpingComponent::finishAnimationFrame>()
                .with<&AnimationPhaseTaskTable::_meshDetached, &LocomotionWarpingComponent::onAnimationMeshDetached>();
        if ( _phaseTaskLink.link( pSkeletalMesh, kPhaseTask, *this ) )
            _bHasPrevious = false;
    }

    void LocomotionWarpingComponent::onWorldOriginShifted( const float3& delta )
    {
        _previousPosition += delta;
    }

    void LocomotionWarpingComponent::updateFromMovement( SkeletalMeshComponent& skeletalMesh )
    {
        GameObject&     owner = skeletalMesh.getOwner();
        SceneComponent* pRoot = skeletalMesh.findOwnerScene();
        if ( pRoot == nullptr )
            return;
        // 속도 — 캐릭터 컨트롤러가 있으면 그 마지막 스텝의 속도, 없으면 트랜스폼 변화 ÷ 프레임 시간.
        if ( _teleport.consume( *pRoot ).has_value() )
            _bHasPrevious = false; // 순간이동은 걸음이 아니다
        const float3                        position    = pRoot->getWorldPosition();
        const CharacterControllerComponent* pController = owner.getComponent<CharacterControllerComponent>();
        if ( pController != nullptr && pController->hasBegunPlay() )
            _measuredVelocity = pController->getVelocity();
        else if ( _bHasPrevious && _lastDeltaSeconds > 0.0f )
            _measuredVelocity = ( position - _previousPosition ) * ( 1.0f / _lastDeltaSeconds );
        _measuredVelocity._y = 0.0f;
        _previousPosition    = position;
        _bHasPrevious        = true;
        const float32 speed  = _measuredVelocity.getLength();

        SkeletalAnimatorComponent* pAnimator = owner.getComponent<SkeletalAnimatorComponent>();
        _strideScale                         = 1.0f;
        // 재생 속도를 쥔 쪽(페어드 애니메이션 세션)이 있으면 속도를 쓰지 않는다.
        const bool bWritesPlayRate = _bStrideWarping && _bPlayRateHeld == false && pAnimator != nullptr;
        if ( bWritesPlayRate )
        {
            const float32 authored = pAnimator->getCurveValue( _speedCurve );
            if ( authored > kMinAuthoredSpeed )
            {
                const float32 rate = MathUtil::clamp( speed / authored, _minPlayRate, _maxPlayRate );
                pAnimator->setPlayRate( rate );
                _strideScale = speed / ( authored * rate );
            }
        }

        _orientationAngle = 0.0f;
        if ( _bOrientationWarping && speed >= kMinMovingSpeed )
        {
            const float32 facingYaw  = OrientationUtil::computeYawFromWorld( pRoot->getWorldMatrix() );
            const float32 movingYaw  = OrientationUtil::computeYaw( _measuredVelocity );
            float32       difference = MathUtil::wrapAngle( movingYaw - facingYaw );
            // 뒤로 가는 이동은 뒷걸음 클립이 맡는다 — 하체를 반 바퀴 돌리지 않고 반대쪽으로 접는다.
            if ( difference > MathUtil::kHalfPi )
                difference -= MathUtil::kPi;
            else if ( difference < -MathUtil::kHalfPi )
                difference += MathUtil::kPi;
            _orientationAngle = MathUtil::clamp( difference, -_maxOrientationAngle.radians(), _maxOrientationAngle.radians() );
        }
    }

    void LocomotionWarpingComponent::applyOrientation( SkeletalMeshComponent& skeletalMesh )
    {
        if ( isOrientingPose() == false )
            return;
        // 후처리 단계에서 읽는 것은 자기 유닛의 모델 공간(기본 포즈 단계가 끝난 값)뿐이라 위 유닛 의존 선언이 필요 없다. 쓴 로컬 포즈의 모델 공간은 후처리 끝에 유닛이 다시 구한다.
        const Skeleton&         skeleton  = skeletalMesh.getSkeleton();
        const vector<float4x4>& listModel = skeletalMesh.getModelSpaceTransforms();
        Pose&                   pose      = skeletalMesh.getLocalPose();
        const float3            characterUp{ 0.0f, 1.0f, 0.0f };
        if ( _boundSkeletonID != skeleton.getContentID() )
        {
            _listResolvedBone.clear();
            _boundSkeletonID = skeleton.getContentID();
        }
        _listResolvedBone.resize( _listOrientationBone.size() );
        for ( size_t entryIndex = 0; entryIndex < _listOrientationBone.size(); ++entryIndex )
        {
            const LocomotionOrientationBone& entry    = _listOrientationBone[entryIndex];
            ResolvedBone&                    resolved = _listResolvedBone[entryIndex];
            if ( resolved._name != entry._bone ) // 처음이거나 프로퍼티가 바뀐 줄
            {
                resolved._name  = entry._bone;
                resolved._index = skeleton.findBoneIndex( entry._bone ).value_or( constant::InvalidIndex::kUint32 );
            }
            const uint32 boneIndex = resolved._index;
            if ( boneIndex >= listModel.size() )
                continue;
            // 캐릭터 위 축을 부모 공간으로 옮겨 그 축으로 돌린다(뼈 자리는 그대로) — 위 축 둘레 회전은 위 축을 바꾸지 않아 사슬 아래 뼈도 같은 축을 쓴다.
            const int32      parentIndex = skeleton.getBone( boneIndex )._parentIndex;
            const float4x4   parentFrame = parentIndex >= 0 ? pose.computeChildFrame( static_cast<uint32>( parentIndex ), listModel ) : float4x4::Identity;
            const float3     axis        = float3::transformVector( characterUp, parentFrame.inverseAffine() ).normalized();
            const quaternion turn        = quaternion::makeFromAxisAngle( axis, _orientationAngle * entry._weight );
            BoneTransform    local       = pose.getBoneTransform( boneIndex );
            local._rotation              = quaternion::concatenate( local._rotation, turn ).normalized(); // 로컬 회전 뒤에 돈다
            pose.setBoneTransform( boneIndex, local );
        }
    }
} // namespace sw
