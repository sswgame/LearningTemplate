// AnimationRewindRecorderTest — 되감기 기록기의 포즈 압축(`encodePose` · `decodePose`): 실은 칸을 해석기가 같은 보폭으로 읽는다.
#include "pch.h"

#include "Dev/Tools/Client/Animation/AnimationRewindRecorder.h"

#include "Engine/Animation/Skeletal/Pose.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAnimationRewindRecorder )

using namespace sw;

/**
 * @brief [AnimationRewindRecorderTest] 모든 본의 스케일이 0 인 포즈도 스케일을 실은 보폭으로 읽어, 둘째 본의 이동 · 스케일이 그대로 돌아온다
 * @details 변이: 스케일을 실었는지를 양자화 범위(`_scaleRange > 0`)로 가르면 범위가 0 이라 본 하나를 14 바이트로 읽고, 둘째 본의 이동에 첫 본의 스케일 바이트가 들어간다.
 */
SW_TEST_CASE( AnimationRewindRecorderTest, ZeroScalePoseKeepsItsStride )
{
    Pose pose;
    pose.resize( 2 );
    BoneTransform first;
    first._translation = float3{ 1.0f, 0.0f, 0.0f };
    first._scale       = float3{ 0.0f, 0.0f, 0.0f };
    BoneTransform second;
    second._translation = float3{ 0.0f, 2.0f, 0.0f };
    second._scale       = float3{ 0.0f, 0.0f, 0.0f };
    pose.setBoneTransform( 0, first );
    pose.setBoneTransform( 1, second );

    AnimationRewindFrame frame;
    AnimationRewindRecorder::encodePose( pose, frame );
    SW_EXPECT_TRUE( frame._bHasScale );
    Pose decoded;
    AnimationRewindRecorder::decodePose( frame, decoded );
    SW_REQUIRE_EQUAL( 2u, decoded.getBoneCount() );
    const BoneTransform decodedSecond = decoded.getBoneTransform( 1 );
    SW_EXPECT_NEAR( 2.0f, decodedSecond._translation._y, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, decodedSecond._translation._x, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, decodedSecond._scale._x, 1.0e-3f );
}

SW_TEST_FILE_END()
