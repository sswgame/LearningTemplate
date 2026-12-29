// FacialRigTest — 얼굴 리그 글을 `ReflectedXMLFile::loadAsset` 한 길로 읽고, 읽은 뒤 단계(`FacialRig::postLoad`)가 앞 축을 정규화하고 틀린 간격을 거절한다(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Facial/FacialRig.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFacialRig )

using namespace sw;

/**
 * @brief [FacialRigTest] 읽은 리그는 표정을 그대로 갖고 시선 앞 축은 길이 1 로 정규화된다
 */
SW_TEST_CASE( FacialRigTest, LoadKeepsPosesAndNormalizesForwardAxis )
{
    FacialRig rig;
    SW_REQUIRE_TRUE( rig.loadFromDetachedText( R"(<FacialRig><_listExpression><FacialPose _name="Happy"/></_listExpression><_gaze _forwardAxis="0,0,2"/></FacialRig>)", "FacialRigTest" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), rig.getExpressions().size() );
    SW_EXPECT_TRUE( rig.getExpressions()[0]._name == hashed_string( "Happy" ) );
    SW_EXPECT_TRUE( MathUtil::abs( rig.getGaze()._forwardAxis._z - 1.0f ) < 1.0e-5f );
}

/**
 * @brief [FacialRigTest] 깜빡임 간격이 0 이면 읽기가 지고 반쯤 찬 리그를 남기지 않는다(표정 목록이 빈다)
 */
SW_TEST_CASE( FacialRigTest, BadBlinkIntervalLeavesEmptyRig )
{
    FacialRig rig;
    SW_EXPECT_LOG( "FacialRig.FacialRigBlinkIntervals" );
    SW_EXPECT_FALSE( rig.loadFromDetachedText( R"(<FacialRig><_listExpression><FacialPose _name="Happy"/></_listExpression><_blink _minInterval="0"/></FacialRig>)", "FacialRigTest" ) );
    SW_EXPECT_TRUE( rig.getExpressions().empty() );
}

/**
 * @brief [FacialRigTest] 읽은 리그를 다시 읽다 읽은 뒤 단계에서 지면 앞 리그가 남는다(핫 리로드가 쓰던 값을 잃지 않는다)
 */
SW_TEST_CASE( FacialRigTest, FailedReloadKeepsPreviousRig )
{
    FacialRig rig;
    SW_REQUIRE_TRUE( rig.loadFromDetachedText( R"(<FacialRig><_listExpression><FacialPose _name="Happy"/></_listExpression></FacialRig>)", "FacialRigTest" ) );
    SW_EXPECT_LOG( "FacialRig.FacialRigBlinkIntervals" );
    SW_EXPECT_FALSE( rig.loadFromDetachedText( R"(<FacialRig><_listExpression><FacialPose _name="Sad"/></_listExpression><_blink _minInterval="0"/></FacialRig>)", "FacialRigTest" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), rig.getExpressions().size() );
    SW_EXPECT_TRUE( rig.getExpressions()[0]._name == hashed_string( "Happy" ) );
}

SW_TEST_FILE_END()
