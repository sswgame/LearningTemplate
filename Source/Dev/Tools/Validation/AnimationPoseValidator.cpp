/**
 * @file AnimationPoseValidator.cpp
 * @brief 유닛의 포즈 · 스킨 팔레트 검사(`IAnimationPoseValidator`)입니다. NaN · 무한대가 든 첫 본을 알리고, 읽기만 한다고 선언한 단계 작업이 포즈를 썼으면 단언합니다.
 */
#include "pch.h"

#include "Core/Diagnostics/NanDiagnostic.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/Logger.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationPhaseTask.h"
#include "Engine/Animation/Scene/IAnimationPoseValidator.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/DevCallTable.h"

namespace sw
{
    namespace
    {
        /** @brief 이 스레드에서 시작했고 아직 끝나지 않은 읽기 전용 작업의 포즈와, 그때의 지문입니다. */
        struct RunningReadOnlyTask
        {
            const Pose* _pPose{ nullptr }; ///< 비었으면 nullptr
            uint64      _digest{ 0 };
        };

        /** @brief 작업이 잡을 기다리는 동안 이 스레드가 다른 유닛의 단계를 대신 돌 수 있어 겹친 만큼 든다. */
        constexpr size_t kMaxNestedTaskCount = 8;

        thread_local RunningReadOnlyTask t_arrRunningTask[kMaxNestedTaskCount]{};

        /**
         * @class AnimationPoseValidator
         * @brief 멤버가 없어 워커 여럿이 함께 부릅니다. 시작 때의 지문은 스레드마다 든다(시작과 끝은 같은 스레드다).
         */
        class AnimationPoseValidator final : public IAnimationPoseValidator
        {
        public:
            void onTaskStarted( const AnimationPhaseTask& task, const Pose& pose, const vector<float32>& listMorphWeight ) const override
            {
                RunningReadOnlyTask* const pPrevious = findRunningTask( &pose );
                if ( pPrevious != nullptr )
                    *pPrevious = {}; // 끝을 받지 못한 지난 시작이다(작업이 던졌다)
                if ( task.call<&AnimationPhaseTaskTable::_poseAccess>() != AnimationPoseAccess::ReadsOnly )
                    return;
                // shortcut: 칸보다 깊이 겹친 작업은 검사하지 않는다 — 작업이 잡을 기다리는 일이 드물어 한두 겹이다. 더 깊어지면 칸을 늘린다
                RunningReadOnlyTask* const pEmpty = findRunningTask( nullptr );
                if ( pEmpty != nullptr )
                    *pEmpty = RunningReadOnlyTask{ &pose, computePoseDigest( pose, listMorphWeight ) };
            }

            // 포즈 접근 선언은 군중 공유가 믿는 계약이다 — 읽기만 한다고 선언한 작업이 포즈나 모프 가중치를 쓰면 묶음의 포즈를 덮거나(공유 유닛은 이 단계를 돌지 않아
            // 쓰기가 사라지거나) 한다. 반대 방향(쓴다고 선언하고 안 쓴다)은 값이 같은 쓰기가 있을 수 있어 단언할 수 없으므로 작업마다 선언과 쓰기가 같은 판정을 쓰게 하고 테스트로 막는다.
            void onTaskFinished( AnimationPhase phase, const Pose& pose, const vector<float32>& listMorphWeight ) const override
            {
                RunningReadOnlyTask* const pRunning = findRunningTask( &pose );
                if ( pRunning == nullptr )
                    return;
                const uint64 before = pRunning->_digest;
                *pRunning           = {};
                SW_LOG_ASSERT( before == computePoseDigest( pose, listMorphWeight ),
                               "An animation phase task declared AnimationPoseAccess::ReadsOnly changed the pose or morph weights (phase %#)", static_cast<uint32>( phase ) );
            }

            // 언리얼 `DiagnosticCheckNaN` 자리다. 단계의 작업이 모두 돈 뒤 배열 셋을 한 번씩 훑는다 — 본마다 검사하지 않는다.
            void onPoseReady( const SkeletalMeshComponent& component, const Pose& pose, const utf8* pStage ) const override
            {
                const uint32 boneCount = pose.getBoneCount();
                const size_t firstBone = MathUtil::min( NanDiagnostic::findFirstNonFinite( pose.getTranslations().data(), boneCount ),
                                                        MathUtil::min( NanDiagnostic::findFirstNonFinite( pose.getRotations().data(), boneCount ),
                                                                       NanDiagnostic::findFirstNonFinite( pose.getScales().data(), boneCount ) ) );
                if ( firstBone >= boneCount )
                    return;
                const uint32 boneIndex = static_cast<uint32>( firstBone );
                SW_LOG_ERROR_ONCE_FOR_ID( "SkeletalMeshComponent.NonFinitePose", component.getOwnerName().view(),
                                          "'%#' has a non-finite %# at bone '%#' (index %#) - check this phase's animation tasks (clip data, blend weights, IK targets)",
                                          component.getOwnerName().c_str(), pStage, getBoneName( component, boneIndex ), boneIndex );
            }

            // 포즈가 유한한데 걸리면 메시의 역 바인드 행렬이 깨진 것이다.
            void onSkinPaletteReady( const SkeletalMeshComponent& component, const vector<float4x4>& listPalette ) const override
            {
                const size_t firstBone = NanDiagnostic::findFirstNonFinite( listPalette.data(), listPalette.size() );
                if ( firstBone >= listPalette.size() )
                    return;
                const uint32 boneIndex = static_cast<uint32>( firstBone );
                SW_LOG_ERROR_ONCE_FOR_ID( "SkeletalMeshComponent.NonFiniteSkinPalette", component.getOwnerName().view(),
                                          "'%#' has a non-finite skinning matrix at bone '%#' (index %#) - the pose or the mesh's inverse bind matrix is broken",
                                          component.getOwnerName().c_str(), getBoneName( component, boneIndex ), boneIndex );
            }

        private:
            /** @brief 이 스레드의 칸에서 포즈가 @p pPose 인 것을 찾습니다. nullptr 을 주면 빈 칸이고, 없으면 nullptr 입니다. */
            static RunningReadOnlyTask* findRunningTask( const Pose* pPose )
            {
                for ( RunningReadOnlyTask& running : t_arrRunningTask )
                {
                    if ( running._pPose == pPose )
                        return &running;
                }
                return nullptr;
            }

            /**
             * @brief 로컬 포즈와 모프 가중치의 비트 지문입니다. 저장하지 않고 작업 앞뒤로만 견줍니다.
             * @details 쓰기를 잡는 지문이라 -0 · NaN 비트가 바뀐 것도 쓰기다. 정규화하지 않고 비트째 접는다. 배열마다 개수를 넣어 이웃 배열과 경계가 섞이지 않게 한다.
             *          읽기 전용 작업마다 단계마다 두 번 도는 길이다. 바이트마다 앞 곱을 기다리는 `Hasher` 로 접으면 본 61 개에 약 1.5 us 라 검사가 포즈 계산만큼 들었다.
             *          32 비트 낱말을 칸 16 개에 나눠 접으면 벡터화되고, 칸의 걸음(xor · 홀수 곱)은 일대일이라 낱말 하나가 바뀌면 그 칸이 반드시 바뀐다.
             */
            static uint64 computePoseDigest( const Pose& pose, const vector<float32>& listMorphWeight )
            {
                constexpr size_t kDigestCount = 16;
                Hasher           hasher;
                uint32           arrDigest[kDigestCount]{};
                const auto       addArray = [&hasher, &arrDigest]( const auto& listValue )
                {
                    const size_t         valueCount = listValue.size() * ( sizeof( *listValue.data() ) / sizeof( float32 ) );
                    const float32* const pValue     = reinterpret_cast<const float32*>( listValue.data() );
                    const auto           addValues  = [&arrDigest, pValue]( size_t start, size_t count )
                    {
                        for ( size_t index = 0; index < count; ++index )
                        {
                            arrDigest[index] = ( arrDigest[index] ^ BitUtil::floatToBits( pValue[start + index] ) ) * RandomMix::kGoldenRatio32;
                        }
                    };
                    hasher.add( static_cast<uint64>( valueCount ) );
                    const size_t tailStart = valueCount - valueCount % kDigestCount;
                    for ( size_t start = 0; start < tailStart; start += kDigestCount )
                    {
                        addValues( start, kDigestCount );
                    }
                    addValues( tailStart, valueCount - tailStart );
                };
                addArray( pose.getTranslations() );
                addArray( pose.getRotations() );
                addArray( pose.getScales() );
                addArray( pose.getSegmentScales() );
                addArray( listMorphWeight );
                for ( const uint32 digest : arrDigest )
                {
                    hasher.add( digest );
                }
                return hasher.finish();
            }

            /** @brief 본 @p boneIndex 의 이름입니다(로그용). 스켈레톤 밖이면 빈 글입니다. */
            static const utf8* getBoneName( const SkeletalMeshComponent& component, uint32 boneIndex )
            {
                const Skeleton& skeleton = component.getSkeleton();
                return boneIndex < skeleton.getBoneCount() ? skeleton.getBone( boneIndex )._name.c_str() : "";
            }
        };

#if defined( SW_DO_CHECKS )
        const AnimationPoseValidator                                           s_animationPoseValidator{};
        const DevCallRegistration<&DevCallTable::_animationPose>::AutoRegister s_animationPoseValidatorAutoRegister{ &s_animationPoseValidator };
#endif
    } // namespace
} // namespace sw
