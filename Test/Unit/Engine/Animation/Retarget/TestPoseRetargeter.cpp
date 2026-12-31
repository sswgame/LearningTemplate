// PoseRetargeterTest — 본 수가 다른 사슬의 짝짓기: 대상 본은 사슬을 따라 잰 길이 비율이 가장 가까운 원본 본을 받는다(본 순번 비율이 아니다).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Component/PoseRetargetComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Retarget/PoseRetargeter.h"
#include "Engine/Animation/Retarget/RetargetProfile.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/TestPlayable.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPoseRetargeter )

using namespace sw;

namespace
{
    /** @struct PoseRetargetComponentTestAccess @brief `PoseRetargetComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PoseRetargetComponentTestAccess
    {
        static constexpr const utf8* kSetSource = "setSource";
        static constexpr const utf8* kRunAnimationPhase = "runAnimationPhase";
        static constexpr const utf8* kFinishAnimationFrame = "finishAnimationFrame";

        static void setSource( PoseRetargetComponent& self, SkeletalMeshComponent* pSource ) { test::ReflectedMethod<void( SkeletalMeshComponent* )>::call( self, kSetSource, pSource ); }
        static void runAnimationPhase( PoseRetargetComponent& self, AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context ) { test::ReflectedMethod<void( AnimationPhase, SkeletalMeshComponent&, const AnimationFrameContext& )>::call( self, kRunAnimationPhase, phase, skeletalMesh, context ); }
        static void finishAnimationFrame( PoseRetargetComponent& self, SkeletalMeshComponent& skeletalMesh ) { test::ReflectedMethod<void( SkeletalMeshComponent& )>::call( self, kFinishAnimationFrame, skeletalMesh ); }
    };

    /** @struct PoseRetargeterTestAccess @brief `PoseRetargeter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PoseRetargeterTestAccess
    {
        static constexpr const utf8* kTargetReferenceField = "_targetReference";

        static const Pose& getTargetReference( const PoseRetargeter& self ) { return test::ReflectedFieldRead::readReference<Pose>( self, kTargetReferenceField ); }
    };

    struct PoseRetargeterTestUtil
    {
        /** @brief 루트 · 골반 아래 +X 로 뻗은 팔입니다. @p listLength 는 팔 본마다 부모에서의 거리(첫 본은 골반 자리)입니다. */
        static Skeleton makeArm( const vector<const utf8*>& listName, const vector<float32>& listLength )
        {
            Skeleton skeleton;
            (void)skeleton.addBone( hashed_string( "root" ), -1, test::PlayableTestUtil::makeBoneTransform( float3{ 0.0f, 0.0f, 0.0f } ) );
            (void)skeleton.addBone( hashed_string( "pelvis" ), 0, test::PlayableTestUtil::makeBoneTransform( float3{ 0.0f, 1.0f, 0.0f } ) );
            for ( size_t index = 0; index < listName.size(); ++index )
            {
                (void)skeleton.addBone( hashed_string( listName[index] ), static_cast<int32>( index + 1 ), test::PlayableTestUtil::makeBoneTransform( float3{ listLength[index], 0.0f, 0.0f } ) );
            }
            return skeleton;
        }
    };
} // namespace

/**
 * @brief [PoseRetargeterTest] 위팔 · 아래팔 · 손목 · 손(4) → 위팔 · 아래팔 · 손(3): 대상 아래팔은 원본 아래팔을, 손은 손을 받는다 — 손목만 꺾어도 대상 아래팔은 돌지 않는다
 * @details 순번 비율이면 대상 아래팔(1/2)이 원본 2 번(손목)을 받아 손목 꺾임이 팔뚝으로 갔다(KayKit 팔 → UBC 팔이 이 모양이다).
 */
SW_TEST_CASE( PoseRetargeterTest, ChainOfOtherBoneCountPairsByChainLength )
{
    using Util             = PoseRetargeterTestUtil;
    const Skeleton  source = Util::makeArm( { "upper", "lower", "wrist", "hand" }, { 0.0f, 0.24f, 0.26f, 0.08f } ); // 길이 비율 0 · 0.41 · 0.86 · 1
    const Skeleton  target = Util::makeArm( { "t_upper", "t_lower", "t_hand" }, { 0.0f, 0.28f, 0.27f } );           // 길이 비율 0 · 0.51 · 1
    RetargetProfile profile;
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( R"(<RetargetProfile translation="None">
        <root source="root" target="root" />
        <pelvis source="pelvis" target="pelvis" />
        <chains>
            <item name="Arm">
                <source><item>upper</item><item>lower</item><item>wrist</item><item>hand</item></source>
                <target><item>t_upper</item><item>t_lower</item><item>t_hand</item></target>
            </item>
        </chains>
    </RetargetProfile>)",
                                                   "arm.retarget.xml" ) );
    PoseRetargeter retargeter;
    SW_REQUIRE_TRUE( retargeter.initialize( profile, source, target, nullptr ) );

    // 손목만 Y 로 60 도 꺾는다(아래팔 · 손은 레퍼런스 그대로).
    Pose sourcePose;
    sourcePose.setToReference( source );
    const uint32  wrist = *source.findBoneIndex( hashed_string( "wrist" ) );
    BoneTransform bent  = sourcePose.getBoneTransform( wrist );
    bent._rotation      = quaternion::makeFromYawPitchRoll( 60.0f * MathUtil::kDegreeToRadian, 0.0f, 0.0f );
    sourcePose.setBoneTransform( wrist, bent );

    Pose targetPose;
    retargeter.retarget( sourcePose, targetPose );
    const uint32 lower = *target.findBoneIndex( hashed_string( "t_lower" ) );
    const uint32 hand  = *target.findBoneIndex( hashed_string( "t_hand" ) );
    SW_EXPECT_NEAR( 0.0f, quaternion::getAngleBetween( quaternion::Identity, targetPose.getBoneTransform( lower )._rotation ), 1.0e-3f );                             // 아래팔은 돌지 않는다
    SW_EXPECT_NEAR( 60.0f * MathUtil::kDegreeToRadian, quaternion::getAngleBetween( quaternion::Identity, targetPose.getBoneTransform( hand )._rotation ), 1.0e-3f ); // 꺾임은 손이 받는다
}

/**
 * @brief [PoseRetargeterTest] 맞지 않는 프로필은 워커 단계에서 묶기만 실패하고, 프로필을 끄는 일은 게임 스레드 마무리가 한다. 외형을 입기 전(암묵 스켈레톤)에는 묶지 않고 기다린다
 * @details 워커가 게임 스레드가 읽는 준비 표시(같은 바이트의 비트 칸)를 쓰면 경쟁이다. 단계 뒤에도 마무리 전까지는 판정이 그대로여야 한다.
 */
SW_TEST_CASE( PoseRetargeterTest, BindFailureIsAppliedOnTheGameThreadFinish )
{
    shared_ptr<RetargetProfile> pProfile = make_shared<RetargetProfile>();
    SW_REQUIRE_TRUE( pProfile->loadFromDetachedText( R"(<RetargetProfile translation="None"><root source="root" target="root" /><pelvis source="hips" target="hips" /><chains /></RetargetProfile>)",
                                                     "nohips.retarget.xml" ) );
    GameObjectManager      manager;
    GameObject*            pSourceObject = manager.createGameObject( hashed_string( "Source" ) );
    GameObject*            pTargetObject = manager.createGameObject( hashed_string( "Target" ) );
    SkeletalMeshComponent* pSource       = pSourceObject->addComponent<SkeletalMeshComponent>();
    SkeletalMeshComponent* pTarget       = pTargetObject->addComponent<SkeletalMeshComponent>();
    PoseRetargetComponent* pRetarget     = pTargetObject->addComponent<PoseRetargetComponent>();
    SW_REQUIRE_NOT_NULL( pSource );
    SW_REQUIRE_NOT_NULL( pTarget );
    SW_REQUIRE_NOT_NULL( pRetarget );
    pRetarget->setProfile( std::move( pProfile ) );
    PoseRetargetComponentTestAccess::setSource( *pRetarget, pSource );
    SW_REQUIRE_TRUE( pRetarget->isRetargeting() );

    // 둘 중 하나라도 데이터 스켈레톤을 받기 전이면 프로필은 켜진 채 남는다(변이: `hasDataSkeleton` 검사를 빼면 여기서 오류가 나고 프로필이 꺼진다).
    const shared_ptr<Skeleton> skeleton = make_shared<Skeleton>( PoseRetargeterTestUtil::makeArm( {}, {} ) );
    PoseRetargetComponentTestAccess::runAnimationPhase( *pRetarget, AnimationPhase::BasePose, *pTarget, AnimationFrameContext{} );
    PoseRetargetComponentTestAccess::finishAnimationFrame( *pRetarget, *pTarget );
    pSource->setSkeleton( skeleton );
    PoseRetargetComponentTestAccess::runAnimationPhase( *pRetarget, AnimationPhase::BasePose, *pTarget, AnimationFrameContext{} );
    PoseRetargetComponentTestAccess::finishAnimationFrame( *pRetarget, *pTarget );
    SW_REQUIRE_TRUE( pRetarget->isRetargeting() );
    pTarget->setSkeleton( skeleton );

    SW_EXPECT_LOG( "PoseRetargeter.RetargetSkeletonNoBone" ); // 받은 스켈레톤(root · pelvis)에 "hips" 가 없다
    PoseRetargetComponentTestAccess::runAnimationPhase( *pRetarget, AnimationPhase::BasePose, *pTarget, AnimationFrameContext{} );
    SW_EXPECT_TRUE( pRetarget->isRetargeting() );
    SW_EXPECT_LOG( "PoseRetarget.RetargetProfileDoesNot" );
    PoseRetargetComponentTestAccess::finishAnimationFrame( *pRetarget, *pTarget );
    SW_EXPECT_FALSE( pRetarget->isRetargeting() );
}

/**
 * @brief [PoseRetargeterTest] 묶은 원본 스켈레톤과 본 수가 다른 포즈는 레퍼런스를 내고 알린다 — 짝 번호가 그 포즈의 본을 가리키지 않는다
 * @details 변이: `retarget` 의 본 수 검사를 빼면 짧은 포즈를 짝 번호로 읽어 범위 밖을 읽거나 알림 없이 엉뚱한 자세를 낸다.
 */
SW_TEST_CASE( PoseRetargeterTest, SourcePoseOfOtherBoneCountKeepsTheReference )
{
    using Util            = PoseRetargeterTestUtil;
    const Skeleton source = Util::makeArm( { "upper", "hand" }, { 0.0f, 0.3f } );
    const Skeleton target = Util::makeArm( { "t_upper", "t_hand" }, { 0.0f, 0.3f } );
    RetargetProfile profile;
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( R"(<RetargetProfile translation="None"><root source="root" target="root" /><pelvis source="pelvis" target="pelvis" />
        <chains><item name="Arm"><source><item>upper</item><item>hand</item></source><target><item>t_upper</item><item>t_hand</item></target></item></chains></RetargetProfile>)",
                                                   "arm.retarget.xml" ) );
    PoseRetargeter retargeter;
    SW_REQUIRE_TRUE( retargeter.initialize( profile, source, target, nullptr ) );

    Pose shortPose;
    shortPose.resize( source.getBoneCount() - 1 );
    Pose targetPose;
    SW_EXPECT_LOG( "PoseRetargeter.RetargetSourcePoseBones" );
    retargeter.retarget( shortPose, targetPose );
    SW_REQUIRE_EQUAL( target.getBoneCount(), targetPose.getBoneCount() );
    const uint32 hand = *target.findBoneIndex( hashed_string( "t_hand" ) );
    SW_EXPECT_NEAR( 0.0f, ( targetPose.getBoneTransform( hand )._translation - PoseRetargeterTestAccess::getTargetReference( retargeter ).getBoneTransform( hand )._translation ).getLength(), 1.0e-6f );
}

/**
 * @brief [PoseRetargeterTest] IK 목표 사슬의 대상 본이 FABRIK 상한(`RigIKSolver::kMaxChainBone`)을 넘으면 묶기가 실패한다 — 넘는 사슬은 프레임마다 IK 가 조용히 꺼졌다
 */
SW_TEST_CASE( PoseRetargeterTest, IKGoalChainLongerThanTheSolverFailsToBind )
{
    using Util = PoseRetargeterTestUtil;
    vector<string>      listTargetName;
    vector<const utf8*> listTargetNamePointer;
    vector<float32>     listTargetLength;
    StringBuilder<constant::buffer::kMax2048> targetItems;
    for ( uint32 index = 0; index <= RigIKSolver::kMaxChainBone; ++index )
    {
        StringBuilder<constant::buffer::kMax64> name;
        name.appendFormat( "t%#", index );
        listTargetName.push_back( name.toString() );
        listTargetLength.push_back( index == 0 ? 0.0f : 0.05f );
        targetItems.appendFormat( "<item>t%#</item>", index );
    }
    for ( const string& name : listTargetName )
    {
        listTargetNamePointer.push_back( name.c_str() );
    }
    const Skeleton source = Util::makeArm( { "upper", "hand" }, { 0.0f, 0.3f } );
    const Skeleton target = Util::makeArm( listTargetNamePointer, listTargetLength );
    StringBuilder<constant::buffer::kMax2048> xml;
    xml.appendFormat( R"(<RetargetProfile translation="None"><root source="root" target="root" /><pelvis source="pelvis" target="pelvis" />
        <chains><item name="Arm" ik_goal="true"><source><item>upper</item><item>hand</item></source><target>%#</target></item></chains></RetargetProfile>)",
                      targetItems.view() );
    RetargetProfile profile;
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( xml.view(), "long.retarget.xml" ) );
    PoseRetargeter retargeter;
    SW_EXPECT_LOG( "PoseRetargeter.RetargetIKChainTooLong" );
    SW_EXPECT_FALSE( retargeter.initialize( profile, source, target, nullptr ) );
}

SW_TEST_FILE_END()
