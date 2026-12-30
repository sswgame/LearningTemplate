// GrowthLogDebugLinesTest — 성장 디버거 줄: 최근 것부터 · 출처, 줄 상한, 빈 기록(nogpu).
#include "pch.h"

#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Features/TacticsSRPG/Client/GrowthLogDebugLines.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/GrowthLog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/SceneIterationTestAccess.h"

SW_TEST_FILE_BEGIN( TestGrowthLogDebugLines )

using namespace sw;

/** @brief [GrowthLogDebugLinesTest] 줄은 출처와 함께 최근 것부터 나오고, 출처가 없는 줄은 그렇다고 적힌다 — 성장 디버거가 "왜 올랐는지" 를 보인다 */
SW_TEST_CASE( GrowthLogDebugLinesTest, LinesShowNewestFirstWithTheirSource )
{
    GrowthLog log;
    log.record( GrowthEventType::Experience, "Geralt", "xp", 40, "contract griffin" );
    log.record( GrowthEventType::LevelUp, "Geralt", "level", 3, "contract griffin" );
    log.record( GrowthEventType::SkillRank, "Geralt", "power", 2, "" );

    DebugHUDSectionWriter writer{ SceneIterationTestAccess::getKey() };
    GrowthLogDebugLines::write( writer, log, 8 );
    SW_REQUIRE_EQUAL( 3u, writer.getLineCount() );
    SW_EXPECT_EQUAL( string( "Geralt" ), string( writer.getLineAt( 0 )._label ) );
    SW_EXPECT_EQUAL( string( "SkillRank power 2 (no source)" ), string( writer.getLineAt( 0 )._value ) );
    SW_EXPECT_EQUAL( string( "LevelUp level 3 from contract griffin" ), string( writer.getLineAt( 1 )._value ) );

    DebugHUDSectionWriter capped{ SceneIterationTestAccess::getKey() };
    GrowthLogDebugLines::write( capped, log, 1 );
    SW_EXPECT_EQUAL( 1u, capped.getLineCount() );
}

/** @brief [GrowthLogDebugLinesTest] 기록이 비면 그렇다고 한 줄 적는다 */
SW_TEST_CASE( GrowthLogDebugLinesTest, EmptyLogSaysSo )
{
    GrowthLog             log;
    DebugHUDSectionWriter writer{ SceneIterationTestAccess::getKey() };
    GrowthLogDebugLines::write( writer, log, 8 );
    SW_REQUIRE_EQUAL( 1u, writer.getLineCount() );
    SW_EXPECT_EQUAL( string( "no change recorded yet" ), string( writer.getLineAt( 0 )._value ) );
}

SW_TEST_FILE_END()
