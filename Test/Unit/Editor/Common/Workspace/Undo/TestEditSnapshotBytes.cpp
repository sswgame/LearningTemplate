/**
 * @file TestEditSnapshotBytes.cpp
 * @brief 되돌리기 단계의 스냅샷 바이트(`EditSnapshotBytes`)가 값이 쥔 양을 따라가는지 봅니다 — 되돌리기 바이트 한도가 이 수로 센다.
 */
#include "pch.h"

#include "Editor/Common/Workspace/Undo/EditSnapshotHistory.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"

SW_TEST_FILE_BEGIN( TestEditSnapshotBytes )

/**
 * @brief [EditSnapshotBytesTest] 글은 길이, 글 시퀀스는 합, 반사 타입은 컨테이너가 자라면 함께 자란다. 결함이면 글이 아닌 스냅샷은 `sizeof` 라 원소 천 개도 같은 수였다
 */
SW_TEST_CASE( EditSnapshotBytesTest, BytesFollowHeldContent )
{
    SW_EXPECT_EQUAL( uint64{ 4 }, sw::editor::EditSnapshotBytes::measure( sw::string{ "abcd" } ) );
    const sw::vector<sw::string> listText{ sw::string{ "ab" }, sw::string{ "cde" } };
    SW_EXPECT_EQUAL( uint64{ 5 }, sw::editor::EditSnapshotBytes::measure( listText ) );

    sw::ComplexData small;
    sw::ComplexData large;
    large._listScore.resize( 1000, 7 );
    const uint64 smallBytes = sw::editor::EditSnapshotBytes::measure( small );
    const uint64 largeBytes = sw::editor::EditSnapshotBytes::measure( large );
    SW_EXPECT_TRUE( smallBytes > 0 );
    SW_EXPECT_TRUE( largeBytes >= smallBytes + 1000 );
}

SW_TEST_FILE_END()
