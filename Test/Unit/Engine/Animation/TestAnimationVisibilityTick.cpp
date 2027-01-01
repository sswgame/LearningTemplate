// AnimationVisibilityTickTest — 화면 밖 애니메이션 최적화(LOD)가 게임 판정을 바꾸지 않는지: 같은 입력 · 같은 시간에 보이는 유닛과 화면 밖 유닛의
// 루트 이동 · 알림 순서 · 판정 시점의 소켓 위치를 견준다(nogpu, 에셋 없음). 가시성은 가짜 뷰 판정(`AnimationLODState::makeState` 의 bVisible)으로만 바꾼다.
#include "pch.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/PoseInterpolation.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"

#include "Framework/TestCaseRegistration.h"

#include "Core/Container/EnumArray.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"

SW_TEST_FILE_BEGIN( TestAnimationVisibilityTick )

using namespace sw;

namespace AnimationVisibilityTickTestInternal
{
    /** @brief 판정 기록 한 줄 — 알림이 울린 프레임 · 이름과, 그 순간(디스패치 시점)의 칼끝 소켓 월드 위치입니다. */
    struct HitRecord
    {
        uint64        _frameIndex{ 0 };
        hashed_string _notify{};
        float3        _socketWorld{};
    };

    /**
     * @brief 애니메이터를 흉내 내는 단계 작업입니다 — 시간 단계에서 시각 · 알림 · 루트 모션을 내고, 기본 포즈 단계에서 팔을 시각의 함수로 돌립니다.
     * @details 실제 애니메이터와 같은 자리(알림 · 루트 모션 적용은 `finishAnimationFrame`, 모든 단계 뒤)에서 판정을 기록한다 — 판정이 읽는 소켓은 그때의 모델 공간이다.
     */
    class ScriptedSwingTask final
    {
    public:
        static constexpr uint32 kTipBone = 2;

        /** @brief 유닛에 등록할 단계 작업 표입니다. */
        static const AnimationPhaseTaskTable& getPhaseTaskTable()
        {
            static constexpr AnimationPhaseTaskTable kPhaseTask =
                AnimationPhaseTaskTable::make<&ScriptedSwingTask::isAnimationActive, &ScriptedSwingTask::getPoseAccess, &ScriptedSwingTask::runAnimationPhase>()
                    .with<&AnimationPhaseTaskTable::_finish, &ScriptedSwingTask::finishAnimationFrame>();
            return kPhaseTask;
        }

        bool                isAnimationActive() const { return true; }
        AnimationPoseAccess getPoseAccess() const { return AnimationPoseAccess::Writes; }
        void                runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context )
        {
            if ( phase == AnimationPhase::Time )
            {
                // 1 초 반복 클립: 0.1 FootL, 0.3 Impact, 0.6 FootR. 루트는 +Z 로 1.5 m/s(포즈와 상관없는 클립 데이터).
                const float32 previous = _time;
                _time += context._deltaSeconds;
                _rootDelta = 1.5f * context._deltaSeconds;
                _listPendingNotify.clear();
                const struct
                {
                    const utf8* _pName;
                    float32     _time;
                } arrEvent[] = {
                    { "FootL", 0.1f},
                    {"Impact", 0.3f},
                    { "FootR", 0.6f}
                };
                for ( const auto& event : arrEvent )
                {
                    const float32 loopStart = MathUtil::floor( previous );
                    for ( int32 loopIndex = 0; loopStart + static_cast<float32>( loopIndex ) <= _time; ++loopIndex )
                    {
                        const float32 loop      = loopStart + static_cast<float32>( loopIndex );
                        const float32 eventTime = loop + event._time;
                        if ( previous < eventTime && eventTime <= _time )
                            _listPendingNotify.push_back( hashed_string( event._pName ) );
                    }
                }
                _frameIndex = context._frameIndex;
            }
            else if ( phase == AnimationPhase::BasePose )
            {
                BoneTransform arm = skeletalMesh.getSkeleton().getBone( 1 )._referencePose;
                arm._rotation     = quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, 1.2f * MathUtil::sin( _time * 6.0f ) );
                skeletalMesh.getLocalPose().setBoneTransform( 1, arm );
            }
        }
        void finishAnimationFrame( SkeletalMeshComponent& skeletalMesh )
        {
            _rootTravel += _rootDelta;
            for ( const hashed_string& notify : _listPendingNotify )
            {
                const float3 tipModel = skeletalMesh.getModelSpaceTransforms()[kTipBone].getTranslation();
                _listRecord.push_back( HitRecord{
                    _frameIndex, notify, float3{ tipModel._x, tipModel._y, tipModel._z + _rootTravel }
                } );
            }
        }

        float32                  getRootTravel() const { return _rootTravel; }
        const vector<HitRecord>& getRecords() const { return _listRecord; }

    private:
        vector<hashed_string> _listPendingNotify;
        vector<HitRecord>     _listRecord;
        uint64                _frameIndex{ 0 };
        float32               _time{ 0.0f };
        float32               _rootDelta{ 0.0f };
        float32               _rootTravel{ 0.0f };
    };

    /** @brief `PostProcess` 에서 칼끝을 옮기는 후처리 작업입니다. `_bWrite` 가 꺼지면 포즈를 꺼내지 않습니다. */
    class TipLiftTask final
    {
    public:
        bool _bWrite{ true };

        static const AnimationPhaseTaskTable& getPhaseTaskTable()
        {
            static constexpr AnimationPhaseTaskTable kPhaseTask =
                AnimationPhaseTaskTable::make<&TipLiftTask::isAnimationActive, &TipLiftTask::getPoseAccess, &TipLiftTask::runAnimationPhase>();
            return kPhaseTask;
        }

        bool                isAnimationActive() const { return true; }
        AnimationPoseAccess getPoseAccess() const { return AnimationPoseAccess::Writes; }
        void                runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& )
        {
            if ( phase != AnimationPhase::PostProcess || _bWrite == false )
                return;
            BoneTransform tip = skeletalMesh.getSkeleton().getBone( 2 )._referencePose;
            tip._translation._y += 1.0f;
            skeletalMesh.getLocalPose().setBoneTransform( 2, tip );
        }
    };

    /** @brief 준비 훅이 불린 차례를 적는 작업입니다. */
    class PrepareRecordTask final
    {
    public:
        vector<const SkeletalMeshComponent*>* _pListPrepared{ nullptr };

        static const AnimationPhaseTaskTable& getPhaseTaskTable()
        {
            static constexpr AnimationPhaseTaskTable kPhaseTask =
                AnimationPhaseTaskTable::make<&PrepareRecordTask::isAnimationActive, &PrepareRecordTask::getPoseAccess, &PrepareRecordTask::runAnimationPhase>()
                    .with<&AnimationPhaseTaskTable::_prepare, &PrepareRecordTask::prepareAnimationFrame>();
            return kPhaseTask;
        }

        bool                isAnimationActive() const { return true; }
        AnimationPoseAccess getPoseAccess() const { return AnimationPoseAccess::ReadsOnly; }
        void                runAnimationPhase( AnimationPhase, SkeletalMeshComponent&, const AnimationFrameContext& ) {}
        void                prepareAnimationFrame( SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& ) { _pListPrepared->push_back( &skeletalMesh ); }
    };

    /** @brief 준비할 일이 있는지 스스로 답하는 작업입니다 — 없다고 답한 프레임에는 준비가 불리지 않는다. */
    class OptionalPrepareTask final
    {
    public:
        bool   _bPrepareNeeded{ false };
        uint32 _prepareCount{ 0 };

        static const AnimationPhaseTaskTable& getPhaseTaskTable()
        {
            static constexpr AnimationPhaseTaskTable kPhaseTask = AnimationPhaseTaskTable::makeWithoutPhases<&OptionalPrepareTask::isAnimationActive>()
                                                                      .with<&AnimationPhaseTaskTable::_prepare, &OptionalPrepareTask::prepareAnimationFrame>()
                                                                      .with<&AnimationPhaseTaskTable::_prepareNeeded, &OptionalPrepareTask::isPrepareNeeded>();
            return kPhaseTask;
        }

        bool isAnimationActive() const { return true; }
        bool isPrepareNeeded() const { return _bPrepareNeeded; }
        void prepareAnimationFrame( SkeletalMeshComponent&, const AnimationFrameContext& ) { ++_prepareCount; }
    };

    /** @brief 시간 단계가 불린 수와, 그때 이번 프레임의 준비가 끝나 있었는지를 적는 작업입니다. */
    class TimeOrderTask final
    {
    public:
        bool   _bPrepareNeeded{ false };
        bool   _bPrepared{ false };
        uint32 _timeCount{ 0 };
        uint32 _timeAfterPrepareCount{ 0 };

        static const AnimationPhaseTaskTable& getPhaseTaskTable()
        {
            static constexpr AnimationPhaseTaskTable kPhaseTask =
                AnimationPhaseTaskTable::make<&TimeOrderTask::isAnimationActive, &TimeOrderTask::getPoseAccess, &TimeOrderTask::runAnimationPhase>()
                    .with<&AnimationPhaseTaskTable::_prepare, &TimeOrderTask::prepareAnimationFrame>()
                    .with<&AnimationPhaseTaskTable::_prepareNeeded, &TimeOrderTask::isPrepareNeeded>();
            return kPhaseTask;
        }

        bool                isAnimationActive() const { return true; }
        bool                isPrepareNeeded() const { return _bPrepareNeeded; }
        AnimationPoseAccess getPoseAccess() const { return AnimationPoseAccess::ReadsOnly; }
        void                prepareAnimationFrame( SkeletalMeshComponent&, const AnimationFrameContext& ) { _bPrepared = true; }
        void                runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent&, const AnimationFrameContext& )
        {
            if ( phase != AnimationPhase::Time )
                return;
            ++_timeCount;
            _timeAfterPrepareCount += _bPrepared ? 1u : 0u;
            _bPrepared = false;
        }
    };

    /** @brief 단계 함수 없이 캡처만 하는 작업입니다. */
    class TipCaptureTask final
    {
    public:
        float32 _tipHeight{ 0.0f };
        uint32  _captureCount{ 0 };

        static const AnimationPhaseTaskTable& getPhaseTaskTable()
        {
            static constexpr AnimationPhaseTaskTable kPhaseTask =
                AnimationPhaseTaskTable::makeWithoutPhases<&TipCaptureTask::isAnimationActive>().with<&AnimationPhaseTaskTable::_capture, &TipCaptureTask::captureTip>();
            return kPhaseTask;
        }

        bool isAnimationActive() const { return false; }
        void captureTip( const SkeletalMeshComponent& skeletalMesh )
        {
            _tipHeight = skeletalMesh.getModelSpaceTransforms()[2].getTranslation()._y;
            ++_captureCount;
        }
    };

    /** @brief `BasePose` 에서 루트를 위로 옮기는 작업입니다 — 리더를 따르는 유닛이 받은 포즈 위에 제 포즈를 쓰는 경우입니다. */
    class RootRaiseTask final
    {
    public:
        static constexpr float32 kRaise = 5.0f;

        static const AnimationPhaseTaskTable& getPhaseTaskTable()
        {
            static constexpr AnimationPhaseTaskTable kPhaseTask =
                AnimationPhaseTaskTable::make<&RootRaiseTask::isAnimationActive, &RootRaiseTask::getPoseAccess, &RootRaiseTask::runAnimationPhase>();
            return kPhaseTask;
        }

        bool                isAnimationActive() const { return true; }
        AnimationPoseAccess getPoseAccess() const { return AnimationPoseAccess::Writes; }
        void                runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& )
        {
            if ( phase != AnimationPhase::BasePose )
                return;
            Pose&         pose = skeletalMesh.getLocalPose();
            BoneTransform root = pose.getBoneTransform( 0 );
            root._translation._y += kRaise;
            pose.setBoneTransform( 0, root );
        }
    };

    /** @brief 마무리할 일이 있는지 스스로 답하는 작업입니다 — 없다고 답한 프레임에는 마무리가 불리지 않는다. */
    class OptionalFinishTask final
    {
    public:
        bool   _bFinishNeeded{ false };
        uint32 _finishCount{ 0 };

        static const AnimationPhaseTaskTable& getPhaseTaskTable()
        {
            static constexpr AnimationPhaseTaskTable kPhaseTask = AnimationPhaseTaskTable::makeWithoutPhases<&OptionalFinishTask::isAnimationActive>()
                                                                      .with<&AnimationPhaseTaskTable::_finish, &OptionalFinishTask::finishAnimationFrame>()
                                                                      .with<&AnimationPhaseTaskTable::_finishNeeded, &OptionalFinishTask::isFinishNeeded>();
            return kPhaseTask;
        }

        bool isAnimationActive() const { return true; }
        bool isFinishNeeded( const SkeletalMeshComponent& ) const { return _bFinishNeeded; }
        void finishAnimationFrame( SkeletalMeshComponent& ) { ++_finishCount; }
    };

    /** @brief 엔진 데이터(`animation_lod.xml`)와 같은 모양의 표 — 가까우면 매 프레임, 멀수록 2 · 4 · 8 프레임, 화면 밖 판정 캐릭터는 1. */
    AnimationLODSettings makeSettings()
    {
        AnimationLODSettings settings;
        const struct
        {
            float32 _minScreenSize;
            uint32  _divisor;
            bool    _bInterpolate;
        } arrLevel[] = {
            {0.25f, 1, false},
            {0.10f, 2,  true},
            {0.04f, 4,  true},
            { 0.0f, 8, false}
        };
        for ( const auto& row : arrLevel )
        {
            AnimationLODRateLevel level;
            level._minScreenSize     = row._minScreenSize;
            level._updateRateDivisor = row._divisor;
            level._bInterpolate      = row._bInterpolate;
            settings._listRateLevel.push_back( level );
        }
        settings._offscreenUpdateRateDivisor = 1;
        return settings;
    }

    shared_ptr<Skeleton> makeArmSkeleton()
    {
        shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
        BoneTransform        up{};
        up._translation = float3{ 0.0f, 1.0f, 0.0f };
        (void)skeleton->addBone( hashed_string( "root" ), -1, BoneTransform{} );
        (void)skeleton->addBone( hashed_string( "arm" ), 0, up );
        (void)skeleton->addBone( hashed_string( "SwordTip" ), 1, up );
        return skeleton;
    }

    /** @brief 유닛 하나를 프레임 하나 돌립니다(`AnimationSubsystem::evaluate` 가 유닛마다 하는 순서 — 시작 · 다섯 단계 · 끝). */
    void runFrame( SkeletalMeshComponent& mesh, float32 deltaSeconds, uint64 frameIndex )
    {
        if ( mesh.beginAnimationFrame( deltaSeconds, frameIndex, frameIndex ) == false )
            return;
        mesh.prepareAnimationTasks();
        for ( const AnimationPhase animationPhase : EnumRange<AnimationPhase>{} )
        {
            mesh.runAnimationPhase( animationPhase );
        }
        mesh.finishAnimationFrame();
    }

    /** @brief 두 행렬 배열이 비트까지 같은지입니다(`float4x4::operator==` 는 오차를 허용해 옮긴 값과 다시 구한 값을 가르지 못한다). */
    bool isSameBits( const vector<float4x4>& lhs, const vector<float4x4>& rhs )
    {
        return lhs.size() == rhs.size() && Memory::compare(lhs.data(), rhs.data(), lhs.size() * sizeof( float4x4 ) ) == 0;
    }

    /**
     * @brief 보이는 유닛과 화면 밖 유닛을 같은 시간으로 돌리고 판정 기록을 견줍니다.
     * @return 소켓 위치가 모든 판정에서 같았는지입니다(루트 이동 · 알림 순서는 늘 같아야 하므로 안에서 기대한다).
     */
    bool runVisibleAgainstOffscreen( VisibilityBasedAnimationTickOption offscreenOption )
    {
        const AnimationLODSettings settings = makeSettings();
        const shared_ptr<Skeleton> skeleton = makeArmSkeleton();
        GameObjectManager          manager;
        GameObject*                pVisible       = manager.createGameObject( hashed_string( "Visible" ) );
        GameObject*                pOffscreen     = manager.createGameObject( hashed_string( "Offscreen" ) );
        SkeletalMeshComponent*     pVisibleMesh   = pVisible != nullptr ? pVisible->addComponent<SkeletalMeshComponent>() : nullptr;
        SkeletalMeshComponent*     pOffscreenMesh = pOffscreen != nullptr ? pOffscreen->addComponent<SkeletalMeshComponent>() : nullptr;
        // 도우미는 bool 을 돌려주므로 SW_REQUIRE_*(케이스 본문 전용)를 쓰지 않는다.
        SW_EXPECT_NOT_NULL( pVisibleMesh );
        SW_EXPECT_NOT_NULL( pOffscreenMesh );
        if ( pVisibleMesh == nullptr || pOffscreenMesh == nullptr )
            return false;
        pVisibleMesh->setSkeleton( skeleton );
        pOffscreenMesh->setSkeleton( skeleton );
        pOffscreenMesh->setVisibilityBasedTickOption( offscreenOption );
        ScriptedSwingTask  visibleTask;
        ScriptedSwingTask  offscreenTask;
        const Subscription visibleRegistration   = pVisibleMesh->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), visibleTask );
        const Subscription offscreenRegistration = pOffscreenMesh->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), offscreenTask );

        // 두 유닛이 같은 화면 크기에서 시작해 한 프레임 보인 뒤(두 포즈가 같다), 하나만 뷰 밖으로 나간다 — 판정은 그 뒤에 모두 일어난다.
        const AnimationLODState nearState      = AnimationLODState::makeState( settings, 0.5f, true, nullptr );
        const AnimationLODState offscreenState = AnimationLODState::makeState( settings, 0.0f, false, nullptr );
        const float32           deltaSeconds   = 1.0f / 60.0f;
        pVisibleMesh->applyAnimationLOD( nearState );
        pOffscreenMesh->applyAnimationLOD( nearState );
        runFrame( *pVisibleMesh, deltaSeconds, 1 );
        runFrame( *pOffscreenMesh, deltaSeconds, 1 );
        pOffscreenMesh->applyAnimationLOD( offscreenState );
        for ( uint64 frameIndex = 2; frameIndex <= 150; ++frameIndex )
        {
            runFrame( *pVisibleMesh, deltaSeconds, frameIndex );
            runFrame( *pOffscreenMesh, deltaSeconds, frameIndex );
        }

        // (a) 루트 모션 — 다가오는 거리 · 시간이 같다.
        SW_EXPECT_NEAR( visibleTask.getRootTravel(), offscreenTask.getRootTravel(), 1e-5f );
        // (c) 알림: 같은 프레임에 같은 순서로, 빠짐 · 겹침 없이(2.5 초에 FootL · Impact · FootR 가 세 번씩, 마지막 FootR 은 2.6 초라 두 번).
        const vector<HitRecord>& listVisible   = visibleTask.getRecords();
        const vector<HitRecord>& listOffscreen = offscreenTask.getRecords();
        SW_EXPECT_EQUAL( size_t( 8 ), listVisible.size() );
        SW_EXPECT_EQUAL( listVisible.size(), listOffscreen.size() );
        if ( listVisible.size() != listOffscreen.size() )
            return false;
        bool bSocketsMatch = true;
        for ( size_t recordIndex = 0; recordIndex < listVisible.size(); ++recordIndex )
        {
            SW_EXPECT_EQUAL( listVisible[recordIndex]._frameIndex, listOffscreen[recordIndex]._frameIndex );
            SW_EXPECT_TRUE( listVisible[recordIndex]._notify == listOffscreen[recordIndex]._notify );
            // (b) 판정 시점의 소켓 — 디스패치 순간의 칼끝 월드 위치.
            bSocketsMatch = bSocketsMatch && ( listVisible[recordIndex]._socketWorld - listOffscreen[recordIndex]._socketWorld ).getLength() < 1e-4f;
        }
        return bSocketsMatch;
    }
} // namespace AnimationVisibilityTickTestInternal

/** @brief [AnimationVisibilityTickTest] 화면 밖 상태는 표의 화면 밖 주기 · 가장 가까운 등급 · 모든 본 · 보간 없음이다 — 판정 캐릭터의 소켓이 끝 본 · 꺼진 노드로 틀리지 않는다 */
SW_TEST_CASE( AnimationVisibilityTickTest, OffscreenStateIsNearestGradeAtTheOffscreenRate )
{
    AnimationLODSettings settings        = AnimationVisibilityTickTestInternal::makeSettings();
    settings._offscreenUpdateRateDivisor = 3;
    const AnimationLODState state        = AnimationLODState::makeState( settings, 0.0f, false, nullptr );
    SW_EXPECT_FALSE( state._bVisible == SW_TRUE );
    SW_EXPECT_EQUAL( 3u, state._updateRateDivisor );
    SW_EXPECT_EQUAL( uint8( 0 ), state._lodGrade );
    SW_EXPECT_EQUAL( uint8( 0 ), state._rateLevel );
    SW_EXPECT_EQUAL( uint8( 0 ), state._boneLODLevel );
    SW_EXPECT_FALSE( state._bInterpolate == SW_TRUE );
    SW_EXPECT_TRUE( state.isNodeOn( 0 ) ); // max_lod 0 인 노드(가장 가까울 때만)도 화면 밖에서 켜진 채다 — 블렌드 스페이스가 접히지 않아 루트 모션 · 알림이 같다
}

/** @brief [AnimationVisibilityTickTest] 본을 갱신하는 화면 밖 유닛(AlwaysTickPoseAndRefreshBones)은 루트 이동 · 알림 순서 · 판정 시점 소켓이 보이는 유닛과 같다 */
SW_TEST_CASE( AnimationVisibilityTickTest, RefreshBonesOffscreenMatchesVisibleJudgment )
{
    SW_EXPECT_TRUE( AnimationVisibilityTickTestInternal::runVisibleAgainstOffscreen( VisibilityBasedAnimationTickOption::AlwaysTickPoseAndRefreshBones ) );
}

/** @brief [AnimationVisibilityTickTest] 갱신 주기가 긴 유닛의 보간은 시간이 멈춘 프레임에 나아가지 않는다 — 멈춘 프레임 수가 달라도 이어지는 포즈가 비트까지 같다 */
SW_TEST_CASE( AnimationVisibilityTickTest, StoppedFramesDoNotAdvanceInterpolation )
{
    constexpr uint32           kStoppedFrameCount = 17;
    constexpr float32          kDeltaSeconds      = 1.0f / 60.0f;
    const AnimationLODSettings settings           = AnimationVisibilityTickTestInternal::makeSettings();
    const AnimationLODState    farState           = AnimationLODState::makeState( settings, 0.05f, true, nullptr );
    SW_REQUIRE_TRUE( farState._bInterpolate == SW_TRUE );
    SW_REQUIRE_EQUAL( 4u, farState._updateRateDivisor );

    const shared_ptr<Skeleton> skeleton = AnimationVisibilityTickTestInternal::makeArmSkeleton();
    GameObjectManager          manager;
    SkeletalMeshComponent*     pRunning = manager.createGameObject( hashed_string( "Running" ) )->addComponent<SkeletalMeshComponent>();
    SkeletalMeshComponent*     pStopped = manager.createGameObject( hashed_string( "Stopped" ) )->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pRunning );
    SW_REQUIRE_NOT_NULL( pStopped );
    AnimationVisibilityTickTestInternal::ScriptedSwingTask runningTask;
    AnimationVisibilityTickTestInternal::ScriptedSwingTask stoppedTask;
    pRunning->setSkeleton( skeleton );
    pStopped->setSkeleton( skeleton );
    const Subscription runningRegistration = pRunning->registerAnimationPhaseTask( AnimationVisibilityTickTestInternal::ScriptedSwingTask::getPhaseTaskTable(), runningTask );
    const Subscription stoppedRegistration = pStopped->registerAnimationPhaseTask( AnimationVisibilityTickTestInternal::ScriptedSwingTask::getPhaseTaskTable(), stoppedTask );
    pRunning->applyAnimationLOD( farState );
    pStopped->applyAnimationLOD( farState );
    pStopped->restoreUpdatePhase( pRunning->getUpdatePhase() ); // 위상은 등록 순서로 갈린다 — 같은 프레임이 차례여야 견줄 수 있다

    // 차례인 프레임과 건너뛰는 프레임이 모두 멈춤 앞에 오도록 주기 여럿을 훑으며 프레임마다 멈춘다.
    for ( uint64 updateFrame = 1; updateFrame <= 24; ++updateFrame )
    {
        AnimationVisibilityTickTestInternal::runFrame( *pRunning, kDeltaSeconds, updateFrame );
        AnimationVisibilityTickTestInternal::runFrame( *pStopped, kDeltaSeconds, updateFrame );
        for ( uint32 stoppedFrame = 0; stoppedFrame < kStoppedFrameCount; ++stoppedFrame )
        {
            AnimationVisibilityTickTestInternal::runFrame( *pStopped, 0.0f, updateFrame );
        }
        SW_EXPECT_TRUE( AnimationVisibilityTickTestInternal::isSameBits( pRunning->getModelSpaceTransforms(), pStopped->getModelSpaceTransforms() ) );
    }
}

/**
 * @brief [AnimationVisibilityTickTest] 본을 갱신하지 않는 화면 밖 유닛(AlwaysTickPose)도루트 이동 · 알림 순서는 같지만 소켓은 마지막으로 보이던 포즈에 굳는다
 * @details 그래서 소켓 · 본으로 판정하는 컴포넌트는 `validateBonesWhenNotRendered` 로 AlwaysTickPoseAndRefreshBones 를 요구한다(아래 케이스 · 처리기 쪽은 AnimationNotifyTableTest.OnlyHitWindowUsesBonesForHitDetection).
 */
SW_TEST_CASE( AnimationVisibilityTickTest, TickPoseOnlyOffscreenKeepsTimeButFreezesSockets )
{
    SW_EXPECT_FALSE( AnimationVisibilityTickTestInternal::runVisibleAgainstOffscreen( VisibilityBasedAnimationTickOption::AlwaysTickPose ) );
}

/** @brief [AnimationVisibilityTickTest] 본으로 판정하는 사용처는 화면 밖에서 본을 갱신하지 않는 유닛에 묶이면 로드 오류다 */
SW_TEST_CASE( AnimationVisibilityTickTest, HitDetectionRequiresBonesWhenNotRendered )
{
    SW_EXPECT_LOG( "SkeletalMeshComponent.HitDetectionNeedsBonesWhenNotRendered" );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Enemy" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent* pMesh = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    SW_EXPECT_TRUE( pMesh->getVisibilityBasedTickOption() == VisibilityBasedAnimationTickOption::AlwaysTickPose ); // 기본은 싼 쪽이다
    SW_EXPECT_FALSE( pMesh->validateBonesWhenNotRendered( "RagdollComponent" ) );
    pMesh->setVisibilityBasedTickOption( VisibilityBasedAnimationTickOption::AlwaysTickPoseAndRefreshBones );
    SW_EXPECT_TRUE( pMesh->validateBonesWhenNotRendered( "RagdollComponent" ) );
}

/** @brief [AnimationVisibilityTickTest] 계층에서 꺼진 오브젝트의 유닛은 프레임을 시작하지 않는다 — 풀에 쉬는 적이 일하는 유닛 · 군중 수(`Animation.CrowdSoloMeshes`)에 남지 않는다. 다시 켜면 다시 일한다. */
SW_TEST_CASE( AnimationVisibilityTickTest, InactiveOwnerDoesNotStartAnimationFrame )
{
    using namespace AnimationVisibilityTickTestInternal;
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "PooledEnemy" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent* pMesh = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( makeArmSkeleton() );
    ScriptedSwingTask  task; // 늘 일하는 작업 — 꺼짐만이 프레임을 막는다
    const Subscription registration = pMesh->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), task );
    const float32      deltaSeconds = 1.0f / 60.0f;
    SW_EXPECT_TRUE( pMesh->beginAnimationFrame( deltaSeconds, 1, 1 ) );
    pObject->setActive( false );
    SW_EXPECT_FALSE( pMesh->beginAnimationFrame( deltaSeconds, 2, 2 ) );
    pObject->setActive( true );
    SW_EXPECT_TRUE( pMesh->beginAnimationFrame( deltaSeconds, 3, 3 ) );
}

/**
 * @brief [AnimationVisibilityTickTest] 4 배속 시계 한 프레임의 애니메이션은 1 배속 네 프레임과 같은 걸음 번호 · 알림 · 소켓 · 루트 이동을 낸다
 * @details 변이: 델타를 네 배로 키우면 걸음이 하나라 알림이 같은 번호 · 같은 자세에서 울린다. 빠진 걸음 번호를 세계 번호로만 매기면 번호가 겹친다.
 */
SW_TEST_CASE( AnimationVisibilityTickTest, FasterClockAnimatesInOneTimesSteps )
{
    using namespace AnimationVisibilityTickTestInternal;
    constexpr GameSeconds kFrame{ 0.2f };

    ScriptedSwingTask oneTimesTask;
    ScriptedSwingTask fastTask;
    GameObjectManager oneTimes;
    GameObjectManager fast;
    Subscription      arrRegistration[2];
    const uint16      fastClock = fast.getTimeClocks().addClock( SceneTimeClocks::kDefaultGroupClock );
    SW_EXPECT_TRUE( fast.getTimeClocks().setScale( fastClock, 4.0f ) );
    for ( uint32 index = 0; index < 2; ++index )
    {
        GameObjectManager&     manager = index == 0 ? oneTimes : fast;
        GameObject* const      pObject = manager.createGameObject( hashed_string( "Swinger" ) );
        SkeletalMeshComponent* pMesh   = pObject->addComponent<SkeletalMeshComponent>();
        SW_REQUIRE_NOT_NULL( pMesh );
        pMesh->setSkeleton( makeArmSkeleton() );
        arrRegistration[index] = pMesh->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), index == 0 ? oneTimesTask : fastTask );
        if ( index == 1 )
            pObject->setTimeClock( fastClock );
        manager.beginPlay();
    }

    for ( uint32 frame = 0; frame < 4; ++frame )
    {
        oneTimes.update( kFrame );
    }
    fast.update( kFrame );

    SW_EXPECT_EQUAL( oneTimesTask.getRootTravel(), fastTask.getRootTravel() );
    SW_REQUIRE_EQUAL( size_t{ 3 }, oneTimesTask.getRecords().size() );
    SW_REQUIRE_EQUAL( oneTimesTask.getRecords().size(), fastTask.getRecords().size() );
    for ( size_t index = 0; index < fastTask.getRecords().size(); ++index )
    {
        SW_EXPECT_EQUAL( oneTimesTask.getRecords()[index]._frameIndex, fastTask.getRecords()[index]._frameIndex );
        SW_EXPECT_TRUE( oneTimesTask.getRecords()[index]._notify == fastTask.getRecords()[index]._notify );
        SW_EXPECT_EQUAL( oneTimesTask.getRecords()[index]._socketWorld._z, fastTask.getRecords()[index]._socketWorld._z );
        SW_EXPECT_EQUAL( oneTimesTask.getRecords()[index]._socketWorld._x, fastTask.getRecords()[index]._socketWorld._x );
    }
}

/** @brief [AnimationVisibilityTickTest] 준비 훅은 `beginAnimationFrame`(워커)이 부르지 않고, 시스템이 시작 뒤 직렬로 유닛마다 한 번, 프레임마다 같은 차례로 부른다 */
SW_TEST_CASE( AnimationVisibilityTickTest, PrepareRunsOncePerUnitInStableOrder )
{
    using namespace AnimationVisibilityTickTestInternal;
    constexpr uint32                     kUnitCount = 8;
    vector<const SkeletalMeshComponent*> listPrepared;
    PrepareRecordTask                    arrTask[kUnitCount];
    Subscription                         arrRegistration[kUnitCount];
    GameObjectManager                    manager;
    SkeletalMeshComponent*               pFirst = nullptr;
    for ( uint32 unitIndex = 0; unitIndex < kUnitCount; ++unitIndex )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( "Unit" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        SkeletalMeshComponent* pMesh = pObject->addComponent<SkeletalMeshComponent>();
        SW_REQUIRE_NOT_NULL( pMesh );
        pMesh->setSkeleton( makeArmSkeleton() );
        arrTask[unitIndex]._pListPrepared = &listPrepared;
        arrRegistration[unitIndex]        = pMesh->registerAnimationPhaseTask( PrepareRecordTask::getPhaseTaskTable(), arrTask[unitIndex] );
        pFirst                            = pFirst != nullptr ? pFirst : pMesh;
    }
    SW_EXPECT_TRUE( pFirst->beginAnimationFrame( 1.0f / 60.0f, 1, 1 ) );
    SW_EXPECT_TRUE( listPrepared.empty() );

    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_EQUAL( kUnitCount, static_cast<uint32>( listPrepared.size() ) );
    const vector<const SkeletalMeshComponent*> listFirstFrame = listPrepared;
    listPrepared.clear();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( listPrepared == listFirstFrame );
    for ( Subscription& registration : arrRegistration )
    {
        registration.reset();
    }
}

/**
 * @brief [AnimationVisibilityTickTest] 직렬 준비는 할 일이 있다고 답한 프레임에만 불린다
 * @details 변이: 시작 워커가 훅이 이어졌는지만 보면(예전 모양) 할 일 없는 유닛도 프레임마다 게임 스레드가 부른다.
 */
SW_TEST_CASE( AnimationVisibilityTickTest, PrepareRunsOnlyWhenPrepareNeeded )
{
    using namespace AnimationVisibilityTickTestInternal;
    constexpr GameSeconds        kFrame{ 1.0f / 60.0f };
    GameObjectManager            manager;
    SkeletalMeshComponent* const pMesh = manager.createGameObject( hashed_string( "Optional" ) )->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( makeArmSkeleton() );
    OptionalPrepareTask task;
    const Subscription  registration = pMesh->registerAnimationPhaseTask( OptionalPrepareTask::getPhaseTaskTable(), task );
    manager.beginPlay();

    manager.update( kFrame );
    manager.update( kFrame );
    SW_EXPECT_EQUAL( 0u, task._prepareCount );
    task._bPrepareNeeded = true;
    manager.update( kFrame );
    SW_EXPECT_EQUAL( 1u, task._prepareCount );
}

/**
 * @brief [AnimationVisibilityTickTest] 준비할 유닛과 아닌 유닛이 섞여도 시간 단계는 프레임마다 유닛마다 한 번이고, 준비할 유닛은 준비한 뒤에 돈다
 * @details 변이: 시작 워커가 준비할 유닛의 시간 단계까지 돌리면 지난 프레임의 입력을 읽거나 두 번 돌고, 준비 뒤의 시간 단계를 빼면 그 유닛의 시각이 멈춘다.
 */
SW_TEST_CASE( AnimationVisibilityTickTest, TimePhaseRunsOnceAndAfterPrepare )
{
    using namespace AnimationVisibilityTickTestInternal;
    constexpr uint32  kUnitCount  = 8;
    constexpr uint32  kFrameCount = 3;
    TimeOrderTask     arrTask[kUnitCount];
    GameObjectManager manager;
    Subscription      arrRegistration[kUnitCount];
    for ( uint32 unitIndex = 0; unitIndex < kUnitCount; ++unitIndex )
    {
        SkeletalMeshComponent* const pMesh = manager.createGameObject( hashed_string( "Unit" ) )->addComponent<SkeletalMeshComponent>();
        SW_REQUIRE_NOT_NULL( pMesh );
        pMesh->setSkeleton( makeArmSkeleton() );
        arrTask[unitIndex]._bPrepareNeeded = unitIndex % 3u == 0u;
        arrRegistration[unitIndex]         = pMesh->registerAnimationPhaseTask( TimeOrderTask::getPhaseTaskTable(), arrTask[unitIndex] );
    }
    manager.beginPlay();
    for ( uint32 frameIndex = 0; frameIndex < kFrameCount; ++frameIndex )
    {
        manager.update( GameSeconds{ 1.0f / 60.0f } );
    }
    for ( const TimeOrderTask& task : arrTask )
    {
        SW_EXPECT_EQUAL( kFrameCount, task._timeCount );
        SW_EXPECT_EQUAL( task._bPrepareNeeded ? kFrameCount : 0u, task._timeAfterPrepareCount );
    }
}

/**
 * @brief [AnimationVisibilityTickTest] 포즈를 만들지 않는 프레임은 포즈 단계를 건너뛰어도 캡처와 마무리는 그대로 불린다
 * @details 변이: 건너뛰는 유닛의 캡처까지 빼면 화면 밖 애니메이터의 재생 상태가 멈추고, 마무리를 빼면 화면 밖 유닛의 루트 이동이 멈춘다.
 */
SW_TEST_CASE( AnimationVisibilityTickTest, SkippedPoseStillCapturesAndFinishes )
{
    using namespace AnimationVisibilityTickTestInternal;
    constexpr GameSeconds        kFrame{ 1.0f / 60.0f };
    GameObjectManager            manager;
    SkeletalMeshComponent* const pMesh = manager.createGameObject( hashed_string( "Offscreen" ) )->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( makeArmSkeleton() );
    pMesh->applyAnimationLOD( AnimationLODState::makeState( makeSettings(), 0.0f, false, nullptr ) );
    ScriptedSwingTask  swingTask;
    TipCaptureTask     captureTask;
    const Subscription swingRegistration   = pMesh->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), swingTask );
    const Subscription captureRegistration = pMesh->registerAnimationPhaseTask( TipCaptureTask::getPhaseTaskTable(), captureTask );
    manager.beginPlay();

    manager.update( kFrame ); // 첫 프레임은 `_bPoseDirty` 라 화면 밖에서도 만든다
    manager.update( kFrame );
    SW_EXPECT_FALSE( pMesh->isPoseNeededThisFrame() );
    SW_EXPECT_EQUAL( 2u, captureTask._captureCount );
    SW_EXPECT_NEAR( 1.5f * 2.0f / 60.0f, swingTask.getRootTravel(), 1e-5f );
}

/** @brief [AnimationVisibilityTickTest] 화면에 다시 들어온 프레임은 갱신 주기 차례가 아니어도 포즈를 만든다 — 아니면 차례가 올 때까지 나가기 전 포즈로 보이다가 튄다 */
SW_TEST_CASE( AnimationVisibilityTickTest, ReenteringViewBuildsPoseBeforeItsTurn )
{
    using namespace AnimationVisibilityTickTestInternal;
    const AnimationLODSettings settings = makeSettings();
    GameObjectManager          manager;
    GameObject*                pObject = manager.createGameObject( hashed_string( "Returning" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent* pMesh = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( makeArmSkeleton() );
    ScriptedSwingTask  task;
    const Subscription registration = pMesh->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), task );
    const float32      deltaSeconds = 1.0f / 60.0f;

    pMesh->applyAnimationLOD( AnimationLODState::makeState( settings, 0.0f, false, nullptr ) );
    runFrame( *pMesh, deltaSeconds, 1 ); // 첫 프레임은 `_bPoseDirty` 라 만든다
    runFrame( *pMesh, deltaSeconds, 2 );
    SW_EXPECT_FALSE( pMesh->isPoseNeededThisFrame() );

    // 화면 크기 0.03 은 8 프레임 주기다. 11 번 프레임은 차례가 아니지만 방금 들어왔으니 만든다.
    pMesh->applyAnimationLOD( AnimationLODState::makeState( settings, 0.03f, true, nullptr ) );
    runFrame( *pMesh, deltaSeconds, 11 );
    SW_EXPECT_TRUE( pMesh->isPoseNeededThisFrame() );
    runFrame( *pMesh, deltaSeconds, 12 );
    SW_EXPECT_FALSE( pMesh->isPoseNeededThisFrame() ); // 그 뒤에는 주기를 따른다
}

/** @brief [AnimationVisibilityTickTest] 화면 크기가 커져 갱신 주기가 짧아진 프레임(카메라 컷 · 빠른 접근)은 차례가 아니어도 포즈를 만든다 */
SW_TEST_CASE( AnimationVisibilityTickTest, RaisedRateBuildsPoseBeforeItsTurn )
{
    using namespace AnimationVisibilityTickTestInternal;
    const AnimationLODSettings settings = makeSettings();
    GameObjectManager          manager;
    GameObject*                pObject = manager.createGameObject( hashed_string( "Approaching" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent* pMesh = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( makeArmSkeleton() );
    ScriptedSwingTask  task;
    const Subscription registration = pMesh->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), task );
    const float32      deltaSeconds = 1.0f / 60.0f;

    pMesh->applyAnimationLOD( AnimationLODState::makeState( settings, 0.03f, true, nullptr ) ); // 8 프레임 주기
    runFrame( *pMesh, deltaSeconds, 1 );
    runFrame( *pMesh, deltaSeconds, 2 );
    SW_EXPECT_FALSE( pMesh->isPoseNeededThisFrame() );

    // 화면 크기 0.11 은 2 프레임 주기다. 3 번 프레임은 차례가 아니지만 주기가 짧아졌으니 만든다.
    pMesh->applyAnimationLOD( AnimationLODState::makeState( settings, 0.11f, true, nullptr ) );
    runFrame( *pMesh, deltaSeconds, 3 );
    SW_EXPECT_TRUE( pMesh->isPoseNeededThisFrame() );
    runFrame( *pMesh, deltaSeconds, 5 );
    SW_EXPECT_FALSE( pMesh->isPoseNeededThisFrame() ); // 그 뒤에는 주기를 따른다
}

/** @brief [AnimationVisibilityTickTest] `PostProcess` 에서 쓴 포즈는 모델 공간에 닿고, 쓰지 않은 프레임은 `BasePose` 의 것이 남으며, 단계 함수 없는 작업의 캡처는 그 결과를 읽는다 */
SW_TEST_CASE( AnimationVisibilityTickTest, PostProcessWriteReachesModelSpaceAndCapture )
{
    using namespace AnimationVisibilityTickTestInternal;
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Lifted" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent* pMesh = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( makeArmSkeleton() );
    TipLiftTask        liftTask;
    TipCaptureTask     captureTask;
    const Subscription liftRegistration    = pMesh->registerAnimationPhaseTask( TipLiftTask::getPhaseTaskTable(), liftTask );
    const Subscription captureRegistration = pMesh->registerAnimationPhaseTask( TipCaptureTask::getPhaseTaskTable(), captureTask );

    runFrame( *pMesh, 1.0f / 60.0f, 1 );
    pMesh->captureAnimationResult();
    SW_EXPECT_NEAR( 3.0f, captureTask._tipHeight, 1e-4f ); // root 0 + arm 1 + tip (1 + 1)

    liftTask._bWrite = false;
    runFrame( *pMesh, 1.0f / 60.0f, 2 );
    pMesh->captureAnimationResult();
    SW_EXPECT_NEAR( 2.0f, captureTask._tipHeight, 1e-4f );
}

/**
 * @brief [AnimationVisibilityTickTest] 리더와 같은 스켈레톤의 따르는 유닛은 리더의 최종 모델 공간(후처리까지)을 받고, 제 작업이 포즈를 쓰면 제 포즈로 다시 구한다
 * @details 변이: 리더의 `BasePose` 모델 공간을 받으면 칼끝이 후처리 전 높이로 남고, 제 작업이 쓴 유닛까지 리더 것을 받으면 올린 루트가 사라진다.
 *          내용 토큰이 다른 스켈레톤(본 이름만 같다)은 본 이름 표로 옮겨 같은 모델 공간이 된다.
 */
SW_TEST_CASE( AnimationVisibilityTickTest, FollowerOfSameSkeletonTakesLeaderFinalModelSpace )
{
    using namespace AnimationVisibilityTickTestInternal;
    constexpr uint32           kUnitCount = 4;
    const shared_ptr<Skeleton> skeleton   = makeArmSkeleton();
    GameObjectManager          manager;
    SkeletalMeshComponent*     arrMesh[kUnitCount]{};
    const utf8* const          arrName[kUnitCount]{ "Body", "Part", "RaisedPart", "VariantPart" };
    for ( uint32 index = 0; index < kUnitCount; ++index )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( arrName[index] ) );
        SW_REQUIRE_NOT_NULL( pObject );
        arrMesh[index] = pObject->addComponent<SkeletalMeshComponent>();
        SW_REQUIRE_NOT_NULL( arrMesh[index] );
        arrMesh[index]->setSkeleton( index == 3 ? makeArmSkeleton() : skeleton ); // 마지막은 본 이름만 같고 내용 토큰이 다르다
    }
    ScriptedSwingTask  swingTask; // 몸: `BasePose` 에서 팔을 돌린다
    TipLiftTask        liftTask;  // 몸: `PostProcess` 에서 칼끝을 올린다 — 따르는 유닛은 이 최종 포즈를 받는다
    RootRaiseTask      raiseTask; // 따르는 유닛 하나는 받은 포즈 위에 제 포즈를 쓴다
    const Subscription swingRegistration = arrMesh[0]->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), swingTask );
    const Subscription liftRegistration  = arrMesh[0]->registerAnimationPhaseTask( TipLiftTask::getPhaseTaskTable(), liftTask );
    const Subscription raiseRegistration = arrMesh[2]->registerAnimationPhaseTask( RootRaiseTask::getPhaseTaskTable(), raiseTask );
    for ( uint32 index = 1; index < kUnitCount; ++index )
    {
        arrMesh[index]->setLeaderPose( arrMesh[0] );
    }
    manager.beginPlay();
    for ( uint32 frame = 0; frame < 3; ++frame )
    {
        manager.update( GameSeconds{ 1.0f / 60.0f } );
    }

    const vector<float4x4>& listBody = arrMesh[0]->getModelSpaceTransforms();
    SW_REQUIRE_EQUAL( size_t( 3 ), listBody.size() );
    const float3 bodyTip = listBody[ScriptedSwingTask::kTipBone].getTranslation();
    SW_EXPECT_TRUE( MathUtil::abs( bodyTip._x ) > 1e-3f ); // 팔이 돌았다 — 레퍼런스 포즈와 구별된다
    const uint32 arrPlainFollower[]{ 1u, 3u };
    for ( const uint32 index : arrPlainFollower )
    {
        const vector<float4x4>& listPart = arrMesh[index]->getModelSpaceTransforms();
        SW_REQUIRE_EQUAL( listBody.size(), listPart.size() );
        for ( size_t boneIndex = 0; boneIndex < listBody.size(); ++boneIndex )
        {
            SW_EXPECT_TRUE( ( listBody[boneIndex].getTranslation() - listPart[boneIndex].getTranslation() ).getLength() < 1e-5f );
        }
    }
    const vector<float4x4>& listRaised = arrMesh[2]->getModelSpaceTransforms();
    SW_REQUIRE_EQUAL( listBody.size(), listRaised.size() );
    SW_EXPECT_NEAR( listBody[0].getTranslation()._y + RootRaiseTask::kRaise, listRaised[0].getTranslation()._y, 1e-4f );
    SW_EXPECT_NEAR( bodyTip._y + RootRaiseTask::kRaise, listRaised[ScriptedSwingTask::kTipBone].getTranslation()._y, 1e-4f );
}

/**
 * @brief [AnimationVisibilityTickTest] 모델 공간 번호는 본을 다시 구한 때에만 달라진다 — 포즈를 만들지 않는 프레임(화면 밖)은 그대로라 본에서 파생한 값(소켓 부품 자리)을 다시 구하지 않는다
 * @details 변이: 번호를 프레임마다 올리면 화면 밖 유닛의 소켓 부품을 매 프레임 다시 놓고, 평가 밖 포즈 쓰기(`applyExternalPose`)에서 올리지 않으면 소켓이 그 포즈를 따라가지 않는다.
 */
SW_TEST_CASE( AnimationVisibilityTickTest, ModelSpaceRevisionChangesOnlyWhenBonesAreRebuilt )
{
    using namespace AnimationVisibilityTickTestInternal;
    const AnimationLODSettings settings = makeSettings();
    GameObjectManager          manager;
    GameObject*                pObject = manager.createGameObject( hashed_string( "Walker" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent* pMesh = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( makeArmSkeleton() );
    ScriptedSwingTask  task;
    const Subscription registration = pMesh->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), task );
    const float32      deltaSeconds = 1.0f / 60.0f;

    pMesh->applyAnimationLOD( AnimationLODState::makeState( settings, 0.5f, true, nullptr ) );
    runFrame( *pMesh, deltaSeconds, 1 );
    const uint64 firstRevision = pMesh->getModelSpaceRevision();
    runFrame( *pMesh, deltaSeconds, 2 );
    const uint64 visibleRevision = pMesh->getModelSpaceRevision();
    SW_EXPECT_TRUE( visibleRevision != firstRevision ); // 보이는 프레임은 본을 다시 구한다

    pMesh->applyAnimationLOD( AnimationLODState::makeState( settings, 0.0f, false, nullptr ) );
    runFrame( *pMesh, deltaSeconds, 3 );
    runFrame( *pMesh, deltaSeconds, 4 );
    SW_EXPECT_FALSE( pMesh->isPoseNeededThisFrame() );
    SW_EXPECT_EQUAL( visibleRevision, pMesh->getModelSpaceRevision() ); // 화면 밖 — 시간만 흐르고 본은 그대로다

    pMesh->applyExternalPose();
    SW_EXPECT_TRUE( pMesh->getModelSpaceRevision() != visibleRevision ); // 평가 밖에서 고친 포즈도 번호를 올린다
}

/**
 * @brief [AnimationVisibilityTickTest] 보간 주기의 마지막 건너뛴 프레임은 평가한 포즈의 모델 공간을 비트까지 그대로 보이고, 그 앞의 건너뛴 프레임은 아직 섞는 중이다
 * @details 변이: 닿는 프레임을 가중치 1 로 섞어 다시 구하면 nlerp 의 정규화가 회전의 끝 비트를 바꿔 평가 때의 행렬과 달라지고, 닿는 조건을 한 프레임 앞당기면 섞는 중인 프레임이 목표로 튄다.
 */
SW_TEST_CASE( AnimationVisibilityTickTest, LastSkippedFrameShowsEvaluatedModelSpace )
{
    using namespace AnimationVisibilityTickTestInternal;
    constexpr uint64           kDivisor = 4;
    const AnimationLODSettings settings = makeSettings();
    const shared_ptr<Skeleton> skeleton = makeArmSkeleton();
    GameObjectManager          manager;
    GameObject*                pEveryFrame = manager.createGameObject( hashed_string( "EveryFrame" ) );
    GameObject*                pSkipped   = manager.createGameObject( hashed_string( "Skipped" ) );
    SW_REQUIRE_NOT_NULL( pEveryFrame );
    SW_REQUIRE_NOT_NULL( pSkipped );
    SkeletalMeshComponent* pEveryFrameMesh = pEveryFrame->addComponent<SkeletalMeshComponent>();
    SkeletalMeshComponent* pSkippedMesh   = pSkipped->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pEveryFrameMesh );
    SW_REQUIRE_NOT_NULL( pSkippedMesh );
    pEveryFrameMesh->setSkeleton( skeleton );
    pSkippedMesh->setSkeleton( skeleton );
    ScriptedSwingTask  everyFrameTask; // 두 작업은 같은 시간으로 흘러 같은 프레임에 같은 포즈를 낸다
    ScriptedSwingTask  skippedTask;
    const Subscription everyFrameRegistration = pEveryFrameMesh->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), everyFrameTask );
    const Subscription skippedRegistration   = pSkippedMesh->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), skippedTask );
    pEveryFrameMesh->applyAnimationLOD( AnimationLODState::makeState( settings, 0.5f, true, nullptr ) ); // 매 프레임 평가 — 프레임마다 그 포즈의 모델 공간을 낸다
    pSkippedMesh->applyAnimationLOD( AnimationLODState::makeState( settings, 0.05f, true, nullptr ) ); // 4 프레임 주기 · 보간

    const float32            deltaSeconds = 1.0f / 60.0f;
    vector<vector<float4x4>> listFrameModel; // [프레임 - 1] = 그 프레임에 평가한 포즈의 모델 공간
    uint64                   evaluatedFrame = 0;
    uint32                   reachedCount   = 0;
    uint32                   blendingCount  = 0;
    for ( uint64 frameIndex = 1; frameIndex <= 48; ++frameIndex )
    {
        runFrame( *pEveryFrameMesh, deltaSeconds, frameIndex );
        runFrame( *pSkippedMesh, deltaSeconds, frameIndex );
        listFrameModel.push_back( pEveryFrameMesh->getModelSpaceTransforms() );
        if ( pSkippedMesh->isPoseNeededThisFrame() )
        {
            evaluatedFrame = frameIndex;
            continue;
        }
        SW_REQUIRE_TRUE( evaluatedFrame > 0 ); // 첫 프레임은 `_bPoseDirty` 라 평가한다
        const bool bShowsEvaluated = isSameBits( pSkippedMesh->getModelSpaceTransforms(), listFrameModel[evaluatedFrame - 1] );
        if ( frameIndex - evaluatedFrame == kDivisor - 1 )
        {
            SW_EXPECT_TRUE( bShowsEvaluated );
            ++reachedCount;
        }
        else
        {
            SW_EXPECT_FALSE( bShowsEvaluated );
            ++blendingCount;
        }
    }
    SW_EXPECT_TRUE( reachedCount >= 8 );
    SW_EXPECT_TRUE( blendingCount >= 16 );
}

/**
 * @brief [AnimationVisibilityTickTest] 보간 프레임에 그리기만 하는 유닛은 두 모델 공간을 성분마다 섞고, 본으로 판정하는 유닛은 로컬 포즈를 섞어 지은 모델 공간을 비트까지 그대로 낸다
 * @details 두 유닛의 로컬 포즈는 같다(그리기만 하는 유닛은 읽을 때 채운다). 모델 공간의 차이는 도는 본이 현을 지나는 만큼뿐이다 — 이 팔은 한 주기에 0.48 rad 까지 돌아 칼끝이 0.03 안에 든다.
 *          변이: 판정 유닛까지 행렬로 섞으면 비트가 갈리고, 출발 모델 공간을 잡지 않으면 섞는 프레임이 목표나 옛 출발점으로 튄다. 채울 포즈를 남긴 채 출발점을 새로 잡으면 다음 주기의 로컬 포즈가 갈린다.
 */
SW_TEST_CASE( AnimationVisibilityTickTest, DrawnUnitLerpsModelSpaceAndHitUnitKeepsLocalBlend )
{
    using namespace AnimationVisibilityTickTestInternal;
    constexpr uint32           kDivisor   = 4;
    constexpr uint32           kUnitCount = 3;
    const AnimationLODSettings settings   = makeSettings();
    const shared_ptr<Skeleton> skeleton   = makeArmSkeleton();
    GameObjectManager          manager;
    ScriptedSwingTask          arrTask[kUnitCount]; // 같은 시간으로 흘러 같은 프레임에 같은 포즈를 낸다
    Subscription               arrRegistration[kUnitCount];
    SkeletalMeshComponent*     arrMesh[kUnitCount]{};
    for ( uint32 index = 0; index < kUnitCount; ++index )
    {
        arrMesh[index] = manager.createGameObject( hashed_string( "Unit" ) )->addComponent<SkeletalMeshComponent>();
        SW_REQUIRE_NOT_NULL( arrMesh[index] );
        arrMesh[index]->setSkeleton( skeleton );
        arrRegistration[index] = arrMesh[index]->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), arrTask[index] );
    }
    SkeletalMeshComponent& everyFrame = *arrMesh[0]; // 매 프레임 평가 — 그 프레임에 평가한 포즈를 낸다
    SkeletalMeshComponent& drawn      = *arrMesh[1];
    SkeletalMeshComponent& hitUnit    = *arrMesh[2];
    hitUnit.setVisibilityBasedTickOption( VisibilityBasedAnimationTickOption::AlwaysTickPoseAndRefreshBones );
    hitUnit.restoreUpdatePhase(drawn.getUpdatePhase() );
    everyFrame.applyAnimationLOD( AnimationLODState::makeState( settings, 0.5f, true, nullptr ) );
    drawn.applyAnimationLOD( AnimationLODState::makeState( settings, 0.05f, true, nullptr ) );
    hitUnit.applyAnimationLOD( AnimationLODState::makeState( settings, 0.05f, true, nullptr ) );

    Pose shown; // 로컬 포즈를 섞는 보간의 기댓값
    shown.setToReference( *skeleton );
    Pose             start;
    Pose             target;
    vector<float4x4> listStartModel;
    vector<float4x4> listTargetModel;
    vector<float4x4> listExpected;
    vector<float4x4> listDrawnLocal;
    uint32           skippedCount   = 0;
    uint32           differentCount = 0;
    for ( uint64 frameIndex = 1; frameIndex <= 48; ++frameIndex )
    {
        const vector<float4x4> listPreviousModel = drawn.getModelSpaceTransforms();
        for ( SkeletalMeshComponent* pMesh : arrMesh )
        {
            runFrame( *pMesh, 1.0f / 60.0f, frameIndex );
        }
        SW_REQUIRE_EQUAL( drawn.isPoseNeededThisFrame(), hitUnit.isPoseNeededThisFrame() );
        ++skippedCount;
        if ( drawn.isPoseNeededThisFrame() )
        {
            skippedCount   = 0;
            start          = shown;
            listStartModel = listPreviousModel;
            everyFrame.copyLocalPose( target );
            listTargetModel = everyFrame.getModelSpaceTransforms();
        }
        const float32 weight = static_cast<float32>( skippedCount + 1 ) / static_cast<float32>( kDivisor );
        if ( skippedCount + 1 >= kDivisor )
            shown = target;
        else
            Pose::blend( start, target, weight, shown );
        shown.computeModelSpace( skeleton->getParentIndices(), listExpected );
        SW_EXPECT_TRUE( isSameBits( listExpected, hitUnit.getModelSpaceTransforms() ) );

        Pose drawnPose;
        drawn.copyLocalPose( drawnPose );
        drawnPose.computeModelSpace( skeleton->getParentIndices(), listDrawnLocal );
        SW_EXPECT_TRUE( isSameBits( listExpected, listDrawnLocal ) );

        const vector<float4x4>& listDrawn = drawn.getModelSpaceTransforms();
        SW_REQUIRE_EQUAL( listExpected.size(), listDrawn.size() );
        for ( size_t boneIndex = 0; boneIndex < listDrawn.size(); ++boneIndex )
        {
            const float3 from = listStartModel[boneIndex].getTranslation();
            const float3 to   = listTargetModel[boneIndex].getTranslation();
            SW_EXPECT_TRUE( ( from + ( to - from ) * weight - listDrawn[boneIndex].getTranslation() ).getLength() < 1e-5f );
            SW_EXPECT_NEAR( listStartModel[boneIndex]._11 + ( listTargetModel[boneIndex]._11 - listStartModel[boneIndex]._11 ) * weight, listDrawn[boneIndex]._11, 1e-5f );
            SW_EXPECT_TRUE( ( listExpected[boneIndex].getTranslation() - listDrawn[boneIndex].getTranslation() ).getLength() < 0.03f );
        }
        differentCount += isSameBits( listExpected, listDrawn ) ? 0u : 1u;
    }
    SW_EXPECT_TRUE( differentCount >= 16 ); // 행렬로 섞는 길을 실제로 지났다

    // 읽는 유닛이 생기면 채우지 않은 포즈를 그 자리에서 채운다 — 아니면 아래 유닛이 평가한 포즈를 읽어 한 프레임 튄다.
    drawn.setHasAnimationDependents( true );
    const SkeletalMeshComponent& readOnly = drawn;
    readOnly.getLocalPose().computeModelSpace( skeleton->getParentIndices(), listDrawnLocal );
    SW_EXPECT_TRUE( isSameBits( listExpected, listDrawnLocal ) );
}

/**
 * @brief [AnimationVisibilityTickTest] 두 포즈 사이에 직각을 넘게 돈 본이 있으면 행렬을 섞지 않고 로컬 회전으로 섞는다 — 축 길이가 1 로 남는다
 * @details 변이: 판정 없이 행렬을 섞으면 170 도의 중간에서 축이 0.09 로 줄어 메시가 접힌다.
 */
SW_TEST_CASE( AnimationVisibilityTickTest, WideTurnFallsBackToLocalBlend )
{
    using namespace AnimationVisibilityTickTestInternal;
    const shared_ptr<Skeleton> skeleton = makeArmSkeleton();
    const struct
    {
        float32 _degree;
        bool    _bLerp;
    } arrTurn[] = {
        { 60.0f,  true},
        {170.0f, false}
    };
    for ( const auto& turn : arrTurn )
    {
        Pose start;
        start.setToReference( *skeleton );
        Pose          target = start;
        BoneTransform arm    = skeleton->getBone( 1 )._referencePose;
        arm._rotation        = quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, MathUtil::toRadian( turn._degree ) );
        target.setBoneTransform( 1, arm );
        vector<float4x4> listStartModel;
        vector<float4x4> listTargetModel;
        start.computeModelSpace( skeleton->getParentIndices(), listStartModel );
        target.computeModelSpace( skeleton->getParentIndices(), listTargetModel );

        PoseInterpolation interpolation;
        interpolation.setStart( start, listStartModel );
        SW_REQUIRE_TRUE( interpolation.setTarget( target, listTargetModel ) );
        interpolation.skipFrame(); // 주기 4 의 한가운데
        Pose             pose = target;
        vector<float4x4> listModel;
        interpolation.compute( skeleton->getParentIndices(), 4, false, pose, listModel );
        SW_EXPECT_EQUAL( turn._bLerp, interpolation.isLocalPoseSkipped() );
        SW_REQUIRE_EQUAL( size_t( 3 ), listModel.size() );
        const float32 axisLength = float3{ listModel[1]._11, listModel[1]._12, listModel[1]._13 }.getLength();
        SW_EXPECT_NEAR( turn._bLerp ? MathUtil::cos( MathUtil::toRadian( turn._degree * 0.5f ) ) : 1.0f, axisLength, 1e-4f );
    }
}

/**
 * @brief [AnimationVisibilityTickTest] 준비할 것이 있는 유닛과 없는 유닛이 섞여도 준비는 있는 유닛만 등록 차례대로 불린다
 * @details 변이: 준비 순회가 고른 유닛 목록의 칸을 비트 배열의 칸으로 읽으면 엉뚱한 유닛이 불린다.
 */
SW_TEST_CASE( AnimationVisibilityTickTest, MixedUnitsPrepareOnlyThoseThatNeedIt )
{
    using namespace AnimationVisibilityTickTestInternal;
    constexpr uint32                     kUnitCount = 6;
    vector<const SkeletalMeshComponent*> listPrepared;
    vector<const SkeletalMeshComponent*> listExpected;
    PrepareRecordTask                    arrRecordTask[kUnitCount];
    OptionalPrepareTask                  arrIdleTask[kUnitCount];
    Subscription                         arrRegistration[kUnitCount];
    GameObjectManager                    manager;
    for ( uint32 index = 0; index < kUnitCount; ++index )
    {
        SkeletalMeshComponent* const pMesh = manager.createGameObject( hashed_string( "Unit" ) )->addComponent<SkeletalMeshComponent>();
        SW_REQUIRE_NOT_NULL( pMesh );
        pMesh->setSkeleton( makeArmSkeleton() );
        arrRecordTask[index]._pListPrepared = &listPrepared;
        if ( index % 3 == 0 )
            continue; // 작업이 없다 — 첫 프레임 뒤로는 쉰다
        if ( index % 3 == 1 )
        {
            arrRegistration[index] = pMesh->registerAnimationPhaseTask( OptionalPrepareTask::getPhaseTaskTable(), arrIdleTask[index] );
            continue;
        }
        arrRegistration[index] = pMesh->registerAnimationPhaseTask( PrepareRecordTask::getPhaseTaskTable(), arrRecordTask[index] );
        listExpected.push_back( pMesh );
    }
    manager.beginPlay();
    for ( uint32 frame = 0; frame < 3; ++frame )
    {
        listPrepared.clear();
        manager.update( GameSeconds{ 1.0f / 60.0f } );
        SW_EXPECT_TRUE( listPrepared == listExpected );
    }
    for ( const OptionalPrepareTask& task : arrIdleTask )
    {
        SW_EXPECT_EQUAL( 0u, task._prepareCount );
    }
}

/**
 * @brief [AnimationVisibilityTickTest] 시계가 다른 유닛이 이웃해도 저마다 제 시계의 시간으로 간다
 * @details 변이: 시작 워커가 앞 유닛의 시계 값을 시계가 바뀐 뒤에도 쓰면 셋의 루트 이동이 같아진다.
 */
SW_TEST_CASE( AnimationVisibilityTickTest, NeighborUnitsKeepTheirOwnClock )
{
    using namespace AnimationVisibilityTickTestInternal;
    constexpr uint32  kUnitCount = 3;
    ScriptedSwingTask arrTask[kUnitCount];
    Subscription      arrRegistration[kUnitCount];
    GameObjectManager manager;
    const uint16      fastClock = manager.getTimeClocks().addClock( SceneTimeClocks::kDefaultGroupClock );
    SW_REQUIRE_TRUE( manager.getTimeClocks().setScale( fastClock, 4.0f ) );
    for ( uint32 index = 0; index < kUnitCount; ++index )
    {
        GameObject* const            pObject = manager.createGameObject( hashed_string( "Unit" ) );
        SkeletalMeshComponent* const pMesh   = pObject->addComponent<SkeletalMeshComponent>();
        SW_REQUIRE_NOT_NULL( pMesh );
        pMesh->setSkeleton( makeArmSkeleton() );
        arrRegistration[index] = pMesh->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), arrTask[index] );
        if ( index == 1 )
            pObject->setTimeClock( fastClock );
    }
    manager.beginPlay();
    manager.update( GameSeconds{ 0.1f } );
    SW_EXPECT_NEAR( 0.15f, arrTask[0].getRootTravel(), 1e-5f );
    SW_EXPECT_NEAR( 0.6f, arrTask[1].getRootTravel(), 1e-5f );
    SW_EXPECT_NEAR( 0.15f, arrTask[2].getRootTravel(), 1e-5f );
}

/**
 * @brief [AnimationVisibilityTickTest] 직렬 마무리는 마무리할 일이 있다고 답한 유닛만 부른다 — 묻는 훅이 없는 작업은 늘 불린다
 * @details 변이: 워커가 적은 칸을 보지 않으면 없다고 답한 프레임에도 불리고, 칸을 유닛과 어긋나게 읽으면 늘 불려야 하는 유닛의 루트 이동이 빠진다.
 */
SW_TEST_CASE( AnimationVisibilityTickTest, FinishRunsOnlyWhenFinishNeeded )
{
    using namespace AnimationVisibilityTickTestInternal;
    constexpr GameSeconds kFrame{ 1.0f / 60.0f };
    GameObjectManager     manager;
    GameObject*           pOptional = manager.createGameObject( hashed_string( "Optional" ) );
    GameObject*           pAlways   = manager.createGameObject( hashed_string( "Always" ) );
    SW_REQUIRE_NOT_NULL( pOptional );
    SW_REQUIRE_NOT_NULL( pAlways );
    SkeletalMeshComponent* pOptionalMesh = pOptional->addComponent<SkeletalMeshComponent>();
    SkeletalMeshComponent* pAlwaysMesh   = pAlways->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pOptionalMesh );
    SW_REQUIRE_NOT_NULL( pAlwaysMesh );
    pOptionalMesh->setSkeleton( makeArmSkeleton() );
    pAlwaysMesh->setSkeleton( makeArmSkeleton() );
    OptionalFinishTask optionalTask;
    ScriptedSwingTask  alwaysTask; // 묻는 훅이 없다 — 프레임마다 마무리가 루트 이동을 더한다
    const Subscription optionalRegistration = pOptionalMesh->registerAnimationPhaseTask( OptionalFinishTask::getPhaseTaskTable(), optionalTask );
    const Subscription alwaysRegistration   = pAlwaysMesh->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), alwaysTask );
    manager.beginPlay();

    manager.update( kFrame );
    manager.update( kFrame );
    SW_EXPECT_EQUAL( 0u, optionalTask._finishCount );
    optionalTask._bFinishNeeded = true;
    manager.update( kFrame );
    SW_EXPECT_EQUAL( 1u, optionalTask._finishCount );
    SW_EXPECT_NEAR( 1.5f * 3.0f / 60.0f, alwaysTask.getRootTravel(), 1e-5f );
}

/**
 * @brief [AnimationVisibilityTickTest] 포즈를 만들 유닛이 넉넉하면 포즈 단계는 첫 성분을 혼자 돌며 재지 않고 바로 나눈다. 몇 안 되거나 포즈를 건너뛰는 프레임은 잰다
 * @details 변이: 늘 `byCost` 로 부르면 게임 스레드가 첫 유닛(8~60 us)을 혼자 도는 동안 워커가 놀아 첫 단언이 진다. 유닛 수만 보고 나누면 화면 밖 프레임까지 워커를 깨워 마지막 단언이 진다.
 */
SW_TEST_CASE( AnimationVisibilityTickTest, EnoughPosesSplitWithoutProbing )
{
    using namespace AnimationVisibilityTickTestInternal;
    // 포즈 단계만 개수로 나눈다(시작 · 시간 단계는 `byCost`) — 개수로 나눈 호출의 수를 센다. 훅은 함수 포인터라 정적 칸으로 받는다.
    static uint32 s_directSplitCount = 0;
    const auto    countDirectSplits  = []( uint32 unitCount, bool bVisible )
    {
        GameObjectManager         manager;
        vector<ScriptedSwingTask> listTask( unitCount );
        vector<Subscription>      listRegistration;
        for ( ScriptedSwingTask& task : listTask )
        {
            SkeletalMeshComponent* const pMesh = manager.createGameObject( hashed_string( "Unit" ) )->addComponent<SkeletalMeshComponent>();
            pMesh->setSkeleton( makeArmSkeleton() );
            pMesh->applyAnimationLOD( AnimationLODState::makeState( makeSettings(), bVisible ? 0.5f : 0.0f, bVisible, nullptr ) );
            listRegistration.push_back( pMesh->registerAnimationPhaseTask( ScriptedSwingTask::getPhaseTaskTable(), task ) );
        }
        manager.beginPlay();
        AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
        animation.update( GameSeconds{ 1.0f / 60.0f } ); // 첫 프레임은 `_bPoseDirty` 라 화면 밖 유닛도 포즈를 만든다
        const ScopedParallelForWrapper wrapper{ []( TaskSubsystem* pTasks, uint32 count, const ParallelSchedule& schedule, const ParallelBlockDelegate& body )
        {
            s_directSplitCount += schedule._split == ParallelSchedule::Split::BelowCount ? 1u : 0u;
            TaskSubsystem::parallelFor( pTasks, count, schedule, body );
        } };
        s_directSplitCount = 0;
        animation.update( GameSeconds{ 1.0f / 60.0f } );
        return s_directSplitCount;
    };
    SW_EXPECT_EQUAL( 1u, countDirectSplits( 8, true ) );
    SW_EXPECT_EQUAL( 0u, countDirectSplits( 2, true ) );
    SW_EXPECT_EQUAL( 0u, countDirectSplits( 8, false ) );
}

SW_TEST_FILE_END()
