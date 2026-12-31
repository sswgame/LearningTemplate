#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Character/Fit/BodyShapeSet.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestBodyShapeChannels )

// BodyShapeChannelsTest — 체형 축을 "채널 → 본 · 모프" 매핑으로 쓴다: 회전 보정(하이힐 발목), 응답 곡선, 받지 않는 채널 선언, 발 들림 축(nogpu).

namespace
{
    constexpr const char* kShapeText = R"(<BodyShapeSet footLiftAxis="Heel.Height">
      <Axis name="Heel.Height" min="0" max="0.1">
        <Positive><Bone name="foot_l" rotation="0 -20 0"/><Bone name="pelvis" offset="0 0.1 0"/></Positive>
      </Axis>
      <Axis name="Bust.Compression" min="0" max="1" response="2">
        <Positive morph="BustFlat"><Bone name="breast_l" scale="1 0.8 1"/></Positive>
      </Axis>
      <Unsupported name="Tail.Length"/>
    </BodyShapeSet>)";
} // namespace

/**
 * @brief [BodyShapeChannelsTest] 굽 높이 채널의 반이 발목을 반만 굽히고 골반을 반만 올린다(선형), 발 들림은 채널 값 그대로다
 */
SW_TEST_CASE( BodyShapeChannelsTest, HeelChannelRotatesAndLifts )
{
    sw::BodyShapeSet shapes;
    SW_REQUIRE_TRUE( shapes.loadFromDetachedText( kShapeText, "test" ) );
    const sw::BodyShapeValue arrValue[] = {
        { sw::hashed_string( "Heel.Height" ), 0.05f }
    };
    sw::vector<sw::RigNamedWeight>  listMorph;
    sw::BoneProportion              proportion;
    sw::ValidationContext           issues;
    SW_REQUIRE_TRUE( shapes.evaluate( sw::vector_reference<const sw::BodyShapeValue>( arrValue, 1 ), listMorph, proportion, issues ) );
    const sw::BoneProportionEntry* pFoot   = proportion.findBone( sw::hashed_string( "foot_l" ) );
    const sw::BoneProportionEntry* pPelvis = proportion.findBone( sw::hashed_string( "pelvis" ) );
    SW_REQUIRE_TRUE( pFoot != nullptr && pPelvis != nullptr );
    SW_EXPECT_NEAR( -0.174533f, pFoot->_rotation.radians()._y, 1e-4f ); // 반 무게 — -10 도(라디안으로 쥔다)
    SW_EXPECT_NEAR( 0.05f, pPelvis->_offset._y, 1e-5f );
    SW_EXPECT_NEAR( 0.05f, shapes.computeFootLift( sw::vector_reference<const sw::BodyShapeValue>( arrValue, 1 ) ), 1e-6f );
}

/**
 * @brief [BodyShapeChannelsTest] 응답 지수 2 인 채널은 반 값에서 가중치 0.25 다
 */
SW_TEST_CASE( BodyShapeChannelsTest, ResponseCurveShapesWeight )
{
    sw::BodyShapeSet shapes;
    SW_REQUIRE_TRUE( shapes.loadFromDetachedText( kShapeText, "test" ) );
    const sw::BodyShapeValue arrValue[] = {
        { sw::hashed_string( "Bust.Compression" ), 0.5f }
    };
    sw::vector<sw::RigNamedWeight>  listMorph;
    sw::BoneProportion              proportion;
    sw::ValidationContext           issues;
    SW_REQUIRE_TRUE( shapes.evaluate( sw::vector_reference<const sw::BodyShapeValue>( arrValue, 1 ), listMorph, proportion, issues ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listMorph.size() );
    SW_EXPECT_NEAR( 0.25f, listMorph[0]._weight, 1e-5f );
    const sw::BoneProportionEntry* pBreast = proportion.findBone( sw::hashed_string( "breast_l" ) );
    SW_REQUIRE_TRUE( pBreast != nullptr );
    SW_EXPECT_NEAR( 0.95f, pBreast->_scale._y, 1e-5f ); // lerp(1, 0.8, 0.25)
}

/**
 * @brief [BodyShapeChannelsTest] 받지 않는다고 선언한 채널은 오류 없이 버리고, 매핑도 선언도 없는 채널은 오류다
 */
SW_TEST_CASE( BodyShapeChannelsTest, UnsupportedChannelIsSilentUnknownIsError )
{
    sw::BodyShapeSet shapes;
    SW_REQUIRE_TRUE( shapes.loadFromDetachedText( kShapeText, "test" ) );
    sw::vector<sw::RigNamedWeight>  listMorph;
    sw::BoneProportion              proportion;
    const sw::BodyShapeValue        arrDeclared[] = {
        { sw::hashed_string( "Tail.Length" ), 1.0f }
    };
    sw::ValidationContext declaredIssues;
    SW_EXPECT_TRUE( shapes.evaluate( sw::vector_reference<const sw::BodyShapeValue>( arrDeclared, 1 ), listMorph, proportion, declaredIssues ) );
    const sw::BodyShapeValue arrUnknown[] = {
        { sw::hashed_string( "Wing.Span" ), 1.0f }
    };
    sw::ValidationContext unknownIssues;
    SW_EXPECT_FALSE( shapes.evaluate( sw::vector_reference<const sw::BodyShapeValue>( arrUnknown, 1 ), listMorph, proportion, unknownIssues ) );
    SW_EXPECT_FALSE( unknownIssues.getIssues().empty() );
}

/**
 * @brief [BodyShapeChannelsTest] 발 들림 축이 없는 축을 가리키면 로드 오류다
 */
SW_TEST_CASE( BodyShapeChannelsTest, FootLiftAxisMustExist )
{
    sw::BodyShapeSet shapes;
    SW_EXPECT_LOG( "Character.BodyFootLiftAxisUnknown" );
    SW_EXPECT_FALSE( shapes.loadFromDetachedText( R"(<BodyShapeSet footLiftAxis="Heel.Height"><Axis name="Height"/></BodyShapeSet>)", "test" ) );
}

/**
 * @brief [BodyShapeChannelsTest] 본 비율의 스케일은 로컬 스케일이 아니라 그 마디의 마디 비율로 걸린다 — 자식 마디가 곱을 물려받지 않는다
 */
SW_TEST_CASE( BodyShapeChannelsTest, ProportionScaleStaysOnItsSegment )
{
    sw::Skeleton skeleton;
    SW_REQUIRE_TRUE( skeleton.addBone( sw::hashed_string( "upperarm_l" ), -1, sw::BoneTransform{} ).has_value() );
    SW_REQUIRE_TRUE( skeleton.addBone( sw::hashed_string( "lowerarm_l" ), 0, sw::BoneTransform{} ).has_value() );
    sw::BoneProportion proportion;
    proportion.setBone( sw::hashed_string( "upperarm_l" ), sw::float3{ 1.0f, 0.94f, 1.0f }, sw::float3{} );
    proportion.setBone( sw::hashed_string( "lowerarm_l" ), sw::float3{ 1.0f, 0.94f, 1.0f }, sw::float3{} );
    sw::Pose pose;
    pose.setToReference( skeleton );
    proportion.applyToPose( skeleton, pose );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pose.getSegmentScales().size() );
    SW_EXPECT_NEAR( 0.94f, pose.getSegmentScales()[1]._y, 1e-5f );
    SW_EXPECT_NEAR( 1.0f, pose.getBoneTransform( 0 )._scale._y, 1e-5f );
    sw::vector<sw::float4x4> listModel;
    pose.computeModelSpace( skeleton.getParentIndices(), listModel );
    SW_EXPECT_NEAR( 0.94f, sw::BoneTransform::makeFromMatrix( listModel[1] )._scale._y, 1e-5f ); // 0.94 × 0.94 가 아니다
}

/**
 * @brief [BodyShapeChannelsTest] 본 비율은 푼 본 번호를 기억해도 스켈레톤이 바뀌거나 보정 본이 늘면 이름으로 다시 푼다
 */
SW_TEST_CASE( BodyShapeChannelsTest, ProportionRebindsOnSkeletonOrEntryChange )
{
    sw::Skeleton skeleton;
    SW_REQUIRE_TRUE( skeleton.addBone( sw::hashed_string( "spine" ), -1, sw::BoneTransform{} ).has_value() );
    SW_REQUIRE_TRUE( skeleton.addBone( sw::hashed_string( "head" ), 0, sw::BoneTransform{} ).has_value() );
    sw::Skeleton swapped;
    SW_REQUIRE_TRUE( swapped.addBone( sw::hashed_string( "head" ), -1, sw::BoneTransform{} ).has_value() );
    SW_REQUIRE_TRUE( swapped.addBone( sw::hashed_string( "spine" ), 0, sw::BoneTransform{} ).has_value() );

    sw::BoneProportion proportion;
    proportion.setBone( sw::hashed_string( "head" ), sw::float3{ 1.0f, 0.5f, 1.0f }, sw::float3{} );
    sw::Pose pose;
    pose.setToReference( skeleton );
    proportion.applyToPose( skeleton, pose );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pose.getSegmentScales().size() );
    SW_EXPECT_NEAR( 0.5f, pose.getSegmentScales()[1]._y, 1e-5f );

    pose.setToReference( swapped );
    proportion.applyToPose( swapped, pose );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pose.getSegmentScales().size() );
    SW_EXPECT_NEAR( 0.5f, pose.getSegmentScales()[0]._y, 1e-5f ); // 같은 이름이 다른 번호에 있다
    SW_EXPECT_NEAR( 1.0f, pose.getSegmentScales()[1]._y, 1e-5f );

    proportion.setBone( sw::hashed_string( "spine" ), sw::float3{ 1.0f, 0.8f, 1.0f }, sw::float3{} );
    pose.setToReference( swapped );
    proportion.applyToPose( swapped, pose );
    SW_EXPECT_NEAR( 0.8f, pose.getSegmentScales()[1]._y, 1e-5f );
}

/**
 * @brief [BodyShapeChannelsTest] UBC 몸 데이터의 `Shoulder.Width` 는 + 가 두 어깨를 벌리고 - 가 좁힌다 — 임포트가 x 를 뒤집어 왼쇄골이 -x 라 부호를 거꾸로 적기 쉽다
 */
SW_TEST_CASE( BodyShapeChannelsTest, UbcShoulderWidthSignFollowsTheSliderDirection )
{
    const sw::shared_ptr<const sw::BodyShapeSet> pShapes   = sw::SharedAssetCache<sw::BodyShapeSet>::load( "common/characters/ubc/body/ubc.bodyshape.xml" ).snapshot();
    const sw::shared_ptr<const sw::Skeleton>     pSkeleton = sw::SharedAssetCache<sw::Skeleton>::load( "common/rigs/quaternius/bodies/superhero_male_full_body/superhero_male_full_body.skeleton.xml" ).snapshot();
    SW_REQUIRE_TRUE( pShapes != nullptr && pSkeleton != nullptr );
    const sw::optional<uint32> leftArm  = pSkeleton->findBoneIndex( sw::hashed_string( "upperarm_l" ) );
    const sw::optional<uint32> rightArm = pSkeleton->findBoneIndex( sw::hashed_string( "upperarm_r" ) );
    SW_REQUIRE_TRUE( leftArm.has_value() && rightArm.has_value() );

    const auto measureWidth = [&]( float32 value )
    {
        const sw::BodyShapeValue arrValue[] = {
            { sw::hashed_string( "Shoulder.Width" ), value }
        };
        sw::vector<sw::RigNamedWeight>  listMorph;
        sw::BoneProportion              proportion;
        sw::ValidationContext           issues;
        (void)pShapes->evaluate( sw::vector_reference<const sw::BodyShapeValue>( arrValue, 1 ), listMorph, proportion, issues );
        sw::Pose pose;
        pose.setToReference( *pSkeleton );
        proportion.applyToPose( *pSkeleton, pose );
        sw::vector<sw::float4x4> listModel;
        pose.computeModelSpace( pSkeleton->getParentIndices(), listModel );
        return ( listModel[*leftArm].getTranslation() - listModel[*rightArm].getTranslation() ).getLength();
    };
    const float32 restWidth = measureWidth( 0.0f );
    SW_EXPECT_TRUE( measureWidth( 1.0f ) > restWidth + 0.05f );
    SW_EXPECT_TRUE( measureWidth( -1.0f ) < restWidth - 0.02f );
}

SW_TEST_FILE_END()
