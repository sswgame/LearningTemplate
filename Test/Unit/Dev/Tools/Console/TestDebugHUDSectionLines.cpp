/**
 * @file TestDebugHUDSectionLines.cpp
 * @brief 디버그 HUD 줄의 거르기 · 파일 이름 검사 · CSV 표(`DebugHUDSectionLines`)를 확인합니다.
 */
#include "pch.h"

#include "Framework/TestCaseRegistration.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/DebugHUDSectionLines.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"

#include "Unit/Engine/World/Object/GameObject/SceneIterationTestAccess.h"

SW_TEST_FILE_BEGIN( TestDebugHUDSectionLines )

SW_TEST_CASE( DebugStats, FilterAndFileName )
{
    SW_EXPECT_TRUE( DebugHUDSectionLines::matchesFilter( "sublevels total", "" ) );
    SW_EXPECT_TRUE( DebugHUDSectionLines::matchesFilter( "sublevels total", "LEVEL" ) );
    SW_EXPECT_FALSE( DebugHUDSectionLines::matchesFilter( "objects", "level" ) );
    SW_EXPECT_TRUE( DebugHUDSectionLines::isPlainFileName( "levels.csv" ) );
    SW_EXPECT_FALSE( DebugHUDSectionLines::isPlainFileName( "../levels.csv" ) );
    SW_EXPECT_FALSE( DebugHUDSectionLines::isPlainFileName( "a/b.csv" ) );
    SW_EXPECT_FALSE( DebugHUDSectionLines::isPlainFileName( "C:x.csv" ) );
}

SW_TEST_CASE( DebugStats, TableKeepsFilteredLinesAndWarning )
{
    DebugHUDSectionWriter writer{ SceneIterationTestAccess::getKey() };
    writer.addLine( "objects", "12" );
    writer.addLine( "components", "30", DebugHUDLineStyle::Warning );
    writer.addLine( "types", "4" );

    const CSVTable table = DebugHUDSectionLines::makeTable( "levels", writer, "compo" );
    SW_EXPECT_EQUAL( table._listHeader.size(), size_t{ 4 } );
    SW_EXPECT_EQUAL( table._listRow.size(), size_t{ 1 } );
    SW_EXPECT_TRUE( table._listRow[0][1] == "components" );
    SW_EXPECT_TRUE( table._listRow[0][3] == "1" );
}

SW_TEST_FILE_END()
