// AnimationPoseValidatorTest — 포즈 검사의 개발 구현이 런타임의 표(`DevCallTable::_animationPose`)에 걸려 있고, 실제 유닛의 단계가 그것을 부르는지(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationPhaseTask.h"
#include "Engine/Animation/Scene/IAnimationPoseValidator.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/DevCallTable.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

#include "Core/Container/EnumArray.h"

#include <cmath>
#include <limits>

SW_TEST_FILE_BEGIN( TestAnimationPoseValidator )

using namespace sw;

namespace AnimationPoseValidatorTestInternal
{
    constexpr uint32 kBoneCount = 21; ///< 유닛의 본 수. 지문의 레인 묶음(실수 16 개)을 채우고 꼬리도 남는 수다

    /** @brief `BasePose` 에서 본 `_bone` 의 높이를 `_height` 로 쓰는 작업입니다. 포즈 접근 선언은 `_access` 그대로 답합니다(거짓 선언을 흉내 낸다). */
    class RootHeightTask final
    {
    public:
        uint32              _bone{ 0 };
        float32             _height{ 0.0f };
        AnimationPoseAccess _access{ AnimationPoseAccess::Writes };

        static const AnimationPhaseTaskTable& getPhaseTaskTable()
        {
            static constexpr AnimationPhaseTaskTable kPhaseTask =
                AnimationPhaseTaskTable::make<&RootHeightTask::isAnimationActive, &RootHeightTask::getPoseAccess, &RootHeightTask::runAnimationPhase>();
            return kPhaseTask;
        }

        bool                isAnimationActive() const { return true; }
        AnimationPoseAccess getPoseAccess() const { return _access; }
        void                runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& )
        {
            if ( phase != AnimationPhase::BasePose )
                return;
            BoneTransform transform{};
            transform._translation = float3{ 0.0f, _height, 0.0f };
            skeletalMesh.getLocalPose().setBoneTransform( _bone, transform );
        }
    };

    /** @brief 이름이 @p name 이고 본이 `kBoneCount` 개(모두 단위 변환)인 유닛을 만들어 @p task 로 한 프레임 돌립니다. */
    void runOneFrame( const utf8* pName, RootHeightTask& task )
    {
        GameObjectManager            manager;
        GameObject* const            pObject = manager.createGameObject( hashed_string( pName ) );
        SkeletalMeshComponent* const pMesh   = pObject != nullptr ? pObject->addComponent<SkeletalMeshComponent>() : nullptr;
        SW_EXPECT_NOT_NULL( pMesh );
        if ( pMesh == nullptr )
            return;
        const shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
        for ( uint32 bone = 0; bone < kBoneCount; ++bone )
        {
            const utf8 arrName[] = { static_cast<utf8>( 'a' + bone ), '\0' };
            SW_EXPECT_TRUE( skeleton->addBone( hashed_string( arrName ), static_cast<int32>( bone ) - 1, BoneTransform{} ).has_value() );
        }
        pMesh->setSkeleton( skeleton );
        const Subscription registration = pMesh->registerAnimationPhaseTask( RootHeightTask::getPhaseTaskTable(), task );
        const bool         bStarted     = pMesh->beginAnimationFrame( 1.0f / 60.0f, 1, 1 );
        SW_EXPECT_TRUE( bStarted );
        if ( bStarted == false )
            return;
        pMesh->prepareAnimationTasks();
        for ( const AnimationPhase phase : EnumRange<AnimationPhase>{} )
        {
            pMesh->runAnimationPhase( phase );
        }
        pMesh->finishAnimationFrame();
    }

    using AnimationPoseRegistration = DevCallRegistration<&DevCallTable::_animationPose>;
    using AnimationPoseSuspension   = decltype( DevCallTable::_animationPose )::Suspension;

    /** @brief 끝난 작업을 세기만 합니다. */
    class CountingPoseValidator final : public IAnimationPoseValidator
    {
    public:
        mutable uint32 _finishedCount{ 0 };

        void onTaskStarted( const AnimationPhaseTask&, const Pose&, const vector<float32>& ) const override {}
        void onTaskFinished( AnimationPhase, const Pose&, const vector<float32>& ) const override { ++_finishedCount; }
        void onPoseReady( const SkeletalMeshComponent&, const Pose&, const utf8* ) const override {}
        void onSkinPaletteReady( const SkeletalMeshComponent&, const vector<float4x4>& ) const override {}
    };

    /** @brief 런타임이 하는 꼴로 한 번 부릅니다. 인자를 계산했으면 @p inoutArgumentCount 가 는다. */
    void callOnce( uint32& inoutArgumentCount )
    {
        const Pose            pose;
        const vector<float32> listMorphWeight;
        const auto            countArgument = [&inoutArgumentCount, &listMorphWeight]() -> const vector<float32>&
        {
            ++inoutArgumentCount;
            return listMorphWeight;
        };
        SW_DEV_CALL( _animationPose, onTaskFinished( AnimationPhase::BasePose, pose, countArgument() ) );
    }
} // namespace AnimationPoseValidatorTestInternal

using namespace AnimationPoseValidatorTestInternal;

/**
 * @brief [AnimationPoseValidatorTest] 작업이 NaN 을 쓴 유닛은 본 이름과 함께 오류를 남긴다. 검사가 꺼진 구성에서는 구현이 걸리지 않는다
 * @details 변이: 등록 줄이나 `runAnimationPhase` 의 `SW_DEV_CALL` 을 빼면 기대한 로그가 나오지 않아 진다.
 */
SW_TEST_CASE( AnimationPoseValidatorTest, UnitReportsNonFinitePose )
{
    SW_EXPECT_EQUAL( build::kDoChecks, DevCallTable::s_table._animationPose.get() != nullptr );
    if constexpr ( build::kDoChecks )
        SW_EXPECT_LOG( "SkeletalMeshComponent.NonFinitePose" );
    RootHeightTask task;
    task._height = std::numeric_limits<float32>::quiet_NaN();
    runOneFrame( "NonFinitePoseUnit", task );
}

/** @brief [AnimationPoseValidatorTest] 읽기만 한다고 선언한 작업이 포즈를 쓰면 단언 하나, 쓴다고 선언한 같은 작업은 조용하다 */
SW_TEST_CASE( AnimationPoseValidatorTest, ReadOnlyTaskThatWritesAsserts )
{
    RootHeightTask task;
    task._height = 1.0f;
    {
        const test::ScopedAssertCapture capture;
        runOneFrame( "WritingUnit", task );
        SW_EXPECT_EQUAL( 0u, capture.getCount() );
    }
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    task._access = AnimationPoseAccess::ReadsOnly;
    const test::ScopedAssertCapture capture;
    runOneFrame( "ReadOnlyUnit", task );
    SW_EXPECT_EQUAL( test::ScopedAssertCapture::kAssertsAreActive ? 1u : 0u, capture.getCount() );
}

/** @brief [AnimationPoseValidatorTest] 읽기 작업이 어느 본이든 비트 하나(0 을 -0 으로)만 바꿔도 쓰기로 잡는다. 같은 비트를 다시 쓰면 조용하다 */
SW_TEST_CASE( AnimationPoseValidatorTest, SingleBitWriteOfAnyBoneIsCaught )
{
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    RootHeightTask task;
    task._access = AnimationPoseAccess::ReadsOnly;
    for ( uint32 bone = 0; bone < kBoneCount; ++bone )
    {
        task._bone = bone;
        for ( const float32 height : { 0.0f, -0.0f } )
        {
            task._height        = height;
            const bool bChanged = std::signbit( height );
            const test::ScopedAssertCapture capture;
            runOneFrame( "OneBitUnit", task );
            SW_EXPECT_EQUAL( bChanged && test::ScopedAssertCapture::kAssertsAreActive ? 1u : 0u, capture.getCount() );
        }
    }
}

/** @brief [AnimationPoseValidatorTest] 시작을 받지 못한 끝은 견주지 않는다(작업이 도는 사이에 구현이 걸린 경우) */
SW_TEST_CASE( AnimationPoseValidatorTest, FinishWithoutStartIsIgnored )
{
    Pose pose;
    pose.resize( 1 );
    const test::ScopedAssertCapture capture;
    SW_DEV_CALL( _animationPose, onTaskFinished( AnimationPhase::BasePose, pose, vector<float32>{} ) );
    SW_EXPECT_EQUAL( 0u, capture.getCount() );
}

/** @brief [AnimationPoseValidatorTest] `SW_DEV_CALL` 은 걸린 구현이 없으면 인자도 계산하지 않고, 건 동안만 구현을 부르고, 구독이 풀리면 대상이 빈다 */
SW_TEST_CASE( AnimationPoseValidatorTest, CallReachesImplementationOnlyWhileBound )
{
    const AnimationPoseSuspension suspension{ DevCallTable::s_table._animationPose }; // DevTools 가 건 구현을 잠깐 뗀다
    uint32                        argumentCount = 0;
    callOnce( argumentCount );
    SW_EXPECT_EQUAL( 0u, argumentCount );

    const CountingPoseValidator validator;
    {
        const AnimationPoseRegistration::AutoRegister autoRegister{ &validator };
        callOnce( argumentCount );
        SW_EXPECT_EQUAL( 1u, argumentCount );
        SW_EXPECT_EQUAL( 1u, validator._finishedCount );
    }
    callOnce( argumentCount );
    SW_EXPECT_EQUAL( 1u, argumentCount );
    SW_EXPECT_EQUAL( 1u, validator._finishedCount );
}

/** @brief [AnimationPoseValidatorTest] 이미 걸린 대상에 거는 둘째 구현은 오류를 남기고 거절되며 먼저 건 것이 남는다 */
SW_TEST_CASE( AnimationPoseValidatorTest, SecondImplementationIsRejected )
{
    const AnimationPoseSuspension suspension{ DevCallTable::s_table._animationPose };
    const CountingPoseValidator   first;
    const CountingPoseValidator   second;
    const Subscription            firstSubscription = AnimationPoseRegistration::subscribe( &first );
    SW_REQUIRE_TRUE( firstSubscription.isActive() );
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    const Subscription secondSubscription = AnimationPoseRegistration::subscribe( &second );
    SW_EXPECT_FALSE( secondSubscription.isActive() );
    SW_EXPECT_TRUE( DevCallTable::s_table._animationPose.get() == &first );
}

SW_TEST_FILE_END()
