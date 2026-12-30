/**
 * @file TestDebugStatHistory.cpp
 * @brief 디버그 통계 값 기록(`DebugStatHistory`)과 글쓴이의 상한 끄기(`showAllLines`)를 확인합니다.
 */
#include "pch.h"

#include "Framework/TestCaseRegistration.h"

#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/DebugStatHistory.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"

#include "Unit/Engine/World/Object/GameObject/SceneIterationTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestDebugStatHistory )
using namespace sw;

namespace
{
    /** @struct DebugStatHistoryTestAccess @brief `DebugStatHistory` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DebugStatHistoryTestAccess
    {
        static constexpr const utf8* kSampleCountField = "_sampleCount";

        static uint32 getSampleCount( const DebugStatHistory& self ) { return test::ReflectedFieldRead::read<uint32>( self, kSampleCountField ); }
    };
} // namespace

/** @brief [DebugStatHistoryTest] 수인 줄만 담고, 늦게 나온 줄은 앞 표본이 비며, 상한을 넘으면 오래된 것을 버립니다. */
SW_TEST_CASE( DebugStatHistoryTest, HistoryKeepsNumericLines )
{
    sw::DebugHUDSectionWriter writer{ sw::SceneIterationTestAccess::getKey() };
    sw::DebugStatHistory      history;

    writer.addLine( "frame", "16.5 ms" );
    writer.addLine( "state", "Active" );
    history.record( writer );
    writer.reset();
    writer.addLine( "frame", "18.0 ms" );
    writer.addLine( "draws", "7" );
    history.record( writer );

    sw::vector<float32> listValue;
    SW_EXPECT_TRUE( history.collectSeries( "frame", listValue ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listValue.size() );
    SW_EXPECT_EQUAL( 18.0f, listValue[1] );
    SW_EXPECT_TRUE( history.collectSeries( "draws", listValue ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, listValue.size() );
    SW_EXPECT_FALSE( history.collectSeries( "state", listValue ) );

    const sw::CSVTable table = history.makeTable();
    SW_REQUIRE_EQUAL( size_t{ 3 }, table._listHeader.size() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, table._listRow.size() );
    SW_EXPECT_EQUAL( sw::string( "" ), table._listRow[0][2] );
    SW_EXPECT_EQUAL( sw::string( "7.000" ), table._listRow[1][2] );

    for ( uint32 index = 0; index < sw::DebugStatHistory::kMaxSamples; ++index )
    {
        history.record( writer );
    }
    SW_EXPECT_EQUAL( sw::DebugStatHistory::kMaxSamples, DebugStatHistoryTestAccess::getSampleCount( history ) );
    SW_EXPECT_TRUE( history.collectSeries( "frame", listValue ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( sw::DebugStatHistory::kMaxSamples ), listValue.size() );
    SW_EXPECT_EQUAL( 18.0f, listValue[0] );
}

/** @brief [DebugStatHistoryTest] `showAllLines` 면 줄 상한과 항목 상한을 두지 않습니다. */
SW_TEST_CASE( DebugStatHistoryTest, WriterShowsAllLines )
{
    sw::DebugHUDSectionWriter writer{ sw::SceneIterationTestAccess::getKey() };
    SW_EXPECT_EQUAL( size_t{ 2 }, writer.getShownCount( 5, 2 ) );
    writer.showAllLines();
    writer.reset();
    writer.setRemainingLineLimit( 1 );
    writer.addLine( "a", "1" );
    writer.addLine( "b", "2" );
    SW_EXPECT_EQUAL( 2u, writer.getLineCount() );
    SW_EXPECT_EQUAL( size_t{ 5 }, writer.getShownCount( 5, 2 ) );
}

SW_TEST_FILE_END()
