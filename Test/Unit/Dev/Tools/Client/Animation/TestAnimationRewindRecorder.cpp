// AnimationRewindRecorderTest — 되감기 기록기의 포즈 압축(`encodePose` · `decodePose`): 실은 칸을 해석기가 같은 보폭으로 읽는다.
#include "pch.h"

#include "Dev/Tools/Client/Animation/AnimationRewindRecorder.h"

#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAnimationRewindRecorder )

using namespace sw;

namespace
{
    /** @struct AnimationRewindRecorderTestAccess @brief `AnimationRewindRecorder` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AnimationRewindRecorderTestAccess
    {
        static constexpr const utf8* kSetEnabled = "setEnabled";
        static constexpr const utf8* kSetWindowSeconds = "setWindowSeconds";
        static constexpr const utf8* kEncodePose = "encodePose";

        static void setEnabled( AnimationRewindRecorder& self, bool bEnabled ) { test::ReflectedMethod<void( bool )>::call( self, kSetEnabled, bEnabled ); }
        static void setWindowSeconds( AnimationRewindRecorder& self, Duration seconds ) { test::ReflectedMethod<void( Duration )>::call( self, kSetWindowSeconds, seconds ); }
        static void encodePose( const Pose& pose, AnimationRewindRecorder::Frame& outFrame ) { test::ReflectedMethod<void( const Pose&, AnimationRewindRecorder::Frame& )>::callStatic<AnimationRewindRecorder>( kEncodePose, pose, outFrame ); }
    };
} // namespace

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

    AnimationRewindRecorder::Frame frame;
    AnimationRewindRecorderTestAccess::encodePose( pose, frame );
    SW_EXPECT_TRUE( frame._bHasScale );
    Pose decoded;
    AnimationRewindRecorder::decodePose( frame, decoded );
    SW_REQUIRE_EQUAL( 2u, decoded.getBoneCount() );
    const BoneTransform decodedSecond = decoded.getBoneTransform( 1 );
    SW_EXPECT_NEAR( 2.0f, decodedSecond._translation._y, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, decodedSecond._translation._x, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, decodedSecond._scale._x, 1.0e-3f );
}

/**
 * @brief [AnimationRewindRecorderTest] 고리에 빈 자리가 있으면 창 밖 프레임을 다시 쓰지 않아, 방금 기록한 프레임이 가장 새 것이고 바이트 합도 비울 때 0 이 된다
 * @details 변이: 꽉 찼는지 보지 않고 가장 오래된 자리를 다시 쓰면, 긴 프레임 뒤의 기록이 살아 있는 범위 밖에 놓여 가장 늦은 시각이 버린 프레임의 것이 된다.
 */
SW_TEST_CASE( AnimationRewindRecorderTest, NewestFrameStaysNewestAfterAHitch )
{
    GameObjectManager manager;
    const Component&  target = *manager.createGameObject( hashed_string( "Rewind" ) )->addComponent<SceneComponent>();

    AnimationRewindRecorder recorder;
    AnimationRewindRecorderTestAccess::setEnabled( recorder, true );
    AnimationRewindRecorderTestAccess::setWindowSeconds( recorder, Duration::fromSeconds( 1.0f ) );
    const AnimationDebugState state;
    for ( const float32 deltaSeconds : { 0.5f, 0.5f, 0.6f } ) // 0 · 0.5 · 1.0 초에 기록한다(자리 셋)
    {
        recorder.recordState( target, AnimationRewindType::Sprite, state, 0 );
        recorder.endFrame( deltaSeconds );
    }
    recorder.endFrame( 0.6f ); // 기록 없는 프레임 — 0 · 0.5 초를 버려 빈 자리가 둘이다
    recorder.recordState( target, AnimationRewindType::Sprite, state, 1 );
    SW_EXPECT_NEAR( 2.2, recorder.getLatestTime(), 1.0e-3 );
    SW_EXPECT_NEAR( 1.0, recorder.getEarliestTime(), 1.0e-3 );

    recorder.endFrame( 10.0f );
    recorder.endFrame( 0.0f ); // 모두 창 밖이다
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( recorder.getByteCount() ) );
}

SW_TEST_FILE_END()
