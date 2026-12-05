#include "pch.h"

#include "Engine/Animation/Component/MotionWarpingComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"

namespace sw
{
    MotionWarpingBinding::MotionWarpingBinding( MotionWarpingComponent& owner )
        : _owner{ owner }
    {
    }

    void MotionWarpingBinding::modifyRootMotion( const SkeletalAnimatorComponent& animator, RootMotionFrame& inoutFrame )
    {
        _owner.warpRootMotion( animator, inoutFrame );
    }

    MotionWarpingComponent::MotionWarpingComponent()
        : _binding{ *this }
        , _listTarget{}
        , _listWindow{}
        , _animatorRegistration{}
    {
        setCanEverTick( false );
    }

    MotionWarpingComponent::~MotionWarpingComponent()
    {
        unlinkFromAnimator();
    }

    void MotionWarpingComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        linkToAnimator();
    }

    void MotionWarpingComponent::onEndPlay()
    {
        _listWindow.clear();
        unlinkFromAnimator();
        Component::onEndPlay();
    }

    void MotionWarpingComponent::linkToAnimator()
    {
        GameObject*                pOwner    = getOwner();
        SkeletalAnimatorComponent* pAnimator = pOwner != nullptr ? pOwner->getComponent<SkeletalAnimatorComponent>() : nullptr;
        if ( pAnimator == nullptr )
            return;
        _animatorRegistration = pAnimator->registerRootMotionModifier( &_binding );
    }

    void MotionWarpingComponent::unlinkFromAnimator()
    {
        _animatorRegistration.reset(); // 애니메이터가 먼저 사라졌으면 구독이 이미 무효다
    }

    void MotionWarpingComponent::setWarpTarget( const hashed_string& name, const float3& position, float32 yaw )
    {
        if ( MotionWarpTarget* pTarget = VectorUtil::findBy<&MotionWarpTarget::_name>( _listTarget, name ) )
        {
            pTarget->_position = position;
            pTarget->_yaw      = yaw;
            return;
        }
        _listTarget.push_back( MotionWarpTarget{ name, position, yaw } );
    }

    void MotionWarpingComponent::setWarpTargetFromTransform( const hashed_string& name, const float4x4& worldTransform )
    {
        setWarpTarget( name, worldTransform.getTranslation(), OrientationUtil::computeYawFromWorld( worldTransform ) );
    }

    void MotionWarpingComponent::onWorldOriginShifted( const float3& delta )
    {
        for ( MotionWarpTarget& target : _listTarget )
        {
            target._position += delta;
        }
    }

    void MotionWarpingComponent::clearWarpTarget( const hashed_string& name )
    {
        if ( const optional<size_t> targetIndex = VectorUtil::findIndexBy<&MotionWarpTarget::_name>( _listTarget, name ) )
            _listTarget.erase( _listTarget.begin() + static_cast<ptrdiff_t>( *targetIndex ) );
    }

    const MotionWarpTarget* MotionWarpingComponent::findWarpTarget( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&MotionWarpTarget::_name>( _listTarget, name );
    }

    bool MotionWarpingComponent::beginWindow( const MotionWarpWindow& window )
    {
        // 창은 루트 모션 프레임의 클립(현재 슬롯이 바로 재생하는 클립)과 맞을 때만 휜다. 블렌드 스페이스 표본 · 포즈 노드 입력 · 레이어의 알림이 연 창은
        // 영영 맞지 않아 조용히 아무것도 안 하므로 여기서 오류로 막는다. 페이드로 들어오는 클립은 곧 현재 슬롯이 되므로 받는다.
        const GameObject*                pOwner      = getOwner();
        const SkeletalAnimatorComponent* pAnimator   = pOwner != nullptr ? pOwner->getComponent<SkeletalAnimatorComponent>() : nullptr;
        const AnimationPlayer*           pPlayer     = pAnimator != nullptr ? &pAnimator->getGraphPlayer().getPlayer() : nullptr;
        const bool                       bDirectClip = pPlayer != nullptr && window._pClip != nullptr && ( window._pClip == pPlayer->getCurrentPlayable() || window._pClip == pPlayer->getNextPlayable() );
        if ( bDirectClip == false )
        {
            SW_LOG_ERROR_ID( "MotionWarping.WindowNotOnPlayedClip", "Motion warp window '%#' on '%#' does not come from a clip the animator plays directly (blend space sample, pose node input or layer); it is ignored",
                             window._target.c_str(), pOwner != nullptr ? pOwner->getName().c_str() : "?" );
            return false;
        }
        for ( MotionWarpWindow& open : _listWindow )
        {
            if ( open._target == window._target && open._pClip == window._pClip )
            {
                open = window;
                return true;
            }
        }
        _listWindow.push_back( window );
        return true;
    }

    void MotionWarpingComponent::endWindow( const hashed_string& target, const IAnimationPlayable* pClip )
    {
        for ( size_t windowIndex = 0; windowIndex < _listWindow.size(); ++windowIndex )
        {
            if ( _listWindow[windowIndex]._target == target && _listWindow[windowIndex]._pClip == pClip )
            {
                _listWindow[windowIndex]._bEnding = true;
                return;
            }
        }
    }

    void MotionWarpingComponent::warpRootMotion( const SkeletalAnimatorComponent& animator, RootMotionFrame& inoutFrame )
    {
        (void)animator;
        // 불리는 때는 모든 단계가 끝난 뒤 게임 스레드의 루트 모션 적용이다. 읽는 것은 오브젝트 루트의 월드 변환과 클립 데이터뿐이고 어떤 유닛의 본 포즈도 읽지 않는다.
        const GameObject*     pOwner = getOwner();
        const SceneComponent* pRoot  = pOwner != nullptr ? pOwner->getPrimarySceneComponent() : nullptr;
        const bool            bWarp  = pRoot != nullptr && inoutFrame._pClip != nullptr && inoutFrame._bClipWrapped == SW_FALSE;
        for ( size_t windowIndex = 0; bWarp && windowIndex < _listWindow.size(); ++windowIndex )
        {
            const MotionWarpWindow& window  = _listWindow[windowIndex];
            const MotionWarpTarget* pTarget = findWarpTarget( window._target );
            if ( pTarget == nullptr || window._pClip != inoutFrame._pClip )
                continue;
            // 이번 프레임 앞에서 창 끝까지 남은 시간 — 이번 프레임이 그 몫만큼 고침을 맡는다(끝 프레임에 1).
            const float32 remainingBefore = window._endTime - inoutFrame._previousClipTime;
            if ( remainingBefore <= 1.0e-5f )
                continue;
            const float32        frameTime = inoutFrame._clipTime - inoutFrame._previousClipTime;
            const float32        fraction  = MathUtil::clamp( frameTime / remainingBefore, 0.0f, 1.0f );
            const AnimationClip& clip      = *inoutFrame._pClip;
            // 이번 프레임 뒤에 클립이 창 끝까지 더 갈 루트 모션(캐릭터 공간 → 지금 월드 회전).
            BoneTransform remaining{};
            if ( inoutFrame._clipTime < window._endTime )
            {
                AnimationTimeStep rest{};
                rest._previousTime = inoutFrame._clipTime;
                rest._currentTime  = window._endTime;
                remaining          = clip.computeRootMotionDelta( rest );
            }
            const float4x4 world = pRoot->getWorldMatrix();
            if ( window._bTranslation )
            {
                const float3 remainingWorld = float3::transformVector( remaining._translation, world );
                float3       correction     = pTarget->_position - pRoot->getWorldPosition() - ( inoutFrame._worldTranslation + remainingWorld );
                if ( window._bVertical == false )
                    correction._y = 0.0f;
                inoutFrame._worldTranslation = inoutFrame._worldTranslation + correction * fraction;
            }
            if ( window._bRotation )
            {
                const float32    currentYaw   = OrientationUtil::computeYawFromWorld( world );
                const float32    frameYaw     = OrientationUtil::computeYawFromRotation( inoutFrame._rotation );
                const float32    remainingYaw = OrientationUtil::computeYawFromRotation( remaining._rotation );
                const float32    needed       = MathUtil::wrapAngle( pTarget->_yaw - currentYaw - frameYaw - remainingYaw );
                const quaternion turn         = quaternion::makeFromAxisAngle( float3{ 0.0f, 1.0f, 0.0f }, needed * fraction );
                inoutFrame._rotation          = ( inoutFrame._rotation * turn ).normalize();
            }
        }
        // 끝이 울린 창은 이번 프레임까지 휘고 닫는다.
        for ( size_t windowIndex = _listWindow.size(); windowIndex > 0; --windowIndex )
        {
            if ( _listWindow[windowIndex - 1]._bEnding )
                _listWindow.erase( _listWindow.begin() + static_cast<ptrdiff_t>( windowIndex - 1 ) );
        }
    }
} // namespace sw
