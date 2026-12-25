// MemoryExportSubsystemTest — 메모리 스냅숏의 워커 쓰기(nogpu): 내려갈 때 남은 쓰기를 기다려 파일이 반쯤 쓰인 채 끝나지 않는다.
// 쓸 수 없는 폴더의 경고(`MemoryExport.Failed`)는 넣지 않았다 — 막힌 경로에서 파일 층이 남기는 로그 id 를 돌려 보지 않고는 기대 로그로 적을 수 없다.
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Dev/Tools/Profiling/Memory/MemoryExportSubsystem.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshot.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotSources.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMemoryExportSubsystem )

using namespace sw;

/** @brief [MemoryExportSubsystemTest] 워커에 낸 쓰기는 내리기(`shutdownSubsystem`)가 끝까지 기다린다 — 돌아오면 요약 파일이 있고 남은 쓰기는 0 이다 */
SW_TEST_CASE( MemoryExportSubsystemTest, ShutdownWaitsForPendingWrites )
{
    MemoryExportSubsystem exporter; // 엔진 것과 따로 선 주인 — 제 쓰기 단계만 본다
    SW_EXPECT_EQUAL( uint32( 0 ), exporter.getPendingWriteCount() );

    const AbsolutePath folder = test::makeScratchPath( "export" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    const shared_ptr<const MemorySnapshot> pSnapshot = make_shared<const MemorySnapshot>( MemorySnapshotSources{}.collect( "label", "local" ) );
    exporter.writeAsync( pSnapshot, folder );
    exporter.shutdownSubsystem();
    SW_EXPECT_EQUAL( uint32( 0 ), exporter.getPendingWriteCount() );

    FileStat summaryStat{};
    SW_REQUIRE_TRUE( FileUtil::getFileStat( folder.join( MemorySnapshotExport::kSummaryFileName ), summaryStat ) );
    SW_EXPECT_TRUE( summaryStat._sizeBytes > 0 );
}

SW_TEST_FILE_END()
