// MemoryExportSubsystemTest — 메모리 스냅숏의 워커 쓰기(nogpu): 내려갈 때 남은 쓰기를 기다려 파일이 반쯤 쓰인 채 끝나지 않는다.
// 쓸 수 없는 폴더는 첫 파일에서 멈추고 경고(`MemoryExport.Failed`)로 알린다.
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Dev/Tools/Profiling/Memory/MemoryExportSubsystem.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshot.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotSources.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Dev/Tools/Profiling/Memory/MemorySnapshotSourcesTestAccess.h"

SW_TEST_FILE_BEGIN( TestMemoryExportSubsystem )

using namespace sw;

/** @brief [MemoryExportSubsystemTest] 워커에 낸 쓰기는 내리기(`shutdownSubsystem`)가 끝까지 기다린다 — 돌아오면 요약 파일이 있고 남은 쓰기는 0 이다 */
SW_TEST_CASE( MemoryExportSubsystemTest, ShutdownWaitsForPendingWrites )
{
    MemoryExportSubsystem exporter; // 엔진 것과 따로 선 주인 — 제 쓰기 단계만 본다
    SW_EXPECT_EQUAL( uint32( 0 ), exporter.getPendingWriteCount() );

    const AbsolutePath folder = test::TestRunner::makeScratchPath( "export" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    const shared_ptr<const MemorySnapshot> pSnapshot = make_shared<const MemorySnapshot>( MemorySnapshotSourcesTestAccess::collect( MemorySnapshotSources{}, "label", "local" ) );
    exporter.writeAsync( pSnapshot, folder );
    exporter.shutdownSubsystem();
    SW_EXPECT_EQUAL( uint32( 0 ), exporter.getPendingWriteCount() );

    FileStat summaryStat{};
    SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( folder.join( MemorySnapshotExport::kSummaryFileName ), summaryStat ) );
    SW_EXPECT_TRUE( summaryStat._sizeBytes > 0 );
}

/** @brief [MemoryExportSubsystemTest] 내리지 않아도 쓰기가 끝나면 남은 수가 0 이 된다 — 시나리오의 끝 차단이 이 수를 기다린다 */
SW_TEST_CASE( MemoryExportSubsystemTest, PendingCountDropsToZeroWhenTheWriteEnds )
{
    MemoryExportSubsystem exporter;
    const AbsolutePath    folder = test::TestRunner::makeScratchPath( "export" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    exporter.writeAsync( make_shared<const MemorySnapshot>( MemorySnapshotSourcesTestAccess::collect( MemorySnapshotSources{}, "label", "local" ) ), folder );
    const bool bWritten = test::TestRunner::waitUntil( [&exporter]()
    { return exporter.getPendingWriteCount() == 0; } );
    FileStat   summaryStat{};
    SW_EXPECT_TRUE( bWritten );
    SW_EXPECT_TRUE( FileUtil::tryGetFileStat( folder.join( MemorySnapshotExport::kSummaryFileName ), summaryStat ) );
    exporter.shutdownSubsystem();
}

/** @brief [MemoryExportSubsystemTest] 폴더 자리를 파일이 막고 있으면 경고를 남기고 끝난다 — 막은 파일은 그대로이고 남은 쓰기로 매달리지 않는다 */
SW_TEST_CASE( MemoryExportSubsystemTest, BlockedFolderIsReportedAndLeavesNothingPending )
{
    SW_EXPECT_LOG( "File.CreateDirectoryFailed" );
    SW_EXPECT_LOG( "MemoryExport.Failed" );
    const AbsolutePath blocker = test::TestRunner::makeScratchPath( "blocker" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( blocker.getParent() ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( blocker, string( "keep" ) ).has_value() );

    MemoryExportSubsystem exporter;
    exporter.writeAsync( make_shared<const MemorySnapshot>( MemorySnapshotSourcesTestAccess::collect( MemorySnapshotSources{}, "label", "local" ) ), blocker );
    exporter.shutdownSubsystem();
    SW_EXPECT_EQUAL( uint32( 0 ), exporter.getPendingWriteCount() );

    string kept;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( blocker, kept ).has_value() );
    SW_EXPECT_EQUAL( string( "keep" ), kept );
}

SW_TEST_FILE_END()
