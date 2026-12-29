/**
 * @file TestDebugHUDSectionLines.cpp
 * @brief 디버그 HUD 줄의 거르기 · 파일 이름 검사 · CSV 표(`DebugHUDSectionLines`)를 확인합니다.
 */
#include "pch.h"

#include "Dev/Engine/System/Console/DebugHUDBudgetPolicy.h"
#include "Dev/Engine/System/Console/DebugHUDCountTable.h"
#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/DebugHUDSectionLines.h"
#include "Dev/Tools/Console/DebugLevelMapData.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"

#include "Engine/System/Config/ConfigSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/SceneIterationTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestDebugHUDSectionLines )

using namespace sw;

namespace
{
    /** @struct DebugHUDSectionLinesTestAccess @brief `DebugHUDSectionLines` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DebugHUDSectionLinesTestAccess
    {
        static constexpr const utf8* kIsPlainFileName = "isPlainFileName";
        static constexpr const utf8* kApplyBudgets = "applyBudgets";

        static bool isPlainFileName( string_view fileName ) { return test::ReflectedMethod<bool( string_view )>::callStatic<DebugHUDSectionLines>( kIsPlainFileName, fileName ); }
        static void applyBudgets( DebugHUDRegistrySubsystem& registry, const DebugHUDBudgetPolicy& policy ) { test::ReflectedMethod<void( DebugHUDRegistrySubsystem&, const DebugHUDBudgetPolicy& )>::callStatic<DebugHUDSectionLines>( kApplyBudgets, registry, policy ); }
    };
} // namespace

SW_TEST_CASE( DebugHUDSectionLinesTest, FilterAndFileName )
{
    SW_EXPECT_TRUE( DebugHUDSectionLines::matchesFilter( "sublevels total", "" ) );
    SW_EXPECT_TRUE( DebugHUDSectionLines::matchesFilter( "sublevels total", "LEVEL" ) );
    SW_EXPECT_FALSE( DebugHUDSectionLines::matchesFilter( "objects", "level" ) );
    SW_EXPECT_TRUE( DebugHUDSectionLinesTestAccess::isPlainFileName( "levels.csv" ) );
    SW_EXPECT_FALSE( DebugHUDSectionLinesTestAccess::isPlainFileName( "../levels.csv" ) );
    SW_EXPECT_FALSE( DebugHUDSectionLinesTestAccess::isPlainFileName( "a/b.csv" ) );
    SW_EXPECT_FALSE( DebugHUDSectionLinesTestAccess::isPlainFileName( "C:x.csv" ) );
}

SW_TEST_CASE( DebugHUDSectionLinesTest, TableKeepsFilteredLinesAndWarning )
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

SW_TEST_CASE( DebugHUDSectionLinesTest, RowsSortByValueNumberAndKeepObject )
{
    DebugHUDSectionWriter writer{ SceneIterationTestAccess::getKey() };
    writer.addLine( "b mesh", "20 tris" );
    writer.addLine( "note", "none" );
    writer.addObjectLine( "a gate", "100 tris", GameObjectHandle::make( 7, 0 ) );

    const vector<DebugHUDSectionLines::Row> listByValue = DebugHUDSectionLines::makeRows( writer, "", DebugHUDRowSort::Value, SortOrder::Descending );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listByValue.size() );
    SW_EXPECT_EQUAL( string( "a gate" ), listByValue[0]._label ); // 글자 순이면 "20" 이 앞이다
    SW_EXPECT_EQUAL( string( "b mesh" ), listByValue[1]._label );
    SW_EXPECT_EQUAL( string( "note" ), listByValue[2]._label ); // 수가 아닌 값은 뒤

    const vector<DebugHUDSectionLines::Row> listByLabel = DebugHUDSectionLines::makeRows( writer, "e", DebugHUDRowSort::Label, SortOrder::Ascending );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listByLabel.size() );
    SW_EXPECT_EQUAL( string( "a gate" ), listByLabel[0]._label );
    SW_EXPECT_EQUAL( uint32{ 2 }, listByLabel[0]._sourceIndex );

    SW_EXPECT_TRUE( DebugHUDSectionLines::findLineObject( writer, "A GATE" ) == GameObjectHandle::make( 7, 0 ) );
    SW_EXPECT_FALSE( DebugHUDSectionLines::findLineObject( writer, "note" ).isValid() );

    // 칸을 다시 쓰면 앞 갱신의 오브젝트가 남지 않는다
    writer.reset();
    writer.addLine( "a gate", "1" );
    writer.addLine( "b mesh", "2" );
    writer.addLine( "note", "3" );
    SW_EXPECT_FALSE( DebugHUDSectionLines::findLineObject( writer, "note" ).isValid() );
}

SW_TEST_CASE( DebugHUDSectionLinesTest, CountTableKeepsKeyOrder )
{
    sw::DebugHUDCountTable table;
    table.add( "zeta" );
    table.add( "alpha" );
    table.add( "zeta", 2 );
    DebugHUDSectionWriter writer{ SceneIterationTestAccess::getKey() };
    table.write( writer, "type" );
    SW_REQUIRE_EQUAL( 2u, writer.getLineCount() );
    SW_EXPECT_EQUAL( string( "type alpha" ), writer.getLineAt( 0 )._label );
    SW_EXPECT_EQUAL( string( "1" ), writer.getLineAt( 0 )._value );
    SW_EXPECT_EQUAL( string( "type zeta" ), writer.getLineAt( 1 )._label );
    SW_EXPECT_EQUAL( string( "3" ), writer.getLineAt( 1 )._value );
}

/** @brief [DebugHUDSectionLinesTest] 데이터 예산(`_debugHUDBudget`)을 읽어 걸면 넘은 값만 경고다 */
SW_TEST_CASE( DebugHUDSectionLinesTest, DataBudgetsApply )
{
    const sw::expected<sw::DebugHUDBudgetPolicy> policy =
        sw::ConfigSubsystem::parseConfig<sw::DebugHUDBudgetPolicy>( R"({ "_listBudget": [ { "_section": "world", "_label": "lights", "_maxValue": 4 } ] })", "test" );
    SW_REQUIRE_TRUE( policy.has_value() );
    sw::DebugHUDRegistrySubsystem registry;
    DebugHUDSectionLinesTestAccess::applyBudgets( registry, *policy );
    SW_EXPECT_TRUE( registry.isOverBudget( "world", "lights", "5" ) );
    SW_EXPECT_FALSE( registry.isOverBudget( "world", "lights", "4" ) );
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_FALSE( sw::ConfigSubsystem::parseConfig<sw::DebugHUDBudgetPolicy>( R"({ "_listBudgte": [] })", "test" ).has_value() ); // 오타는 읽기 오류다
}

/** @brief [DebugHUDSectionLinesTest] 지도 범위 · 칸 자리 · 가까운 점 찾기 */
SW_TEST_CASE( DebugHUDSectionLinesTest, LevelMapProjects )
{
    sw::vector<sw::DebugLevelMapPoint> listPoint;
    listPoint.push_back( { sw::float2{ -10.0f, 0.0f }, {}, 0 } );
    listPoint.push_back( { sw::float2{ 10.0f, 5.0f }, {}, 1 } );
    const sw::DebugLevelMapBounds bounds = sw::DebugLevelMapBounds::compute( listPoint, sw::DebugLevelMapBounds::kNoPoint );
    SW_EXPECT_FALSE( bounds._bEmpty );
    SW_EXPECT_NEAR( -10.0f, bounds._min._x, 0.001f );
    SW_EXPECT_NEAR( 5.0f, bounds._max._y, 0.001f );
    SW_EXPECT_TRUE( sw::DebugLevelMapBounds::compute( listPoint, 2 )._bEmpty );

    // 긴 축(X 20 m)이 칸의 0.9, 큰 Z 는 화면 위(작은 v)다
    const sw::float2 west = bounds.toMapPosition( listPoint[0]._position );
    const sw::float2 east = bounds.toMapPosition( listPoint[1]._position );
    SW_EXPECT_NEAR( 0.05f, west._x, 0.001f );
    SW_EXPECT_NEAR( 0.95f, east._x, 0.001f );
    SW_EXPECT_TRUE( east._y < west._y );

    const sw::vector<sw::float2> listPosition{ west, east };
    SW_EXPECT_EQUAL( 1u, sw::DebugLevelMapData::findNearest( listPosition, sw::float2{ 0.9f, east._y }, 0.1f ) );
    SW_EXPECT_EQUAL( sw::DebugLevelMapBounds::kNoPoint, sw::DebugLevelMapData::findNearest( listPosition, sw::float2{ 0.5f, 0.5f }, 0.1f ) );
}

SW_TEST_FILE_END()
