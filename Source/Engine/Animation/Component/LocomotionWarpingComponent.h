/**
 * @file LocomotionWarpingComponent.h
 * @brief 이동 보정 — 보폭(실제 속도 ÷ 클립이 적은 속도로 재생 배율)과 방향(이동 방향과 몸 방향의 차이만큼 하체 뼈를 위 축으로 돌림)을 맞춥니다.
 * @details 언리얼 Stride Warping · Orientation Warping 의 단순형입니다. 모두 데이터(PROPERTY)입니다:
 *          - 보폭: 클립 커브 `_speedCurve`(임포트 곁 데이터가 적은 클립의 이동 속도, m/s)와 실제 수평 속도(캐릭터 컨트롤러 → 없으면 트랜스폼 변화)로
 *            애니메이터 재생 배율을 [`_minPlayRate`, `_maxPlayRate`] 안에서 고릅니다. 배율로 못 맞춘 나머지는 `getStrideScale()` — 발 IK(PoseModifier)가
 *            보폭을 늘리고 줄일 자리입니다(여기서는 값만 낸다).
 *          - 방향: 이동 방향과 몸 앞의 요 차이(뒤로 가면 반대로 접고, ±`_maxOrientationAngle`)를 `_listOrientationBone` 의 뼈마다 가중치만큼 캐릭터 위 축으로
 *            돌립니다(골반 +1, 가슴 -0.5 처럼 — 다리는 이동 방향을, 상체는 몸 방향을 본다). 후처리 단계(PostProcess)에서 돕니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/SceneTeleportCursor.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class LocomotionWarpingComponent;

    /** @brief 방향 보정이 돌리는 뼈 하나와 그 몫입니다. */
    REFLECT()
    struct SW_API LocomotionOrientationBone
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Bone rotated around the character up axis" )
        hashed_string _bone{};
        PROPERTY( Tooltip = "Share of the orientation angle (1 = full, negative counter-rotates)" )
        float32 _weight{ 1.0f };
    };
} // namespace sw

namespace sw
{
    /** @class LocomotionWarpingComponent @brief 파일 머리말 참고. 같은 오브젝트의 유닛 · 애니메이터에 붙습니다. */
    REFLECT( Category = "Animation", DisplayName = "Locomotion Warping", Tooltip = "Stride (play rate) and orientation (lower body yaw) adaptation to the actual movement" )
    class SW_API LocomotionWarpingComponent : public Component
    {
    public:
        REFLECT_BODY();

        LocomotionWarpingComponent();
        ~LocomotionWarpingComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        /** @brief 지난 프레임 자리를 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;

        /** @brief 마지막 프레임의 방향 보정 각(라디안)입니다. */
        float32 getOrientationAngle() const { return _orientationAngle; }
        /** @brief 재생 배율로 못 맞춘 보폭 배율입니다(1 = 맞음). 발 IK 가 읽을 자리입니다. */
        float32 getStrideScale() const { return _strideScale; }
        /** @brief 마지막으로 측정한 수평 속도(월드, m/s)입니다. */
        const float3& getMeasuredVelocity() const { return _measuredVelocity; }
        /**
         * @brief 이번 프레임 후처리가 뼈를 돌릴지 반환합니다(방향 보정이 켜졌고 각이 0 이 아니며 뼈가 있다). 포즈 접근 선언과 `applyOrientation` 이 같은 판정을 쓴다.
         * @details 각은 지난 프레임의 마무리(`finishAnimationFrame`)에서 정해져 이번 프레임 안에서는 바뀌지 않으므로 군중 공유가 시간 단계 뒤에 읽어도 후처리와 같다.
         */
        bool isOrientingPose() const { return _bOrientationWarping && _orientationAngle != 0.0f && _listOrientationBone.empty() == false; }
        /** @brief 뼈 목록을 정합니다(코드 · 테스트). */
        void setOrientationBones( const vector<LocomotionOrientationBone>& listBone ) { _listOrientationBone = listBone; }
        /**
         * @brief 재생 속도를 다른 쪽이 쥐었는지 정합니다(게임 스레드). 쥔 동안 보폭 보정은 재생 속도를 쓰지 않고 보폭 배율은 1 입니다.
         * @details 페어드 애니메이션 세션(`PairedAnimationSession`)이 역할에 들어올 때 쥐고 나갈 때 놓는다 — 세션 시계는 모든 역할의 속도가 1 이라는
         *          데에 기대므로, 여기서 속도를 바꾸면 세션이 어긋남으로 보고 중단한다. 세션은 위 층(Character)라 이쪽이 세션을 묻지 않고 세션이 알려 준다.
         */
        void setPlayRateHeld( bool bHeld ) { _bPlayRateHeld = bHeld; }
        FUNCTION( Watch = "LocomotionWarping.PlayRateHeld", Tooltip = "1 while another system (a paired animation session) holds the first locomotion warping's play rate" )
        bool isPlayRateHeld() const { return _bPlayRateHeld; }

    private:
        // 유닛 단계 작업의 훅(`AnimationPhaseTaskTable`, `linkToUnit` 이 표를 짓는다).
        bool isAnimationActive() const { return false; }
        /** @brief 후처리 단계에서 몸 방향 본을 돌릴 때(`isOrientingPose`)만 포즈를 쓴다. 서 있거나 방향 보정이 없으면 읽기만 하므로 군중 묶음을 나눌 수 있다. */
        AnimationPoseAccess getPoseAccess() const;
        void                runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context );
        void                finishAnimationFrame( SkeletalMeshComponent& skeletalMesh );
        void                onAnimationMeshDetached( SkeletalMeshComponent& skeletalMesh );
        /** @brief 게임 스레드 — 속도를 재고 재생 배율 · 방향 각을 정합니다. */
        void updateFromMovement( SkeletalMeshComponent& skeletalMesh );
        /** @brief 후처리 — 방향 각만큼 뼈를 돌립니다(워커). */
        void applyOrientation( SkeletalMeshComponent& skeletalMesh ) const;
        void linkToUnit();
        void unlinkFromUnit();

    private:
        PROPERTY( Required, Category = "Stride", DisplayName = "Speed Curve", Tooltip = "Clip curve holding the authored movement speed (m/s)" )
        hashed_string _speedCurve{};
        PROPERTY( Category = "Stride", DisplayName = "Min Play Rate", Min = 0.1, Max = 4.0 )
        float32 _minPlayRate{ 0.6f };
        PROPERTY( Category = "Stride", DisplayName = "Max Play Rate", Min = 0.1, Max = 4.0 )
        float32 _maxPlayRate{ 1.6f };
        PROPERTY( Category = "Orientation", DisplayName = "Max Angle", Min = 0.0, Max = 179.9 )
        Radians _maxOrientationAngle{ Radians::fromRadians( 1.0f ) };
        PROPERTY( Category = "Orientation", DisplayName = "Bones", Tooltip = "Bones turned around the character up axis and their share" )
        vector<LocomotionOrientationBone> _listOrientationBone{};

        Subscription           _phaseTaskRegistration; ///< 유닛 단계 작업 등록 구독(놓으면 유닛에서 빠진다)
        SkeletalMeshComponent* _pSkeletalMesh;         ///< 같은 오브젝트의 유닛(일을 건 곳 — 유닛이 사라지면 알려 준다)
        PROPERTY( Transient )
        float3 _previousPosition;
        PROPERTY( Transient )
        SceneTeleportCursor _teleport;
        PROPERTY( Transient )
        float3 _measuredVelocity;
        PROPERTY( Transient )
        float32 _orientationAngle;
        PROPERTY( Transient )
        float32 _strideScale;
        PROPERTY( Transient )
        float32 _lastDeltaSeconds;
        PROPERTY( Transient )
        uint8 _bHasPrevious : 1;
        PROPERTY( Category = "Stride", DisplayName = "Stride Warping", Tooltip = "Scale the play rate by actual speed / clip speed" )
        uint8 _bStrideWarping : 1;
        PROPERTY( Category = "Orientation", DisplayName = "Orientation Warping", Tooltip = "Turn the lower body toward the movement direction" )
        uint8 _bOrientationWarping : 1;
        PROPERTY( Transient )
        uint8 _bPlayRateHeld : 1; ///< 재생 속도를 다른 쪽(페어드 애니메이션 세션)이 쥐었다
    };
} // namespace sw
