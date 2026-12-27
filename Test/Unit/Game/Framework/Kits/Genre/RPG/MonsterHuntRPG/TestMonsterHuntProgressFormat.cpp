// MonsterHuntProgressFormatTest — 사냥꾼 진행 바이트의 형식 머리(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMonsterHuntProgressFormat )

using namespace sw;

/** @brief [MonsterHuntProgressFormatTest] 진행 바이트는 제 형식 머리로 시작하고, 남의 진행 파일은 "표가 다르다" 로 거절한다(머리가 없던 때는 판 · 칸 배치 오류로 보였다) */
SW_TEST_CASE( MonsterHuntProgressFormatTest, BytesStartWithTheFormatHeader )
{
    MonsterHuntProgress progress;
    vector<uint8>       bytes;
    SW_REQUIRE_TRUE( StateIO::writeBytes( progress, bytes ) );
    Archive archive( bytes.data(), bytes.size() );
    StateIO io( archive );
    io.header( MonsterHuntProgress::kStateFormat );
    SW_EXPECT_TRUE( io.isOk() );

    Archive same( bytes.data(), bytes.size() );
    SW_EXPECT_TRUE( progress.readState( same ) );

    RunAccountProgress other;
    vector<uint8>      otherBytes;
    SW_REQUIRE_TRUE( StateIO::writeBytes( other, otherBytes ) );
    Archive otherArchive( otherBytes.data(), otherBytes.size() );
    SW_EXPECT_LOG( "StateIO.HeaderTagMismatch" );
    SW_EXPECT_FALSE( progress.readState( otherArchive ) );
}

SW_TEST_FILE_END()
