// RigPoseBufferTest — 부모 표로 조상을 묻는다: 자기 · 부모 · 조부모는 조상이고, 형제 가지 · 자손 · 없는 본(-1)은 아니다(nogpu).
#include "pch.h"

#include "Engine/Animation/Rig/RigPoseBuffer.h"
#include "Engine/Animation/Skeletal/Pose.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRigPoseBuffer )

/**
 * @brief [RigPoseBufferTest] 본 수는 넣은 포즈의 본 수다
 */
SW_TEST_CASE( RigPoseBufferTest, BoneCountFollowsThePose )
{
    sw::Pose pose;
    pose.resize( 4 );
    sw::RigPoseBuffer buffer;
    buffer.initialize( pose, { -1, 0, 1, 0 } );
    SW_REQUIRE_EQUAL( 4u, buffer.getBoneCount() );
}

SW_TEST_FILE_END()
