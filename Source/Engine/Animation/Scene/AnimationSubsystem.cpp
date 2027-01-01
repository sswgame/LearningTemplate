#include "pch.h"

#include "Engine/Animation/Scene/AnimationSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Delegate/Delegate.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Time/Duration.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Animation/AnimationPlayer.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/SkeletonBoneLOD.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/View/LODView.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/Rendering/Visual/Component/SpotLightComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"

#include <algorithm>
#include <limits>

namespace sw
{
    /**
     * @brief `-gv_animationLod=0` — 애니메이션 LOD(가시성 · 갱신 주기 · 본 LOD · 예산)를 끕니다. 비교 측정 · 진단용입니다.
     */
    SW_GLOBAL_VARIABLE( int32, gv_animationLod, 1, "Animation LOD: frustum visibility, update rate, bone LOD and budget (0 = every skeletalMesh every frame)" );

    /**
     * @brief `-gv_animationForceVertexAnimation=1` — 군중 공유를 켠 모든 유닛을 거리와 상관없이 VAT 로 그립니다.
     * @details 성능 설정이라 배포본에도 있다 — 약한 기기(모바일)가 군중 전체를 텍스처 애니메이션으로 돌린다. 언리얼 Animation Sharing 의 플랫폼별 스케일러빌리티 · 유니티 GPU 군중 설정과 같은 자리다.
     */
    SW_GLOBAL_VARIABLE( int32, gv_animationForceVertexAnimation, 0, "Draw every crowd-shared skeletalMesh with vertex animation regardless of distance (low-end scalability, verification)" );

    namespace
    {
        constexpr int32 kAutoLODGrade = -1; ///< 등급을 고정하지 않는다(판정한 등급을 쓴다)

        struct AnimationSubsystemInternal
        {
            /** @brief 성분 안에서 한 유닛이 이어서 돌리는 포즈 단계의 수와 순서입니다(`AnimationPhase::Time` 은 유닛을 시작할 때 먼저 돈다). */
            static constexpr uint32         kPosePhaseCount = 4;
            static constexpr AnimationPhase kArrPosePhase[kPosePhaseCount]{ AnimationPhase::BasePose, AnimationPhase::Attachment, AnimationPhase::PostProcess, AnimationPhase::Interpolation };

            static constexpr uint8 kActive        = 1u << 0u; ///< 이번 프레임에 일한다
            static constexpr uint8 kPrepareNeeded = 1u << 1u; ///< 게임 스레드 준비 훅이 할 일이 있다
            static constexpr uint8 kCrowdInUse    = 1u << 2u; ///< 군중을 켰거나 쓰는 중이다
            static constexpr uint8 kSyncPlayer    = 1u << 3u; ///< 동기 그룹에 드는 플레이어가 있다

            /** @brief 유닛 하나의 시간 단계를 돌립니다. 포즈를 만들 유닛이면 @p inoutPoseNeededCount 를 올리고, 동기 그룹에 들면 `kSyncPlayer`, 아니면 0 을 돌려줍니다. */
            static uint8 runTimePhase( SkeletalMeshComponent& skeletalMesh, uint32& inoutPoseNeededCount )
            {
                skeletalMesh.runAnimationPhase( AnimationPhase::Time );
                inoutPoseNeededCount += skeletalMesh.isPoseNeededThisFrame() ? 1u : 0u;
                return static_cast<uint8>( skeletalMesh.hasSyncPlayer() ? kSyncPlayer : 0u );
            }

            /**
             * @brief 등록된 유닛마다 `beginAnimationFrame` 과 시간 단계를 이어서 돌리는 잡입니다. 둘 다 자기 유닛만 읽고 쓰므로 순서가 없고, 일하는지와 직렬 순회가 물을 것(위 비트)을 자기 칸 번호에 적는다.
             *        준비 훅이 필요한 유닛의 시간 단계는 준비 뒤에 `TimeJob` 이 돌린다. 압축(결정적 순서)은 게임 스레드가 한다. 워커는 포인터만 받습니다.
             */
            struct BeginJob
            {
                SkeletalMeshComponent* const* _ppSkeletalMesh{ nullptr };
                uint8*                        _pActive{ nullptr };
                atomic<uint8>*                _pAnyBits{ nullptr };         ///< 유닛들의 비트를 모두 합친 것(청크마다 한 번 더한다) — 준비할 유닛 · 군중 유닛 · 동기 플레이어가 하나라도 있는지
                atomic<uint32>*               _pPoseNeededCount{ nullptr }; ///< 이번 프레임에 포즈를 만들 유닛 수(청크마다 한 번 더한다) — 포즈 단계의 나누는 방식을 고른다
                const SceneTimeClocks*        _pClocks{ nullptr };
                float32                       _deltaSeconds{ 0.0f }; ///< 세계 시계의 델타. 유닛마다 주인 시계의 몫을 곱한다
                uint64                        _frameIndex{ 0 };
                uint64                        _updateFrame{ 0 };

                void runRange( uint32 start, uint32 end ) const
                {
                    // 시계의 값은 걸음 동안 그대로이고 이웃 유닛은 거의 같은 시계다 — 시계가 바뀔 때만 묻는다(유닛마다 물으면 워커들이 시계 표 하나를 함께 두드린다).
                    optional<uint16> readClock;
                    bool             bSteppedOut = false;
                    uint64           extra       = 0;
                    float32          seconds     = 0.0f;
                    uint8            anyBits     = 0;
                    uint32           poseCount   = 0;
                    for ( uint32 index = start; index < end; ++index )
                    {
                        SkeletalMeshComponent* pSkeletalMesh = _ppSkeletalMesh[index];
                        const uint16           clock         = pSkeletalMesh->getOwner().getTimeClock();
                        if ( readClock.has_value() == false || *readClock != clock )
                        {
                            readClock   = clock;
                            bSteppedOut = _pClocks->isSteppedOut( clock );
                            extra       = _pClocks->getExtraStepCount( clock );
                            seconds     = _pClocks->computeStepDelta( clock, GameSeconds{ _deltaSeconds } ).count();
                        }
                        _pActive[index] = 0;
                        if ( bSteppedOut )
                            continue;
                        // 프레임 번호는 그 유닛의 시계가 든 걸음만 센다 — 끊기면 포즈 이력을 버리고, 갱신 주기의 차례가 걸음마다 같다.
                        const uint64 skipped = _pClocks->getExtraStepTotal() - extra;
                        if ( pSkeletalMesh->beginAnimationFrame( seconds, _frameIndex - skipped, _updateFrame + extra ) == false )
                            continue;
                        const bool  bCrowdInUse = pSkeletalMesh->shouldShareCrowdPose() || pSkeletalMesh->getCrowdMode() != AnimationCrowdMode::Own;
                        const uint8 timeBits    = pSkeletalMesh->isPrepareNeeded() ? kPrepareNeeded : runTimePhase( *pSkeletalMesh, poseCount );
                        _pActive[index]         = static_cast<uint8>( kActive | timeBits | ( bCrowdInUse ? kCrowdInUse : 0u ) );
                        anyBits                 = static_cast<uint8>( anyBits | _pActive[index] );
                    }
                    _pAnyBits->fetch_or( anyBits, std::memory_order_relaxed );
                    _pPoseNeededCount->fetch_add( poseCount, std::memory_order_relaxed );
                }
            };

            /** @brief 준비 훅을 마친 유닛에 시간 단계를 돌리는 잡입니다(나머지는 `BeginJob` 이 돌렸다). 시간 단계는 자기 유닛만 읽으므로 유닛 사이 순서가 없다. 워커는 포인터만 받습니다. */
            struct TimeJob
            {
                SkeletalMeshComponent* const* _ppSkeletalMesh{ nullptr };
                atomic<uint8>*                _pAnyBits{ nullptr };         ///< `BeginJob` 과 같은 칸이다
                atomic<uint32>*               _pPoseNeededCount{ nullptr }; ///< `BeginJob` 과 같은 칸이다

                void runRange( uint32 start, uint32 end ) const
                {
                    uint8  anyBits   = 0;
                    uint32 poseCount = 0;
                    for ( uint32 index = start; index < end; ++index )
                    {
                        anyBits = static_cast<uint8>( anyBits | runTimePhase( *_ppSkeletalMesh[index], poseCount ) );
                    }
                    _pAnyBits->fetch_or( anyBits, std::memory_order_relaxed );
                    _pPoseNeededCount->fetch_add( poseCount, std::memory_order_relaxed );
                }
            };

            /**
             * @brief 포즈를 만들 유닛이 이 수 이상이면 포즈 단계를 재지 않고 바로 나눈다. 가장 가벼운 유닛(~5 us)이라도 이만큼이면 직렬이 병렬 for 의 손익분기(16 us)를 넘어 재 봐도 답이 같다.
             *        유닛 하나가 8~60 us 라 첫 성분을 혼자 돌며 재는 동안(`ParallelSchedule::byCost`) 워커가 그만큼 논다.
             */
            static constexpr uint32 kDirectSplitPoseCount = 4;

            /**
             * @brief LOD 판정(보이는지 · 화면 크기 · 본 LOD 단계)을 클라이언트마다 하는 잡입니다. 클라이언트의 읽기 함수만 부르고 자기 번호의 `_pState` 만 쓴다.
             *        예산(전체 합)과 적용(훅)은 게임 스레드가 이어서 한다. 워커는 포인터만 받습니다.
             */
            struct LODEvaluateJob
            {
                IAnimationLODClient* const*                       _ppClient{ nullptr };
                const LODViewSet*                                 _pViews{ nullptr };
                const LODViewSet*                                 _pGameViews{ nullptr }; ///< 호스트가 정하는 뷰를 뺀 것 — 판정 유닛이 본다
                const AnimationLODSettings*                       _pSettings{ nullptr };
                AnimationLODState*                                _pState{ nullptr };
                float3                                            _shadowSweep{}; ///< 그림자를 드리우는 방향광이 가는 벡터(길이 = 그림자 거리). 0 이면 방향광 그림자가 없다
                uint32                                            _shadowLightCount{ 0 };
                const AnimationSubsystem::LODBudget::ShadowLight* _pShadowLight{ nullptr };   ///< 그림자 점광 · 스포트
                bool                                              _bAnySignificance{ false }; ///< 씬에 중요도 컴포넌트가 있다. 없으면 유닛마다 컴포넌트 목록을 훑지 않는다

                /** @brief 화면 밖 유닛의 그림자가 어느 빛으로든 화면에 닿으면 그 유닛의 화면 크기, 아니면 0 입니다. @p bGameViewsOnly 면 판정 유닛이 보는 뷰(`_pGameViews`)만 봅니다. */
                float32 computeShadowScreenSize( const float3& center, float32 radius, bool bGameViewsOnly ) const
                {
                    const LODViewSet& views      = bGameViewsOnly ? *_pGameViews : *_pViews;
                    float32           screenSize = 0.0f;
                    if ( _shadowSweep.getLengthSquared() > 0.0f )
                        screenSize = views.computeShadowScreenSize( center, radius, center + _shadowSweep, radius );
                    for ( uint32 lightIndex = 0; lightIndex < _shadowLightCount && screenSize <= 0.0f; ++lightIndex )
                    {
                        const AnimationSubsystem::LODBudget::ShadowLight& light = _pShadowLight[lightIndex];
                        if ( bGameViewsOnly && light._bInGameView == false )
                            continue;
                        const float3  toCaster = center - light._position;
                        const float32 distance = toCaster.getLength();
                        if ( distance >= light._radius + radius )
                            continue;
                        if ( distance <= radius )
                        {
                            // 빛이 유닛 안이면 빛이 닿는 어디든 그림자가 진다
                            screenSize = views.computeShadowScreenSize( center, radius, light._position, light._radius );
                            continue;
                        }
                        const float32 offAxis = MathUtil::acos( toCaster.dot( light._direction ) / distance );
                        if ( offAxis > light._coneHalfAngle + MathUtil::asin( radius / distance ) )
                            continue;
                        // 그림자는 빛 반대쪽으로 빛의 반지름까지 뻗고, 거리에 비례해 넓어진다
                        const float3 shadowEnd = light._position + toCaster * ( light._radius / distance );
                        screenSize             = views.computeShadowScreenSize( center, radius, shadowEnd, radius * light._radius / distance );
                    }
                    return screenSize;
                }

                void runRange( uint32 start, uint32 end ) const
                {
                    for ( uint32 clientIndex = start; clientIndex < end; ++clientIndex )
                    {
                        const IAnimationLODClient* pClient = _ppClient[clientIndex];
                        float3                     center{};
                        float32                    radius     = 0.0f;
                        float32                    screenSize = 1.0f;
                        bool                       bVisible   = true;
                        // 숨긴 유닛(1인칭에서 숨긴 몸)은 뷰에 들어도 화면 밖과 같다 — 그려지지 않는 포즈를 만들지 않는다.
                        if ( pClient->isRendered() == false )
                        {
                            screenSize = 0.0f;
                            bVisible   = false;
                        }
                        else if ( pClient->tryGetAnimationLODBounds( center, radius ) )
                        {
                            // 판정 유닛은 게임 걸음이 정하는 뷰만 본다 — CCTV 가 그리는 프레임(실제 시간)에 주기가 따라가면 히트박스가 실행마다 갈린다.
                            const bool bGameViewsOnly = pClient->shouldUpdateBonesWhenNotRendered();
                            screenSize                = ( bGameViewsOnly ? *_pGameViews : *_pViews ).computeScreenSize( center, radius );
                            // 화면 밖이어도 그림자가 화면에 드리우면 보이는 것이다 — 아니면 `AlwaysTickPose` 유닛의 그림자가 멈춘 포즈로 남는다.
                            if ( screenSize <= 0.0f && pClient->isShadowCaster() )
                                screenSize = computeShadowScreenSize( center, radius, bGameViewsOnly );
                            bVisible = screenSize > 0.0f;
                        }
                        AnimationLODState& state = _pState[clientIndex];
                        state                    = AnimationLODState::makeState( *_pSettings, screenSize, bVisible, pClient->findBoneLOD() );
                        // 중요도 단계(게임 입력으로 정한다)가 더 긴 주기를 고르면 따른다. 건너뛴 프레임은 보간한다. 등급 · 노드 LOD 는 화면 크기의 것 그대로다.
                        const bool   bAsksSignificance  = _bAnySignificance && state._bVisible == SW_TRUE;
                        const uint32 significancePeriod = bAsksSignificance ? pClient->getSignificanceFramePeriod() : 1u;
                        if ( significancePeriod > state._updateRateDivisor )
                        {
                            state._updateRateDivisor = significancePeriod;
                            state._bInterpolate      = SW_TRUE;
                        }
                        // 메시가 LOD 를 가지면 본 LOD 는 그 메시 단계를 따른다(화면 크기 임계값의 정본이 메시 단계 하나 — 본은 안 보이는 단계에서 먼저 빠지지 않는다).
                        // 단계 n(1 부터)은 마스크 n - 1 이다 — 메시 LOD n 이 단계 n 이다(예전 `min( n, 단계 수 - 1 )` 은 마지막 본 단계에 닿지 못했다).
                        const optional<uint32> meshLODIndex  = pClient->findMeshLODIndex();
                        const uint32           boneMaskCount = pClient->getBoneLODMaskCount();
                        const bool             bHasMaskLevel = boneMaskCount > 0 && meshLODIndex.has_value();
                        if ( state._bVisible == SW_TRUE && bHasMaskLevel )
                            state._boneLODLevel = static_cast<uint8>( MathUtil::min( *meshLODIndex, boneMaskCount ) );
                    }
                }
            };

            /** @brief 예산까지 정한 LOD 상태를 클라이언트마다 넘기는 잡입니다. 읽는 것은 상태 배열이고 쓰는 것은 클라이언트 자신의 상태뿐이다(`IAnimationLODClient::applyAnimationLOD` 의 약속). */
            struct LODApplyJob
            {
                IAnimationLODClient* const* _ppClient{ nullptr };
                const AnimationLODState*    _pState{ nullptr };

                void runRange( uint32 start, uint32 end ) const
                {
                    for ( uint32 clientIndex = start; clientIndex < end; ++clientIndex )
                    {
                        _ppClient[clientIndex]->applyAnimationLOD( _pState[clientIndex] );
                    }
                }
            };

            /** @brief 일하는 유닛마다 군중 가입 판정이 쓸 값을 제 칸에 읽어 두는 잡입니다. 읽는 것은 그 유닛과 그 애니메이터 · 주인의 시계이고 공유 쓰기는 없다(묶음을 옮기는 유닛만 클립 소유권의 참조 수를 원자로 올린다). */
            struct CrowdReadJob
            {
                SkeletalMeshComponent* const* _ppSkeletalMesh{ nullptr };

                void operator()( uint32 index, AnimationCrowdShareInput& outInput ) const { outInput = _ppSkeletalMesh[index]->readCrowdShareInput(); }
            };

            /**
             * @brief 성분 구간에 포즈 단계 넷을 돌리는 잡입니다. 성분 하나가 항목 하나이고, 성분 안은 유닛 먼저입니다(위 유닛이 네 단계를 모두 마친 뒤 아래 유닛이 시작 —
             *        `AnimationSubsystem::DependencyEdge`). 서로 다른 성분은 의존이 없어 병렬로 돌아도 같은 유닛을 만지지 않는다. 워커는 포인터만 받습니다.
             * @details 단계별 시간은 청크마다 지역 배열에 모아 끝에 한 번 프로파일 카운터로 더한다(유닛마다 공유 칸을 두드리지 않는다). 재지 않으면 시계를 읽지 않는다.
             */
            struct PoseJob
            {
                const AnimationSubsystem::ComponentPartition* _pComponent{ nullptr };
                const uint32*                                 _pCounterSlot{ nullptr }; ///< `kArrPosePhase` 와 같은 순서의 프로파일 카운터 칸이다(`_bTiming` 일 때만 쓴다)
                bool                                          _bTiming{ false };
                atomic<uint32>*                               _pPoseMeshCount{ nullptr }; ///< 포즈를 만든 유닛 수(청크마다 한 번 더한다)
                atomic<uint32>*                               _pPoseBoneCount{ nullptr }; ///< 그 유닛들이 푼 본 수
                const AnimationCrowdShareInput*               _pCrowdInput{ nullptr };    ///< 일하는 유닛 칸마다의 군중 입력이다. 군중을 정하지 않은 프레임은 nullptr 이다
                uint8*                                        _pFinishNeeded{ nullptr };  ///< 일하는 유닛 칸마다 마무리할 일이 있는지(제 칸만 쓴다 — 게임 스레드의 마무리 순회가 읽는다)

                /** @brief 유닛 하나의 포즈 단계 넷을 차례로 돌립니다. 재는 중이면 단계마다 걸린 시간을 @p inoutPhaseTime 에 더합니다(경계의 시계 한 번이 앞 단계의 끝이자 뒤 단계의 시작이다). */
                void runPhases( SkeletalMeshComponent& skeletalMesh, int64 ( &inoutPhaseTime )[kPosePhaseCount] ) const
                {
                    MonotonicNanoseconds phaseStart = _bTiming ? MonotonicClock::now() : MonotonicNanoseconds{};
                    for ( uint32 phaseIndex = 0; phaseIndex < kPosePhaseCount; ++phaseIndex )
                    {
                        skeletalMesh.runAnimationPhase( kArrPosePhase[phaseIndex] );
                        if ( _bTiming == false )
                            continue;
                        const MonotonicNanoseconds phaseEnd = MonotonicClock::now();
                        inoutPhaseTime[phaseIndex] += ( phaseEnd - phaseStart ).toNanoseconds();
                        phaseStart = phaseEnd;
                    }
                }

                void runRange( uint32 start, uint32 end ) const
                {
                    int64  arrPhaseTime[kPosePhaseCount]{};
                    uint32 poseMeshCount = 0;
                    uint32 poseBoneCount = 0;
                    for ( uint32 componentIndex = start; componentIndex < end; ++componentIndex )
                    {
                        const uint32 skeletalMeshEnd = _pComponent->getComponentEnd( componentIndex );
                        for ( uint32 skeletalMeshSlot = _pComponent->getComponentStart( componentIndex ); skeletalMeshSlot < skeletalMeshEnd; ++skeletalMeshSlot )
                        {
                            SkeletalMeshComponent* pSkeletalMesh = _pComponent->getSkeletalMeshes()[skeletalMeshSlot];
                            // 군중에 그대로 남은 유닛은 `updateCrowd` 가 건드리지 않고 넘긴다 — 어차피 유닛을 여는 여기서 포즈를 거둔다.
                            if ( _pCrowdInput != nullptr && _pCrowdInput[skeletalMeshSlot]._bKept == SW_TRUE )
                                pSkeletalMesh->skipOwnPoseThisFrame();
                            const bool bPoseNeeded = pSkeletalMesh->isPoseNeededThisFrame();
                            if ( bPoseNeeded )
                            {
                                ++poseMeshCount;
                                poseBoneCount += pSkeletalMesh->getEvaluatedBoneCount();
                            }
                            // 포즈도 보간도 없는 유닛(화면 밖 · 군중 묶음 · 주기가 아닌 프레임)은 네 단계가 모두 빈손이다. 시계도 읽지 않는다.
                            if ( bPoseNeeded || pSkeletalMesh->isPoseInterpolatedThisFrame() )
                                runPhases( *pSkeletalMesh, arrPhaseTime );
                            pSkeletalMesh->captureAnimationResult();
                            _pFinishNeeded[skeletalMeshSlot] = pSkeletalMesh->isFinishNeeded() ? SW_TRUE : SW_FALSE;
                        }
                    }
                    _pPoseMeshCount->fetch_add( poseMeshCount, std::memory_order_relaxed );
                    _pPoseBoneCount->fetch_add( poseBoneCount, std::memory_order_relaxed );
                    if ( _bTiming )
                    {
                        for ( uint32 phaseIndex = 0; phaseIndex < kPosePhaseCount; ++phaseIndex )
                        {
                            FrameProfilerSubsystem::addEngineCount( _pCounterSlot[phaseIndex], static_cast<uint64>( arrPhaseTime[phaseIndex] ) );
                        }
                    }
                }
            };

            /** @brief @p componentIndex 성분에서 가장 앞선 유닛의 등록 번호입니다. 성분 사이 순서의 기준이고, 성분의 유닛은 모두 등록돼 있어야 합니다. */
            static uint64 computeFirstSerial( const AnimationSubsystem::ComponentPartition& partition, uint32 componentIndex, const AnimationSubsystem::MeshList& skeletalMeshList )
            {
                uint64 firstSerial = std::numeric_limits<uint64>::max();
                for ( uint32 slot = partition.getComponentStart( componentIndex ); slot < partition.getComponentEnd( componentIndex ); ++slot )
                {
                    firstSerial = MathUtil::min( firstSerial, *skeletalMeshList.findSerial( partition.getSkeletalMeshes()[slot] ) );
                }
                return firstSerial;
            }

            /** @brief 유닛을 키에서 짝짓는 열쇠(주인 오브젝트 id, 주인의 컴포넌트 목록 안 차례)입니다. 스냅숏 복원은 컴포넌트를 같은 차례로 다시 세운다. */
            static uint64 getComponentOrderIndex( const SkeletalMeshComponent& skeletalMesh )
            {
                const ComponentList& listComponent = skeletalMesh.getOwner().getComponents();
                return VectorUtil::findIndex<uint64>( listComponent, static_cast<const Component*>( &skeletalMesh ) ).value_or( listComponent.size() );
            }
        };

        /** @brief 리플레이 키의 애니메이션 몫입니다(`AnimationSubsystem::writeSimulationState`). 유닛은 (주인 id, 컴포넌트 차례) 차례입니다. */
        struct AnimationSimulationState
        {
            struct Unit
            {
                uint64 _objectID{ 0 };
                uint64 _componentIndex{ 0 };
                uint32 _phase{ 0 };
            };
            uint64       _frameIndex{ 0 };
            uint64       _updateFrame{ 0 };
            uint32       _nextUpdatePhase{ 0 };
            vector<Unit> _listUnit;

            SW_DECLARE_STATE_IO();
        };

        void AnimationSimulationState::serializeState( StateIO& io )
        {
            io.value( _frameIndex );
            io.value( _updateFrame );
            io.value( _nextUpdatePhase );
            io.list( _listUnit, []( StateIO& entryIO, Unit& unit )
            {
                entryIO.value( unit._objectID );
                entryIO.value( unit._componentIndex );
                entryIO.value( unit._phase );
            } );
            io.end();
        }
    } // namespace

    /**
     * @brief `-gv_animationLODGrade=2` — 모든 유닛의 LOD 등급을 이 값으로 두고 노드를 페이드 없이 바로 바꿉니다(그래프 · 리그 노드의 `max_lod`). -1 이면 판정한 등급입니다.
     * @details 품질 설정이라 배포본에도 있다 — 언리얼 `r.SkeletalMeshLODBias` · `r.ForceLOD`(스케일러빌리티 콘솔 변수)와 같은 자리다. 시나리오(rig_lod · anim_graph_lod)가 등급마다의 모양을 본다.
     */
    SW_GLOBAL_VARIABLE_RANGE( int32, gv_animationLODGrade, kAutoLODGrade, "Force every skeletalMesh's animation LOD grade (graph layers, blend branches and rig nodes compare it with max_lod; -1 = judged grade)",
                              kAutoLODGrade, static_cast<int32>( std::numeric_limits<uint8>::max() ) );

    SW_SCENE_SUBSYSTEM( AnimationSubsystem, Animation, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{ SceneDataType::AnimatorState, SceneDataType::Transform }, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure } ) )

    void AnimationSubsystem::ComponentPartition::Builder::build( ComponentPartition& outPartition, const vector<SkeletalMeshComponent*>& listSkeletalMesh, const vector<DependencyEdge>& listEdge )
    {
        const uint32 skeletalMeshCount = static_cast<uint32>( listSkeletalMesh.size() );
        outPartition.clear();
        groupEdgesByUpstream( skeletalMeshCount, listEdge );
        // 모든 유닛이 자기 위 유닛보다 뒤에 오는 순서(`_listOrder`)를 만든 뒤 성분으로 묶는다.
        sortMeshesTopologically( skeletalMeshCount );
        const bool bCycle = _listOrder.size() != skeletalMeshCount;
        if ( bCycle )
            appendCyclicMeshes( listSkeletalMesh );
        const uint32 componentCount = groupMeshesIntoComponents( skeletalMeshCount, listEdge );
        placeMeshesInComponents( outPartition, listSkeletalMesh, listEdge, componentCount, bCycle );
    }

    void AnimationSubsystem::ComponentPartition::Builder::groupEdgesByUpstream( uint32 skeletalMeshCount, const vector<DependencyEdge>& listEdge )
    {
        // 위 유닛별 구간(CSR)이라 유닛마다 벡터를 할당하지 않는다. 구간 안의 순서는 간선을 모은 순서(아래 유닛 번호 순, 같은 유닛 안은 의존 등록 순)다.
        _listPendingCount.assign( skeletalMeshCount, 0 );
        _listDependentStart.assign( skeletalMeshCount + 1, 0 );
        for ( const DependencyEdge& edge : listEdge )
        {
            ++_listPendingCount[edge._dependent];
            ++_listDependentStart[edge._upstream + 1];
        }
        for ( size_t skeletalMeshIndex = 0; skeletalMeshIndex < skeletalMeshCount; ++skeletalMeshIndex )
        {
            _listDependentStart[skeletalMeshIndex + 1] += _listDependentStart[skeletalMeshIndex];
        }
        _listDependent.resize( listEdge.size() );
        _listDependentCursor.assign( _listDependentStart.begin(), _listDependentStart.end() - 1 );
        for ( const DependencyEdge& edge : listEdge )
        {
            _listDependent[_listDependentCursor[edge._upstream]++] = edge._dependent;
        }
    }

    void AnimationSubsystem::ComponentPartition::Builder::sortMeshesTopologically( uint32 skeletalMeshCount )
    {
        _listOrder.clear();
        // 순서 배열이 큐를 겸한다: 위 유닛이 없는 유닛을 등록 순서로 넣고, 앞에서부터 꺼내며 아래 유닛의 남은 위 유닛 수를 줄여 0 이 되면 뒤에 붙인다.
        for ( uint32 skeletalMeshIndex = 0; skeletalMeshIndex < skeletalMeshCount; ++skeletalMeshIndex )
        {
            if ( _listPendingCount[skeletalMeshIndex] == 0 )
                _listOrder.push_back( skeletalMeshIndex );
        }
        for ( size_t queueIndex = 0; queueIndex < _listOrder.size(); ++queueIndex )
        {
            const uint32 skeletalMeshIndex = _listOrder[queueIndex];
            for ( uint32 dependentSlot = _listDependentStart[skeletalMeshIndex]; dependentSlot < _listDependentStart[skeletalMeshIndex + 1]; ++dependentSlot )
            {
                const uint32 dependentIndex = _listDependent[dependentSlot];
                if ( --_listPendingCount[dependentIndex] == 0 )
                    _listOrder.push_back( dependentIndex );
            }
        }
    }

    void AnimationSubsystem::ComponentPartition::Builder::appendCyclicMeshes( const vector<SkeletalMeshComponent*>& listSkeletalMesh )
    {
        // 고리 — 데이터 오류다. 알리고, 고리의 유닛과 그 아래 유닛(위 유닛이 놓이지 않은 유닛)은 등록 순서로 순서 배열의 뒤에 붙인다.
        // 성분 안은 직렬로 돌므로 고리의 유닛이 서로의 포즈를 읽고 써도 데이터 레이스가 아니다(순서만 강제하지 않는다).
        const uint32 skeletalMeshCount = static_cast<uint32>( listSkeletalMesh.size() );
        for ( uint32 skeletalMeshIndex = 0; skeletalMeshIndex < skeletalMeshCount; ++skeletalMeshIndex )
        {
            if ( _listPendingCount[skeletalMeshIndex] > 0 )
            {
                _listOrder.push_back( skeletalMeshIndex );
                SW_LOG_ERROR_ID( "AnimationSubsystem.AnimationDependencyCycleIncludes", "Animation dependency cycle includes skeletalMesh on '%#'",
                                 listSkeletalMesh[skeletalMeshIndex]->getOwnerName().c_str() );
            }
        }
    }

    uint32 AnimationSubsystem::ComponentPartition::Builder::groupMeshesIntoComponents( uint32 skeletalMeshCount, const vector<DependencyEdge>& listEdge )
    {
        // 간선으로 이어진 유닛을 한 성분으로 묶는다(union-find). 대표는 성분에서 가장 작은 번호이므로 성분 번호는 "등록 순서가 가장 앞선 유닛" 순으로 매겨진다.
        _componentSets.reset( skeletalMeshCount );
        for ( const DependencyEdge& edge : listEdge )
        {
            _componentSets.unite( edge._upstream, edge._dependent );
        }
        _listComponentOf.resize( skeletalMeshCount );
        uint32 componentCount = 0;
        for ( uint32 skeletalMeshIndex = 0; skeletalMeshIndex < skeletalMeshCount; ++skeletalMeshIndex )
        {
            const uint32 root = _componentSets.findRoot( skeletalMeshIndex );
            // 대표는 성분에서 가장 작은 번호라 자기 번호보다 앞서므로 성분 번호는 이미 정해져 있다.
            _listComponentOf[skeletalMeshIndex] = ( root == skeletalMeshIndex ) ? componentCount++ : _listComponentOf[root];
        }
        return componentCount;
    }

    void AnimationSubsystem::ComponentPartition::Builder::placeMeshesInComponents( ComponentPartition& outPartition, const vector<SkeletalMeshComponent*>& listSkeletalMesh, [[maybe_unused]] const vector<DependencyEdge>& listEdge, uint32 componentCount, [[maybe_unused]] bool bCycle )
    {
        const uint32 skeletalMeshCount = static_cast<uint32>( listSkeletalMesh.size() );
        // 성분별 구간(CSR)을 센다.
        vector<uint32>& listStart = outPartition._listStart;
        listStart.assign( componentCount + 1, 0 );
        for ( uint32 skeletalMeshIndex = 0; skeletalMeshIndex < skeletalMeshCount; ++skeletalMeshIndex )
        {
            ++listStart[_listComponentOf[skeletalMeshIndex] + 1];
        }
        for ( uint32 componentIndex = 0; componentIndex < componentCount; ++componentIndex )
        {
            outPartition._maxComponentSize = MathUtil::max( outPartition._maxComponentSize, listStart[componentIndex + 1] );
            listStart[componentIndex + 1] += listStart[componentIndex];
        }

        // 위상 순서로 훑으며 성분 구간에 차례로 놓는다 — 구간 안은 위 유닛이 먼저이고 고리의 남은 유닛은 등록 순서로 뒤에 온다.
        _listComponentCursor.assign( listStart.begin(), listStart.end() - 1 );
        outPartition._listSkeletalMesh.resize( skeletalMeshCount );
#if defined( SW_DO_CHECKS )
        vector<uint32> listSlotOfMesh( skeletalMeshCount ); // 유닛 번호 → 놓인 칸 번호(아래 단언에서만 쓴다)
#endif
        for ( const uint32 skeletalMeshIndex : _listOrder )
        {
            const uint32 slot = _listComponentCursor[_listComponentOf[skeletalMeshIndex]]++;

            outPartition._listSkeletalMesh[slot] = listSkeletalMesh[skeletalMeshIndex];
#if defined( SW_DO_CHECKS )
            listSlotOfMesh[skeletalMeshIndex] = slot;
#endif
        }
#if defined( SW_DO_CHECKS )
        // 간선의 뜻("위 유닛이 먼저")이 성분 안 순서에 지켜졌는지 본다. 고리가 있으면 그 유닛들은 순서를 강제하지 않는다.
        if ( bCycle == false )
        {
            for ( const DependencyEdge& edge : listEdge )
            {
                SW_ASSERT( listSlotOfMesh[edge._upstream] < listSlotOfMesh[edge._dependent] );
            }
        }
#endif
    }

    void AnimationSubsystem::ComponentPartition::assignSelected( const ComponentPartition& source, const vector<uint8>& listSelected )
    {
        SW_ASSERT( &source != this && listSelected.size() == source._listSkeletalMesh.size() );
        const uint32 sourceComponentCount = source.getComponentCount();
        if ( sourceComponentCount == 0 )
        {
            clear();
            return;
        }
        _maxComponentSize = 0;
        _listSkeletalMesh.resize( source._listSkeletalMesh.size() );
        _listStart.resize( source._listStart.size() );
        SkeletalMeshComponent* const* const ppSource       = source._listSkeletalMesh.data();
        const uint32* const                 pSourceStart   = source._listStart.data();
        const uint8* const                  pSelected      = listSelected.data();
        SkeletalMeshComponent** const       ppMesh         = _listSkeletalMesh.data();
        uint32* const                       pStart         = _listStart.data();
        uint32                              meshCount      = 0;
        uint32                              componentCount = 0;
        for ( uint32 componentIndex = 0; componentIndex < sourceComponentCount; ++componentIndex )
        {
            const uint32 componentStart = meshCount;
            for ( uint32 slot = pSourceStart[componentIndex]; slot < pSourceStart[componentIndex + 1]; ++slot )
            {
                // 늘 적고 고른 때만 나아간다 — 일하는 유닛과 쉬는 유닛이 섞여도 분기 예측이 빗나가지 않는다. 쓰는 칸은 읽는 칸을 앞지르지 않는다.
                ppMesh[meshCount] = ppSource[slot];
                meshCount += pSelected[slot] != 0 ? 1u : 0u;
            }
            if ( meshCount == componentStart )
                continue;
            pStart[componentCount++] = componentStart;
            _maxComponentSize        = MathUtil::max( _maxComponentSize, meshCount - componentStart );
        }
        pStart[componentCount] = meshCount;
        _listSkeletalMesh.resize( meshCount );
        _listStart.resize( componentCount > 0 ? componentCount + 1 : 0u ); // 성분이 없으면 비어 있다
    }

    void AnimationSubsystem::ComponentPartition::appendComponents( const ComponentPartition& source, uint32 firstComponent, uint32 endComponent )
    {
        SW_ASSERT( &source != this );
        if ( firstComponent == endComponent )
            return;
        const uint32 sourceStart = source.getComponentStart( firstComponent );
        const uint32 sourceEnd   = source.getComponentStart( endComponent );
        const uint32 meshCount   = getSkeletalMeshCount();
        _listSkeletalMesh.insert( _listSkeletalMesh.end(), source._listSkeletalMesh.begin() + sourceStart, source._listSkeletalMesh.begin() + sourceEnd );
        if ( _listStart.empty() )
            _listStart.push_back( 0 );
        for ( uint32 componentIndex = firstComponent; componentIndex < endComponent; ++componentIndex )
        {
            const uint32 componentEnd = source.getComponentEnd( componentIndex );
            _listStart.push_back( meshCount + ( componentEnd - sourceStart ) );
            _maxComponentSize = MathUtil::max( _maxComponentSize, componentEnd - source.getComponentStart( componentIndex ) );
        }
    }

    AnimationSubsystem::LODBudget::LODBudget()
        : _lodClientList{}
        , _listScratchState{}
        , _listScratchBudgetItem{}
        , _listScratchShadowLight{}
        , _scratchGameViews{}
        , _expectedEvaluationMicroseconds{ 0.0f }
        , _bApplied{ SW_FALSE }
    {
    }

    Subscription AnimationSubsystem::LODBudget::registerClient( IAnimationLODClient* pClient )
    {
        if ( pClient == nullptr || _lodClientList.add( pClient ) == false )
            return {}; // 이미 있으면 먼저 받은 구독이 쥔다
        return _clientSubscriptionTarget.makeSubscription( pClient );
    }

    void AnimationSubsystem::LODBudget::releaseClient( IAnimationLODClient* pClient )
    {
        (void)_lodClientList.remove( pClient ); // 구독 하나가 등록 하나라 늘 있다
    }

    void AnimationSubsystem::LODBudget::collectShadowLights( const GameObjectManager& manager, const LODViewSet& views )
    {
        _listScratchShadowLight.clear();
        const auto addLight = [this, &views]( const LightComponent& light, float32 radius, float32 coneHalfAngle )
        {
            if ( light.isActiveInHierarchy() == false || light.castsShadow() == false )
                return;
            const float3 position = light.getLightPosition();
            // 그림자는 빛이 닿는 구 안에만 진다 — 그 구가 어느 뷰에도 없는 빛은 보지 않는다
            if ( views.computeScreenSize( position, radius ) <= 0.0f )
                return;
            const bool bInGameView = _scratchGameViews.computeScreenSize( position, radius ) > 0.0f;
            _listScratchShadowLight.push_back( ShadowLight{ position, light.getLightDirection(), radius, coneHalfAngle, bInGameView } );
        };
        for ( const LightComponent* pLight : manager.getComponentRegistry().getAll<LightComponent>( shaderslot::kLightTypePoint ) )
        {
            if ( pLight != nullptr )
                addLight( *pLight, static_cast<const PointLightComponent*>( pLight )->getRadius(), MathUtil::kPi );
        }
        for ( const LightComponent* pLight : manager.getComponentRegistry().getAll<LightComponent>( shaderslot::kLightTypeSpot ) )
        {
            if ( pLight != nullptr )
            {
                const SpotLightComponent* pSpot = static_cast<const SpotLightComponent*>( pLight );
                addLight( *pSpot, pSpot->getRadius(), pSpot->getOuterConeAngle() );
            }
        }
    }

    void AnimationSubsystem::LODBudget::update( GameObjectManager& manager, const LODViewSet& views, bool bViewsSet )
    {
        if ( _lodClientList.getCount() == 0 )
            return;
        SW_PROFILE_SCOPE( "GT.Animation.lod" );
        // 뷰가 없거나(테스트 · 서버) 꺼져 있으면 판정하지 않는다 — 켜져 있다가 꺼진 첫 프레임에만 지난 판정을 되돌린다(가시성 훅을 직접 부르는 쪽을 덮지 않게).
        if ( gv_animationLod == 0 || bViewsSet == false )
        {
            if ( _bApplied == SW_TRUE )
            {
                const AnimationLODState fullState{};
                _lodClientList.forEach( [&fullState]( uint32, IAnimationLODClient* pClient )
                { pClient->applyAnimationLOD( fullState ); } );
            }
            _bApplied                       = SW_FALSE;
            _expectedEvaluationMicroseconds = 0.0f;
            return;
        }
        // 뷰를 받았지만 이번 프레임에 잴 뷰가 없으면(카메라를 지운 프레임 · 씬을 바꾸는 사이) 지난 등급을 그대로 둔다 — 화면 크기를 모르는 것이지 먼 것이 아니다.
        // 메시 LOD · 텍스처 스트리밍과 같은 판정이다(`LODViewSet::hasViewToMeasure`). 화면 크기 0 으로 판정하면 모든 유닛이 화면 밖 등급으로 갔다.
        if ( views.hasViewToMeasure() == false )
            return;
        const AnimationLODSettings& settings = AnimationLODSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() );
        _bApplied                            = SW_TRUE;

        // 판정은 워커가 월드 경계를 읽는다. 더티한 채로 두면 `getWorldMatrix` 가 부모 사슬의 캐시를 그 자리에서 쓰므로(병렬 틱 밖) 먼저 한 번에 푼다.
        if ( manager.hasDirtySceneTransforms() )
            manager.flushSceneTransforms();
        // 판정도 적용도 목록을 바꾸지 않으므로(`IAnimationLODClient` 의 약속) 접힌 목록을 한 번 잡아 쓴다.
        const vector<IAnimationLODClient*>& listLODClient = _lodClientList.getItems();
        const size_t                        clientCount   = listLODClient.size();
        _listScratchState.resize( clientCount );
        _scratchGameViews = views;
        VectorUtil::removeIf( _scratchGameViews._listView, []( const LODView& view )
        { return view._bHostDriven != SW_FALSE; } );
        AnimationSubsystemInternal::LODEvaluateJob job{};
        job._ppClient   = listLODClient.data();
        job._pViews     = &views;
        job._pGameViews = &_scratchGameViews;
        job._pSettings  = &settings;
        job._pState     = _listScratchState.data();
        // 중요도를 매기는 씬은 드물다. 유닛마다 "없다" 를 알아내는 값(컴포넌트 목록 훑기)을 프레임에 한 번으로 바꾼다.
        job._bAnySignificance = manager.getComponentRegistry().getAll<SignificanceComponent>().empty() == false;
        collectShadowLights( manager, views );
        job._pShadowLight                           = _listScratchShadowLight.data();
        job._shadowLightCount                       = static_cast<uint32>( _listScratchShadowLight.size() );
        const DirectionalLightComponent* const pSun = DirectionalLightComponent::findShadowCasting( &manager );
        if ( pSun != nullptr )
        {
            // 그림자가 화면에 닿는 거리는 카메라 그림자 거리(고정 볼륨이면 그 지름)를 넘지 않는다.
            const float32 reach = pSun->getShadowViewDistance() > 0.0f ? pSun->getShadowViewDistance() : 2.0f * pSun->getShadowExtent();
            job._shadowSweep    = pSun->getLightDirection() * reach;
        }
        EngineThreadAccess::parallelFor( static_cast<uint32>( clientCount ), ParallelSchedule::byCost(), SW_DELEGATE_METHOD( ParallelBlockDelegate, &AnimationSubsystemInternal::LODEvaluateJob::runRange, &job ) );
        // 예산은 직렬이다. 배분은 덜 중요한 것부터 전체 합이 예산에 들 때까지 늘려 앞 결정이 뒤를 정하고, 순번은 앞 칸에 보이는 것이 몇인지에 달렸다. 이어진 상태 배열만 읽는다(클라이언트를 건드리지 않는다).
        // 예산은 보이는 것만 센다 — 화면 밖은 포즈를 만들지 않거나(0), 판정 캐릭터(`AlwaysTickPoseAndRefreshBones`)라 예산에 밀리면 안 된다. 순번은 클라이언트 순서다.
        _listScratchBudgetItem.clear();
        for ( const AnimationLODState& state : _listScratchState )
        {
            if ( state._bVisible == SW_TRUE )
                _listScratchBudgetItem.push_back( AnimationBudgetItem{ state._significance, state._updateRateDivisor } );
        }

        // 단가는 표의 비용 모형이다 — 측정값을 넣으면 같은 입력이 기계 · 부하마다 다른 주기가 된다. 단가를 고칠 때는 프로파일러의
        // `GT.Animation.phasePose` 시간 ÷ `GT.Animation.poseSkeletalMeshes` 수와 견준다(런타임 칸으로 재지 않는다).
        _expectedEvaluationMicroseconds = AnimationLODState::allocateBudget( _listScratchBudgetItem.data(), static_cast<uint32>( _listScratchBudgetItem.size() ),
                                                                             settings._meshCostMicroseconds, settings._budget,
                                                                             settings._maxUpdateRateDivisor );
        size_t budgetIndex              = 0;
        // 예산을 칸마다 풀어 두는 단계다. 예산 순번은 여기서만 센다(아래 적용은 임의의 구간 순서로 돈다).
        for ( size_t clientIndex = 0; clientIndex < clientCount; ++clientIndex )
        {
            AnimationLODState& state = _listScratchState[clientIndex];
            if ( gv_animationForceVertexAnimation != 0 )
                state._bVertexAnimation = SW_TRUE;
            if ( state._bVisible == SW_TRUE )
                state.applyBudgetDivisor( _listScratchBudgetItem[budgetIndex++]._updateRateDivisor );
            // 고정한 등급은 페이드 없이 바로 그 등급의 끝 상태다 — 시간을 멈춘(gv_timeScale=0) 검증이 같은 시각의 두 장을 견줄 수 있게.
            if ( gv_animationLODGrade >= 0 )
            {
                state._lodGrade = static_cast<uint8>( static_cast<int32>( gv_animationLODGrade ) ); // uint8 범위는 정의가 지킨다
                state._nodeFade = Duration::zero();
            }
        }
        // 적용 단계 — 클라이언트마다 흩어진 객체에 상태 하나를 쓴다(캐시 미스가 비용의 거의 전부다). 유닛끼리 독립이라 워커가 나눠 쓴다.
        AnimationSubsystemInternal::LODApplyJob applyJob{};
        applyJob._ppClient = listLODClient.data();
        applyJob._pState   = std::as_const( _listScratchState ).data();
        EngineThreadAccess::parallelFor( static_cast<uint32>( clientCount ), ParallelSchedule::byCost(), SW_DELEGATE_METHOD( ParallelBlockDelegate, &AnimationSubsystemInternal::LODApplyJob::runRange, &applyJob ) );
    }

    void AnimationSubsystem::GroupSync::synchronize( const vector<SkeletalMeshComponent*>& listActive )
    {
        SW_PROFILE_SCOPE( "GT.Animation.syncGroups" );
        _listPlayer.clear();
        _listWeight.clear();
        _listGroup.clear();
        // 순서: 성분 순서(성분 안은 위 유닛이 먼저). 의존이 없는 장면에서는 등록 순서와 같다. 같은 그룹에서 가중치가 같은 플레이어는 이 순서의 앞이 리더가 된다.
        for ( SkeletalMeshComponent* pSkeletalMesh : listActive )
        {
            pSkeletalMesh->collectSyncPlayers( _listPlayer, _listWeight, _listGroup );
        }
        if ( _listPlayer.size() < 2 )
            return;

        // 그룹 이름 → 그룹 번호(처음 나온 순서)를 해시로 잡고, 번호별로 안정 정렬(계수 정렬)해 그룹마다 연속 구간으로 모은다 — 플레이어 P 개 · 그룹 G 개에 O(P) (옛 방식은 O(P·G)).
        // 그룹 안 순서는 등록 순서 그대로이고 그룹은 처음 나온 순서로 처리한다(옛 방식과 같다).
        const size_t playerCount = _listPlayer.size();
        _mapGroupIndex.clear();
        _listGroupOfPlayer.resize( playerCount );
        _listGroupStart.assign( 1, 0 );
        for ( size_t playerIndex = 0; playerIndex < playerCount; ++playerIndex )
        {
            const auto   inserted   = _mapGroupIndex.emplace( _listGroup[playerIndex], static_cast<uint32>( _listGroupStart.size() - 1 ) );
            const uint32 groupIndex = inserted.first->second;
            if ( inserted.second )
                _listGroupStart.push_back( 0 );
            _listGroupOfPlayer[playerIndex] = groupIndex;
            ++_listGroupStart[groupIndex + 1];
        }
        const size_t groupCount = _listGroupStart.size() - 1;
        for ( size_t groupIndex = 0; groupIndex < groupCount; ++groupIndex )
        {
            _listGroupStart[groupIndex + 1] += _listGroupStart[groupIndex];
        }
        _listSortedPlayer.resize( playerCount );
        _listSortedWeight.resize( playerCount );
        _listCursor.assign( _listGroupStart.begin(), _listGroupStart.end() - 1 );
        for ( size_t playerIndex = 0; playerIndex < playerCount; ++playerIndex )
        {
            const uint32 slot       = _listCursor[_listGroupOfPlayer[playerIndex]]++;
            _listSortedPlayer[slot] = _listPlayer[playerIndex];
            _listSortedWeight[slot] = _listWeight[playerIndex];
        }
        for ( size_t groupIndex = 0; groupIndex < groupCount; ++groupIndex )
        {
            const uint32 start = _listGroupStart[groupIndex];
            const uint32 count = _listGroupStart[groupIndex + 1] - start;
            if ( count > 1 )
                (void)AnimationPlayer::synchronize( _listSortedPlayer.data() + start, _listSortedWeight.data() + start, count );
        }
    }

    bool AnimationSubsystem::writeSimulationState( vector<uint8>& outBytes ) const
    {
        AnimationSimulationState state;
        state._frameIndex      = _frameIndex;
        state._updateFrame     = _updateFrame;
        state._nextUpdatePhase = _nextUpdatePhase;
        // 같은 상태면 같은 바이트여야 키끼리 견줄 수 있어 등록 차례 대신 (주인 id, 컴포넌트 차례) 차례로 적는다.
        vector<SkeletalMeshComponent*> listSkeletalMesh = _skeletalMeshList.getItems();
        VectorUtil::sort( listSkeletalMesh, []( const SkeletalMeshComponent* pLhs, const SkeletalMeshComponent* pRhs )
        {
            const uint64 lhsID = pLhs->getOwner().getObjectID();
            const uint64 rhsID = pRhs->getOwner().getObjectID();
            return lhsID != rhsID ? lhsID < rhsID : AnimationSubsystemInternal::getComponentOrderIndex( *pLhs ) < AnimationSubsystemInternal::getComponentOrderIndex( *pRhs );
        } );
        state._listUnit.reserve( listSkeletalMesh.size() );
        for ( const SkeletalMeshComponent* pSkeletalMesh : listSkeletalMesh )
        {
            state._listUnit.push_back( AnimationSimulationState::Unit{ pSkeletalMesh->getOwner().getObjectID(), AnimationSubsystemInternal::getComponentOrderIndex( *pSkeletalMesh ), pSkeletalMesh->getUpdatePhase() } );
        }
        return StateIO::writeBytes( state, outBytes );
    }

    bool AnimationSubsystem::restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
    {
        AnimationSimulationState state;
        Archive                  arch( bytes.data(), bytes.size() );
        if ( state.readState( arch ) == false )
        {
            SW_LOG_ERROR_ID( "AnimationSubsystem.SimulationStateUnread", "The animation state of the replay key could not be read - the animation is not restored" );
            return false;
        }
        // 지금 유닛을 (주인 id, 컴포넌트 차례)로 찾는다. 키의 주인 id 는 복원 표로 옮긴 뒤 짝짓는다.
        unordered_map<uint64, vector<SkeletalMeshComponent*>> mapOwnerUnit;
        for ( SkeletalMeshComponent* pSkeletalMesh : _skeletalMeshList.getItems() )
        {
            mapOwnerUnit[pSkeletalMesh->getOwner().getObjectID()].push_back( pSkeletalMesh );
        }
        struct RestoredPhase
        {
            SkeletalMeshComponent* _pSkeletalMesh;
            uint32                 _phase;
        };
        vector<RestoredPhase> listPhase; // 다 맞춘 뒤에 입힌다(없는 유닛이 하나라도 있으면 아무것도 바꾸지 않게)
        listPhase.reserve( state._listUnit.size() );
        for ( const AnimationSimulationState::Unit& unit : state._listUnit )
        {
            const uint64 componentIndex = unit._componentIndex;
            const auto   mappedIt       = context._mapObjectID.find( unit._objectID );
            if ( mappedIt == context._mapObjectID.end() )
                continue; // 스냅숏이 싣지 않는 오브젝트(일시 오브젝트)라 다시 서지 않았다
            SkeletalMeshComponent* pFound  = nullptr;
            const auto             ownerIt = mapOwnerUnit.find( mappedIt->second );
            if ( ownerIt != mapOwnerUnit.end() )
            {
                for ( SkeletalMeshComponent* pSkeletalMesh : ownerIt->second )
                {
                    if ( AnimationSubsystemInternal::getComponentOrderIndex( *pSkeletalMesh ) == componentIndex )
                        pFound = pSkeletalMesh;
                }
            }
            if ( pFound == nullptr )
            {
                SW_LOG_ERROR_ID( "AnimationSubsystem.SimulationStateUnitMissing", "The replay key carries a skeletal mesh at component %# of object %# but the restored object has none there - the animation is not restored", componentIndex, mappedIt->second );
                return false;
            }
            listPhase.push_back( RestoredPhase{ pFound, unit._phase } );
        }
        _frameIndex      = state._frameIndex;
        _updateFrame     = state._updateFrame;
        _nextUpdatePhase = state._nextUpdatePhase;
        for ( const RestoredPhase& entry : listPhase )
        {
            entry._pSkeletalMesh->restoreUpdatePhase( entry._phase );
        }
        return true;
    }

    AnimationSubsystem::AnimationSubsystem( GameObjectManager& manager )
        : _skeletalMeshList{}
        , _uniqueChangedMesh{}
        , _uniqueUnresolvedMesh{}
        , _mapFirstSerial{}
        , _componentAll{}
        , _componentActive{}
        , _componentScratchKept{}
        , _componentScratchRebuilt{}
        , _listScratchMesh{}
        , _listScratchIndex{}
        , _listScratchSerial{}
        , _listScratchActive{}
        , _listScratchPrepared{}
        , _listScratchFinish{}
        , _listScratchCrowdInput{}
        , _pBoneLODMaskCache{ make_unique<SkeletonBoneLODMaskCache>() }
        , _componentBuilder{}
        , _listScratchEdge{}
        , _groupSync{}
        , _lodBudget{}
        , _lodViews{}
        , _crowd{}
        , _listAnimationListener{}
        , _pManager{ &manager }
        , _frameIndex{ 0 }
        , _updateFrame{ 0 }
        , _nextUpdatePhase{ 0 }
        , _deltaSeconds{ 0.0f }
        , _activeMeshCount{ 0 }
        , _poseEvaluatedMeshCount{ 0 }
        , _poseEvaluatedBoneCount{ 0 }
        , _arrCrowdModeCount{}
        , _poseNeededMeshCount{ 0 }
        , _bLODViewsSet{ SW_FALSE }
        , _bCrowdInUse{ SW_FALSE }
        , _bSyncPlayerInUse{ SW_FALSE }
    {
        AnimationFrameListenerRegistry::createAll( _listAnimationListener );
    }

    AnimationSubsystem::~AnimationSubsystem() = default;

    void AnimationSubsystem::updateCrowd()
    {
        for ( uint32& count : _arrCrowdModeCount )
        {
            count = 0;
        }
        // 군중을 쓰는 유닛이 있는지는 `collectActiveMeshes` 의 워커가 함께 본다.
        if ( _bCrowdInUse == SW_FALSE && _crowd.getBuckets().empty() )
        {
            _listScratchCrowdInput.clear(); // 포즈 단계가 지난 프레임의 답을 읽지 않게 한다
            return;
        }
        // 성분 순서(성분 안은 위 유닛이 먼저)로 돈다 — 리더를 따르는 부품은 리더가 먼저 묶음에 가입해 있어야 같은 묶음에 든다(`joinLeaderCrowdBucket`).
        const vector<SkeletalMeshComponent*>& listActive = _componentActive.getSkeletalMeshes();
        SW_PROFILE_SCOPE( "GT.Animation.crowd" );
        _crowd.setSettings( AnimationCrowdSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() ) );
        // 유닛마다 독립인 읽기(배속 · 나눌 포즈 · 클립 소유권)는 워커가 먼저 칸에 담는다.
        _listScratchCrowdInput.resize( listActive.size() );
        const AnimationSubsystemInternal::CrowdReadJob readJob{ listActive.data() };
        EngineThreadAccess::parallelFor( span<AnimationCrowdShareInput>( _listScratchCrowdInput ), ParallelSchedule::byCost(), readJob );
        // 묶음 · 사본 · VAT 를 정한다. 묶음 표와 참조 수를 고치고 메시를 갈아 끼우며(게임 스레드) 처음 온 유닛이 묶음을 만드므로 직렬이다. 나눈 유닛은 이번 프레임 포즈 단계를 돌지 않는다.
        // 군중의 대부분인 그대로 남는 유닛은 입력만 읽어 세고 유닛을 열지 않는다. 메시를 가는 유닛이 나오면 그 알림이 뒤 유닛을 바꿨을 수 있어, 그 뒤로는 유닛마다 다시 본다.
        bool bMeshChanged = false;
        for ( size_t slot = 0; slot < listActive.size(); ++slot )
        {
            AnimationCrowdShareInput& input = _listScratchCrowdInput[slot];
            if ( input._bInCrowd == SW_FALSE )
            {
                ++_arrCrowdModeCount[static_cast<uint32>( AnimationCrowdMode::Own )];
                continue;
            }
            if ( input._bKept == SW_TRUE && bMeshChanged == false )
            {
                if ( input._pKeptBucket != nullptr )
                    input._pKeptBucket->recordMember( input._bVisible == SW_TRUE );
                ++_arrCrowdModeCount[static_cast<uint32>( input._pKeptBucket != nullptr ? AnimationCrowdMode::Shared : AnimationCrowdMode::VertexAnimation )];
                continue;
            }
            const Mesh* const pMeshBefore = listActive[slot]->getRawMesh();
            listActive[slot]->updateCrowdMembership( _crowd, input );
            bMeshChanged = bMeshChanged || listActive[slot]->getRawMesh() != pMeshBefore;
            ++_arrCrowdModeCount[static_cast<uint32>( listActive[slot]->getCrowdMode() )];
            input = AnimationCrowdShareInput{}; // 클립의 소유권을 게임 스레드에서 놓는다 — 남기면 쓰지 않는 클립이 다음 프레임까지 살고 워커가 마지막 참조를 놓는다
        }
        _crowd.evaluateBuckets();
        SW_PROFILE_COUNT( "GT.Animation.crowdSharedMeshes", getCrowdModeCount( AnimationCrowdMode::Shared ) );
        SW_PROFILE_COUNT( "GT.Animation.crowdSoloMeshes", getCrowdModeCount( AnimationCrowdMode::Solo ) );
        SW_PROFILE_COUNT( "GT.Animation.crowdVertexAnimationMeshes", getCrowdModeCount( AnimationCrowdMode::VertexAnimation ) );
        SW_PROFILE_COUNT( "GT.Animation.crowdBucketCount", static_cast<uint32>( _crowd.getBuckets().size() ) );
        SW_PROFILE_COUNT( "GT.Animation.crowdEvaluatedBuckets", _crowd.getEvaluatedBucketCount() );
    }

    void AnimationSubsystem::setLODViews( const vector<LODView>& listView )
    {
        _lodViews._listView = listView;
        _bLODViewsSet       = SW_TRUE;
    }

    void AnimationSubsystem::setPendingLODView( const LODView& view )
    {
        _lodViews._pendingView = view;
    }

    void AnimationSubsystem::clearPendingLODView()
    {
        _lodViews._pendingView.reset();
    }

    void AnimationSubsystem::registerMesh( SkeletalMeshComponent* pSkeletalMesh )
    {
        if ( pSkeletalMesh == nullptr || _skeletalMeshList.add( pSkeletalMesh ) == false )
            return;
        _uniqueChangedMesh.insert( pSkeletalMesh );
    }

    void AnimationSubsystem::unregisterMesh( SkeletalMeshComponent* pSkeletalMesh )
    {
        if ( pSkeletalMesh == nullptr || _skeletalMeshList.remove( pSkeletalMesh ) == false )
            return;
        // 성분에는 주소가 남는다. 다음 `rebuildComponents` 가 그 성분을 다시 지을 때까지 역참조하지 않는다.
        _uniqueChangedMesh.insert( pSkeletalMesh );
        (void)_uniqueUnresolvedMesh.erase( pSkeletalMesh );
    }

    void AnimationSubsystem::rebuildComponents()
    {
        if ( _uniqueChangedMesh.empty() )
            return;
        SW_PROFILE_SCOPE( "GT.Animation.rebuild" );
        splitComponents();
        collectDependencyEdges();
        _componentBuilder.build( _componentScratchRebuilt, _listScratchMesh, _listScratchEdge );
        mergeComponents();
        _uniqueChangedMesh.clear();
    }

    void AnimationSubsystem::splitComponents()
    {
        const vector<SkeletalMeshComponent*>& listSkeletalMesh = _skeletalMeshList.getItems();
        // 못 찾던 위 유닛이 이번에 들어왔을 수 있다
        for ( const SkeletalMeshComponent* pUnresolved : _uniqueUnresolvedMesh )
        {
            _uniqueChangedMesh.insert( pUnresolved );
        }
        // 바뀐 유닛이 읽는 위 유닛의 성분은 그 유닛의 성분과 합쳐진다. 집합을 돌면서 넣지 않게 먼저 모은다.
        _listScratchMesh.clear();
        for ( const SkeletalMeshComponent* pChanged : _uniqueChangedMesh )
        {
            const optional<uint32> found = _skeletalMeshList.findIndex( pChanged );
            if ( found.has_value() == false )
                continue; // 해제됐다
            for ( const TComponentHandle<SkeletalMeshComponent> handle : listSkeletalMesh[*found]->getAnimationDependencies() )
            {
                _listScratchMesh.push_back( _pManager->resolveComponent( handle ) );
            }
        }
        for ( const SkeletalMeshComponent* pUpstream : _listScratchMesh )
        {
            _uniqueChangedMesh.insert( pUpstream );
        }

        // 바뀐 유닛이 든 성분만 표로 찾는다. 해제한 유닛도 지난번에 지은 성분의 번호가 표에 남아 있고, 같은 주소에 새 유닛이 들어왔어도 옛 성분을 가리킨다.
        _listScratchSerial.clear();
        for ( const SkeletalMeshComponent* pChanged : _uniqueChangedMesh )
        {
            const auto it = _mapFirstSerial.find( pChanged );
            if ( it != _mapFirstSerial.end() )
                _listScratchSerial.push_back( it->second );
        }
        VectorUtil::sortUnique( _listScratchSerial );
        // 그 사이의 성분은 구간째 옮기고, 찾은 성분의 남은 유닛은 다시 짓는다.
        _componentScratchKept.clear();
        _listScratchIndex.clear();
        uint32 keptStart = 0;
        for ( const uint64 firstSerial : _listScratchSerial )
        {
            const uint32 componentIndex = findFirstComponentFrom( _componentAll, firstSerial );
            SW_ASSERT( keptStart <= componentIndex && componentIndex < _componentAll.getComponentCount() );
            _componentScratchKept.appendComponents( _componentAll, keptStart, componentIndex );
            keptStart = componentIndex + 1;
            for ( uint32 slot = _componentAll.getComponentStart( componentIndex ); slot < _componentAll.getComponentEnd( componentIndex ); ++slot )
            {
                const optional<uint32> found = _skeletalMeshList.findIndex( _componentAll.getSkeletalMeshes()[slot] );
                if ( found.has_value() )
                    _listScratchIndex.push_back( *found );
            }
        }
        _componentScratchKept.appendComponents( _componentAll, keptStart, _componentAll.getComponentCount() );
        // 새로 등록한 유닛은 아직 어느 성분에도 없다. 해제한 유닛은 위에서 성분을 다 찾은 뒤라 표에서 지운다.
        for ( const SkeletalMeshComponent* pChanged : _uniqueChangedMesh )
        {
            const optional<uint32> found = _skeletalMeshList.findIndex( pChanged );
            if ( found.has_value() )
                _listScratchIndex.push_back( *found );
            else
                (void)_mapFirstSerial.erase( pChanged );
        }
        VectorUtil::sortUnique( _listScratchIndex );
        _listScratchMesh.clear();
        for ( const uint32 skeletalMeshIndex : _listScratchIndex )
        {
            _listScratchMesh.push_back( listSkeletalMesh[skeletalMeshIndex] );
        }
    }

    void AnimationSubsystem::collectDependencyEdges()
    {
        const size_t skeletalMeshCount = _listScratchMesh.size();
        _listScratchEdge.clear();
        for ( SkeletalMeshComponent* pSkeletalMesh : _listScratchMesh )
        {
            pSkeletalMesh->setHasAnimationDependents( false );
            (void)_uniqueUnresolvedMesh.erase( pSkeletalMesh );
        }
        for ( size_t dependentIndex = 0; dependentIndex < skeletalMeshCount; ++dependentIndex )
        {
            for ( const TComponentHandle<SkeletalMeshComponent> handle : _listScratchMesh[dependentIndex]->getAnimationDependencies() )
            {
                const SkeletalMeshComponent* pUpstream     = _pManager->resolveComponent( handle );
                const optional<uint32>       foundUpstream = _skeletalMeshList.findIndex( pUpstream );
                if ( foundUpstream.has_value() == false )
                {
                    _uniqueUnresolvedMesh.insert( _listScratchMesh[dependentIndex] ); // 사라졌거나 다른 씬의 유닛 — 순서를 강제하지 않는다
                    continue;
                }
                // 위 유닛은 같은 성분이었거나 바뀐 유닛이 새로 읽는 유닛이라 함께 모였다
                const auto it = std::lower_bound( _listScratchIndex.begin(), _listScratchIndex.end(), *foundUpstream );
                SW_ASSERT( it != _listScratchIndex.end() && *it == *foundUpstream );
                const uint32 upstreamIndex = static_cast<uint32>( it - _listScratchIndex.begin() );
                _listScratchEdge.push_back( DependencyEdge{ upstreamIndex, static_cast<uint32>( dependentIndex ) } );
                // 다른 유닛이 이 유닛의 포즈를 읽는다(리더 · 부착) — VAT 로 넘기면 CPU 포즈가 멈춰 따르는 쪽이 굳는다.
                _listScratchMesh[upstreamIndex]->setHasAnimationDependents( true );
            }
        }
    }

    void AnimationSubsystem::mergeComponents()
    {
        // 두 목록 모두 성분의 가장 앞선 등록 번호 순이다. 다시 지은 성분은 몇 개뿐이므로 그 자리만 이분 탐색으로 찾고, 사이의 남긴 성분은 번호를 묻지 않고 구간째 옮긴다.
        const uint32 keptCount    = _componentScratchKept.getComponentCount();
        const uint32 rebuiltCount = _componentScratchRebuilt.getComponentCount();
        uint32       keptIndex    = 0;
        _componentAll.clear();
        for ( uint32 rebuiltIndex = 0; rebuiltIndex < rebuiltCount; ++rebuiltIndex )
        {
            const uint64 firstSerial = AnimationSubsystemInternal::computeFirstSerial( _componentScratchRebuilt, rebuiltIndex, _skeletalMeshList );
            for ( uint32 slot = _componentScratchRebuilt.getComponentStart( rebuiltIndex ); slot < _componentScratchRebuilt.getComponentEnd( rebuiltIndex ); ++slot )
            {
                _mapFirstSerial[_componentScratchRebuilt.getSkeletalMeshes()[slot]] = firstSerial;
            }
            const uint32 keptEnd = findFirstComponentFrom( _componentScratchKept, firstSerial );
            _componentAll.appendComponents( _componentScratchKept, keptIndex, keptEnd );
            _componentAll.appendComponents( _componentScratchRebuilt, rebuiltIndex, rebuiltIndex + 1 );
            keptIndex = keptEnd;
        }
        _componentAll.appendComponents( _componentScratchKept, keptIndex, keptCount );
    }

    uint32 AnimationSubsystem::findFirstComponentFrom( const ComponentPartition& partition, uint64 firstSerial ) const
    {
        uint32 low  = 0;
        uint32 high = partition.getComponentCount();
        while ( low < high )
        {
            const uint32 middle = low + ( high - low ) / 2;
            const auto   it     = _mapFirstSerial.find( partition.getSkeletalMeshes()[partition.getComponentStart( middle )] );
            SW_ASSERT( it != _mapFirstSerial.end() );
            if ( it->second < firstSerial )
                low = middle + 1;
            else
                high = middle;
        }
        return low;
    }

    void AnimationSubsystem::collectActiveMeshes( float32 deltaSeconds )
    {
        // 유닛마다 이번 프레임을 시작하고 시간 단계까지 돌린다. 일하는 유닛만 성분 순서(성분 안은 위 유닛이 먼저)로 일하는 성분 구간에 담고, 일하는 유닛이 없는 성분은 빠진다.
        SW_PROFILE_SCOPE( "GT.Animation.collect" );
        const uint32 slotCount = _componentAll.getSkeletalMeshCount();
        _listScratchActive.resize( slotCount );
        atomic<uint8>                        anyBits{ 0 };
        atomic<uint32>                       poseNeededCount{ 0 };
        AnimationSubsystemInternal::BeginJob job{};
        job._ppSkeletalMesh   = _componentAll.getSkeletalMeshes().data();
        job._pActive          = _listScratchActive.data();
        job._pAnyBits         = &anyBits;
        job._pPoseNeededCount = &poseNeededCount;
        job._pClocks          = &_pManager->getTimeClocks();
        job._deltaSeconds     = deltaSeconds;
        job._frameIndex       = _frameIndex;
        job._updateFrame      = _updateFrame;
        // 유닛 하나가 수 us 라 고정 개수로는 나눌 값이 갈린다(캐릭터 20 개는 직렬이, 100 개 이상은 병렬이 이긴다) — 측정한 비용으로 고른다.
        EngineThreadAccess::parallelFor( slotCount, ParallelSchedule::byCost(), SW_DELEGATE_METHOD( ParallelBlockDelegate, &AnimationSubsystemInternal::BeginJob::runRange, &job ) );
        // 직렬로 남는 것은 압축(담는 차례가 곧 평가 순서다)과 준비 훅(게임 스레드 전용 — 다른 오브젝트의 변환 · 물리 질의를 읽고, 위 유닛이 먼저다)뿐이다.
        // 유닛에 물을 것은 위 워커가 비트로 적어 두었으므로 준비할 것이 없는 유닛(외형 부품, 클립이 그대로인 애니메이터)은 건드리지 않고, 준비할 유닛이 하나도 없으면 다시 훑지도 않는다.
        _componentActive.assignSelected( _componentAll, _listScratchActive );
        if ( ( anyBits.load( std::memory_order_relaxed ) & AnimationSubsystemInternal::kPrepareNeeded ) != 0 )
        {
            _listScratchPrepared.clear();
            for ( uint32 slot = 0; slot < slotCount; ++slot )
            {
                if ( ( job._pActive[slot] & AnimationSubsystemInternal::kPrepareNeeded ) == 0 )
                    continue;
                job._ppSkeletalMesh[slot]->prepareAnimationTasks();
                _listScratchPrepared.push_back( job._ppSkeletalMesh[slot] );
            }
            // 이 유닛들의 시간 단계는 준비한 값(표정 입력 · 지형 질의 · 다시 읽은 클립)을 읽으므로 이제 돈다.
            SW_PROFILE_SCOPE( "GT.Animation.phaseTime" );
            AnimationSubsystemInternal::TimeJob timeJob{};
            timeJob._ppSkeletalMesh   = _listScratchPrepared.data();
            timeJob._pAnyBits         = &anyBits;
            timeJob._pPoseNeededCount = &poseNeededCount;
            EngineThreadAccess::parallelFor( static_cast<uint32>( _listScratchPrepared.size() ), ParallelSchedule::byCost(), SW_DELEGATE_METHOD( ParallelBlockDelegate, &AnimationSubsystemInternal::TimeJob::runRange, &timeJob ) );
        }
        const uint8 frameBits   = anyBits.load( std::memory_order_relaxed );
        _bCrowdInUse            = ( frameBits & AnimationSubsystemInternal::kCrowdInUse ) != 0 ? SW_TRUE : SW_FALSE;
        _bSyncPlayerInUse       = ( frameBits & AnimationSubsystemInternal::kSyncPlayer ) != 0 ? SW_TRUE : SW_FALSE;
        _poseNeededMeshCount    = poseNeededCount.load( std::memory_order_relaxed );
        _activeMeshCount        = _componentActive.getSkeletalMeshCount();
        _poseEvaluatedMeshCount = 0;
        _poseEvaluatedBoneCount = 0;
    }

    void AnimationSubsystem::runPosePhases()
    {
        // 포즈 단계의 벽시계 시간을 측정한다 — 보기 전용이다. 예산 배분은 표의 단가를 쓴다(언리얼 예산 배분기는 측정값으로 나누지만 그러면 배분이 결정적이지 않다).
        atomic<uint32> countedMesh{ 0 };
        atomic<uint32> countedBone{ 0 };
        {
            // 벽시계 구간은 포즈 단계 넷을 합친 하나다 — 단계는 유닛 안에서 이어서 돌아 전체 대기가 단계마다 없다. 단계별 몫은 워커가 단계마다 누적한 CPU 시간(나노초)의 프레임 합이며
            // 비용 곡선이 샘플 · 블렌드(BasePose) · 부착 · 리그 노드(PostProcess) · 건너뛴 프레임의 보간(Interpolation)을 따로 읽는다(스레드를 더한 값이라 벽시계보다 클 수 있다).
            SW_PROFILE_SCOPE( "GT.Animation.phasePose" );
            static const uint32 s_arrCounterSlot[AnimationSubsystemInternal::kPosePhaseCount]{
                FrameProfilerSubsystem::registerEngineCounter( "GT.Animation.phaseBasePoseCPUNanos" ),
                FrameProfilerSubsystem::registerEngineCounter( "GT.Animation.phaseAttachmentCPUNanos" ),
                FrameProfilerSubsystem::registerEngineCounter( "GT.Animation.phasePostProcessCPUNanos" ),
                FrameProfilerSubsystem::registerEngineCounter( "GT.Animation.phaseInterpolationCPUNanos" ),
            };
            AnimationSubsystemInternal::PoseJob job{};
            job._pComponent     = &_componentActive;
            job._pCounterSlot   = s_arrCounterSlot;
            job._bTiming        = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>().isEnabled();
            job._pPoseMeshCount = &countedMesh;
            job._pPoseBoneCount = &countedBone;
            job._pCrowdInput    = _listScratchCrowdInput.empty() ? nullptr : _listScratchCrowdInput.data();
            // 성분 구간은 일하는 유닛 칸을 빠짐없이 한 번씩 덮으므로 모든 칸이 이번 프레임의 답으로 덮인다.
            _listScratchFinish.resize( _componentActive.getSkeletalMeshCount() );
            job._pFinishNeeded = _listScratchFinish.data();
            // 성분 하나가 항목 하나다. 포즈를 만들 유닛이 넉넉하면 나눌 것이 분명해 바로 나누고, 아니면 앞 항목을 직접 돌아 잰 값으로 정한다.
            // 군중을 쓰는 프레임은 늘 잰다 — 센 뒤에 `updateCrowd` 가 묶음 유닛의 포즈를 거둔다.
            const bool             bDirectSplit = _bCrowdInUse == SW_FALSE && _poseNeededMeshCount >= AnimationSubsystemInternal::kDirectSplitPoseCount;
            const ParallelSchedule schedule     = bDirectSplit ? ParallelSchedule::serialBelow( 2 ) : ParallelSchedule::byCost();
            EngineThreadAccess::parallelFor( _componentActive.getComponentCount(), schedule, SW_DELEGATE_METHOD( ParallelBlockDelegate, &AnimationSubsystemInternal::PoseJob::runRange, &job ) );
        }
        const uint32 poseMeshCount = countedMesh.load( std::memory_order_relaxed );
        const uint32 poseBoneCount = countedBone.load( std::memory_order_relaxed );
        _poseEvaluatedMeshCount    = poseMeshCount;
        _poseEvaluatedBoneCount    = poseBoneCount;
        SW_PROFILE_COUNT( "GT.Animation.activeSkeletalMeshes", _activeMeshCount );
        SW_PROFILE_COUNT( "GT.Animation.poseSkeletalMeshes", poseMeshCount );
        SW_PROFILE_COUNT( "GT.Animation.poseBones", poseBoneCount );
        // 성분 수는 병렬로 나눌 수 있는 항목 수이고, 가장 큰 성분은 직렬로 도는 임계 경로의 길이(유닛 수)다.
        SW_PROFILE_COUNT( "GT.Animation.componentCount", _componentActive.getComponentCount() );
        SW_PROFILE_COUNT( "GT.Animation.maxComponentSize", _componentActive.getMaxComponentSize() );
    }

    void AnimationSubsystem::endEvaluationFrame( float32 deltaSeconds )
    {
        SW_PROFILE_SCOPE( "GT.Animation.endFrame" );
        _crowd.endFrame();
        for ( const unique_ptr<IAnimationFrameListener>& pListener : _listAnimationListener )
        {
            pListener->onEvaluated( *this, deltaSeconds );
        }
    }

    bool AnimationSubsystem::isEvaluationReplaced() const
    {
        return ContainerUtil::containsIf( _listAnimationListener, []( const unique_ptr<IAnimationFrameListener>& pListener )
        { return pListener->isReplacingEvaluation(); } );
    }

    void AnimationSubsystem::evaluate( float32 deltaSeconds )
    {
        SW_PROFILE_SCOPE( "GT.Animation.evaluate" );
        // 관찰자(개발 도구 — 되감기)가 이번 프레임을 대신했으면 평가하지 않는다. 관찰자마다 한 번씩 묻는다(앞의 것이 대신해도 뒤의 것이 자기 프레임 일을 한다).
        bool bReplaced = false;
        {
            SW_PROFILE_SCOPE( "GT.Animation.observers" );
            for ( const unique_ptr<IAnimationFrameListener>& pListener : _listAnimationListener )
            {
                bReplaced = pListener->tryReplaceEvaluation( *this ) || bReplaced;
            }
        }
        if ( bReplaced )
            return;
        _lodBudget.update( *_pManager, _lodViews, _bLODViewsSet == SW_TRUE );
        rebuildComponents();
        ++_frameIndex;
        if ( deltaSeconds > 0.0f )
            ++_updateFrame;
        _deltaSeconds = deltaSeconds;
        {
            SW_PROFILE_SCOPE( "GT.Animation.crowdBeginFrame" );
            _crowd.beginFrame( deltaSeconds );
        }

        collectActiveMeshes( deltaSeconds );
        const vector<SkeletalMeshComponent*>& listActive = _componentActive.getSkeletalMeshes();
        if ( listActive.empty() )
        {
            endEvaluationFrame( deltaSeconds );
            return;
        }

        if ( _bSyncPlayerInUse == SW_TRUE )
            _groupSync.synchronize( listActive );
        updateCrowd();
        runPosePhases();

        {
            SW_PROFILE_SCOPE( "GT.Animation.finish" );
            // 알림 처리(게임 코드)가 다른 메시를 지워도 이 목록의 날 포인터가 파괴 단계까지 살아 있게 콜백 동결을 쥔다.
            const ScopedStructuralFreeze freeze = _pManager->freezeComponentDestroy();
            // 워커가 캡처 뒤에 적은 칸만 본다 — 마무리할 일이 없는 유닛(작업 없는 부품, 알림도 루트 모션도 없는 애니메이터, 본이 그대로인 외형)은 건드리지 않는다.
            // 비용이 일하는 유닛 수가 아니라 마무리할 일이 있는 유닛 수를 따른다.
            const size_t activeCount = listActive.size();
            for ( size_t slot = 0; slot < activeCount; ++slot )
            {
                if ( _listScratchFinish[slot] == SW_FALSE )
                    continue;
                SkeletalMeshComponent* pSkeletalMesh = listActive[slot];
                if ( pSkeletalMesh->isPendingDestroy() == false )
                    pSkeletalMesh->finishAnimationFrame();
            }
        }
        endEvaluationFrame( deltaSeconds );
    }
} // namespace sw
