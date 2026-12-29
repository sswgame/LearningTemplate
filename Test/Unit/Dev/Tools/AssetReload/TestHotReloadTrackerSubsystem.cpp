// 리로드 결과 집계 — 경로마다 마지막 상태, 낡음(실패 뒤 이전 값), 고정 용량, 표 글.
#include "pch.h"

#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/AssetReload/HotReloadTrackerSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestHotReloadTrackerSubsystem )

using namespace sw;

/** @brief [HotReloadTrackerSubsystemTest] 맡은 곳이 없는 결과는 적지 않고, 실패하면 낡음 · 성공하면 낡음이 풀리며 적용 차례가 그 성공이다 */
SW_TEST_CASE( HotReloadTrackerSubsystemTest, TracksStaleAndApplied )
{
    HotReloadTrackerSubsystem tracker;
    tracker.record( HotReloadType::Config, "C:/p/Config/a.json", ReloadResult::NotTracked );
    SW_EXPECT_TRUE( HotReloadTrackerSubsystemTestAccess::copyEntries( tracker ).empty() );

    tracker.record( HotReloadType::Config, "C:/p/Config/a.json", ReloadResult::Reloaded );
    tracker.record( HotReloadType::Config, "C:/p/Config/a.json", ReloadResult::Failed, "bad key\nsecond line" );
    vector<HotReloadTrackerEntry> listEntry = HotReloadTrackerSubsystemTestAccess::copyEntries( tracker );
    SW_REQUIRE_EQUAL( size_t( 1 ), listEntry.size() );
    SW_EXPECT_TRUE( listEntry[0].isStale() );
    SW_EXPECT_EQUAL( uint32( 2 ), listEntry[0]._attemptCount );
    SW_EXPECT_EQUAL( uint32( 1 ), listEntry[0]._failureCount );
    SW_EXPECT_EQUAL( string( "bad key" ), listEntry[0]._reason );  // 첫 줄만
    SW_EXPECT_EQUAL( uint64( 1 ), listEntry[0]._appliedSequence ); // 앞선 성공의 차례 — 지금 이 값으로 돈다
    SW_EXPECT_EQUAL( uint32( 1 ), tracker.countStale() );

    tracker.record( HotReloadType::Config, "C:/p/Config/a.json", ReloadResult::Reloaded );
    listEntry = HotReloadTrackerSubsystemTestAccess::copyEntries( tracker );
    SW_EXPECT_FALSE( listEntry[0].isStale() );
    SW_EXPECT_TRUE( listEntry[0]._reason.empty() );
    SW_EXPECT_EQUAL( uint64( 3 ), listEntry[0]._appliedSequence );
    SW_EXPECT_EQUAL( uint32( 0 ), tracker.countStale() );
}

/** @brief [HotReloadTrackerSubsystemTest] 같은 경로라도 길(설정 · 에셋 · 셰이더)이 다르면 다른 줄이고, 표는 늦은 차례부터 · stale 은 낡은 줄만이다 */
SW_TEST_CASE( HotReloadTrackerSubsystemTest, ReportOrdersAndFilters )
{
    HotReloadTrackerSubsystem tracker;
    tracker.record( HotReloadType::Asset, "game/a.material", ReloadResult::Reloaded );
    tracker.record( HotReloadType::Shader, "engine/shaders/a.hlsl", ReloadResult::Failed, "error X3000" );
    const vector<HotReloadTrackerEntry> listEntry = HotReloadTrackerSubsystemTestAccess::copyEntries( tracker );
    SW_REQUIRE_EQUAL( size_t( 2 ), listEntry.size() );
    SW_EXPECT_TRUE( listEntry[0]._source == HotReloadType::Shader );

    const string all = tracker.formatReport( HotReloadReportFilter::All );
    SW_EXPECT_TRUE( all.find( "2 path(s), 1 stale" ) != string::npos );
    SW_EXPECT_TRUE( all.find( "Asset OK    game/a.material" ) != string::npos );
    SW_EXPECT_TRUE( all.find( "Shader STALE engine/shaders/a.hlsl" ) != string::npos );
    SW_EXPECT_TRUE( all.find( "applied=never - error X3000" ) != string::npos );
    const string staleOnly = tracker.formatReport( HotReloadReportFilter::StaleOnly );
    SW_EXPECT_TRUE( staleOnly.find( "game/a.material" ) == string::npos );
}

/** @brief [HotReloadTrackerSubsystemTest] 고정 용량: 상한을 넘으면 가장 오래 소식이 없던 경로가 빠진다 */
SW_TEST_CASE( HotReloadTrackerSubsystemTest, CapacityEvictsOldest )
{
    HotReloadTrackerSubsystem tracker;
    for ( uint32 index = 0; index <= HotReloadTrackerSubsystem::kMaxPathCount; ++index )
    {
        fixed_string<constant::buffer::kMax32> path;
        formatstring( path, "game/%#", index );
        tracker.record( HotReloadType::Asset, path.view(), ReloadResult::Reloaded );
    }
    const vector<HotReloadTrackerEntry> listEntry = HotReloadTrackerSubsystemTestAccess::copyEntries( tracker );
    SW_EXPECT_EQUAL( size_t( HotReloadTrackerSubsystem::kMaxPathCount ), listEntry.size() );
    for ( const HotReloadTrackerEntry& entry : listEntry )
    {
        SW_EXPECT_TRUE( entry._path != "game/0" );
    }
}

/**
 * @brief [HotReloadTrackerSubsystemTest] 묶음 리로드는 경로마다 가장 나쁜 결과 하나를 적는다 — 같은 파일의 변형 하나가 실패하면 다른 변형이 바이트가 같아도 그 파일은 낡았다
 * @details 결함: 셰이더 재컴파일이 변형마다 결과를 적어, 픽셀 셰이더의 실패 뒤에 바이트가 같은 정점 셰이더가 낡음을 풀었다(shader_reload 시나리오 Reload.StaleCount 0).
 */
SW_TEST_CASE( HotReloadTrackerSubsystemTest, BatchFoldsVariantsPerPath )
{
    HotReloadTrackerSubsystem tracker;
    tracker.recordBatch( HotReloadType::Shader, {
                                                    HotReloadTrackerSubsystem::BatchResult{"scratch/s/shaders/glow.hlsl", "PSMain: undeclared\nmore",    ChangeResult::Failed},
                                                    HotReloadTrackerSubsystem::BatchResult{"scratch/s/shaders/glow.hlsl",                         {}, ChangeResult::Unchanged},
                                                    HotReloadTrackerSubsystem::BatchResult{  "engine/shaders/other.hlsl",                         {}, ChangeResult::Unchanged}
    } );
    SW_EXPECT_TRUE( HotReloadTrackerSubsystemTestAccess::isStale( tracker, HotReloadType::Shader, "scratch/s/shaders/glow.hlsl" ) );
    SW_EXPECT_EQUAL( uint32( 1 ), tracker.countStale() );
    SW_EXPECT_EQUAL( uint32( 1 ), tracker.getFailedCount() );                         // 파일 하나의 실패다
    SW_EXPECT_EQUAL( uint32( 1 ), tracker.getAttemptCount( HotReloadType::Shader ) ); // 바뀌지 않은 낡지 않은 파일은 적지 않는다
    vector<HotReloadTrackerEntry> listEntry = HotReloadTrackerSubsystemTestAccess::copyEntries( tracker );
    SW_REQUIRE_EQUAL( size_t( 1 ), listEntry.size() );
    SW_EXPECT_EQUAL( string( "PSMain: undeclared" ), listEntry[0]._reason );

    // 되돌리면 변형이 모두 이전 바이트와 같다 — 낡음이 풀린다.
    tracker.recordBatch( HotReloadType::Shader, {
                                                    HotReloadTrackerSubsystem::BatchResult{"scratch/s/shaders/glow.hlsl", {}, ChangeResult::Unchanged},
                                                    HotReloadTrackerSubsystem::BatchResult{"scratch/s/shaders/glow.hlsl", {}, ChangeResult::Unchanged}
    } );
    SW_EXPECT_EQUAL( uint32( 0 ), tracker.countStale() );

    // 바뀐 변형과 실패한 변형이 섞이면 실패다.
    tracker.recordBatch( HotReloadType::Shader, {
                                                    HotReloadTrackerSubsystem::BatchResult{"scratch/s/shaders/glow.hlsl",            {}, ChangeResult::Changed},
                                                    HotReloadTrackerSubsystem::BatchResult{"scratch/s/shaders/glow.hlsl", "VSMain: bad",  ChangeResult::Failed}
    } );
    SW_EXPECT_TRUE( HotReloadTrackerSubsystemTestAccess::isStale( tracker, HotReloadType::Shader, "scratch/s/shaders/glow.hlsl" ) );
}

SW_TEST_FILE_END()
