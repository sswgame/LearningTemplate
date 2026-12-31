// 프레임 프로파일의 기계 판독 보고 — JSON 왕복과 칸 이름(회귀 스크립트가 읽는 계약).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Diagnostics/Profiling/FrameProfileReport.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"

#include "Framework/TestCaseRegistration.h"

#include "sw/config/ScriptReadMembers/FrameProfileReport.gen.h"

SW_TEST_FILE_BEGIN( TestFrameProfileReport )

using namespace sw;

namespace
{
    /** @brief JSON 글 @p text 에 키 @p pName 이 적혀 있는가. */
    bool hasKey( const string& text, const utf8* pName )
    {
        string quoted{ "\"" };
        quoted += pName;
        quoted += "\"";
        return text.find( quoted ) != string::npos;
    }
} // namespace

/** @brief [FrameProfileReportTest] 쓴 JSON 을 다시 읽으면 메타데이터 · 히치 · 할당 · 구간 표가 그대로 온다. 칸 이름은 스크립트가 읽는 계약이다 */
SW_TEST_CASE( FrameProfileReportTest, JSONRoundTrips )
{
    FrameProfileReport report;
    report._build                  = "Debug";
    report._rhiBackend             = "Vulkan";
    report._scene                  = "engine/scenes/empty.scene.xml";
    report._frames                 = 600;
    report._elapsedMicro           = 10000000;
    report._microPerFrame          = 16666;
    report._listWorstFrameMicro    = { 40000, 30000, 20000, 17000, 16900 };
    FrameProfileHitchCount hitch;
    hitch._thresholdMicro = 16667;
    hitch._frameCount     = 4;
    report._listHitchCount.push_back( hitch );
    report._allocationTracked      = 1;
    report._allocationsPerFrameX10 = 125;
    FrameProfileScopeSummary scope;
    scope._name             = "GT.Frame";
    scope._sampledFrames    = 40;
    scope._avgMicro         = 16000;
    scope._callsPerFrameX10 = 10;
    scope._idleWorkersX10   = 125;
    report._listWorkerBusyMicro = { 9000000, 0 };
    report._listScope.push_back( scope );
    report._p95FrameMicro     = 16650;
    report._peakResidentBytes = 5368709120;
    FrameProfileMemoryTag tag;
    tag._name        = "Texture";
    tag._peakBytes   = 300000000;
    tag._budgetBytes = 1073741824;
    tag._liveBytesFirst     = 1000;
    tag._liveBytesLast      = 2000;
    tag._slopeBytesPerRound = 125;
    report._scale           = 200;
    report._bMemoryBaseline = true;
    report._listMemoryTag.push_back( tag );

    const AbsolutePath path = test::TestRunner::makeScratchPath( "report.profile.json" );
    SW_REQUIRE_TRUE( report.saveToFile( path ) );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( path, text ).has_value() );
    SW_EXPECT_TRUE( text.find( "\"_allocationsPerFrameX10\"" ) != string::npos );
    // 부하 예산 비교기(Scripts/verify/load_budget.py)가 읽는 칸(Config/Dev/ScriptReadKeys.json)이 그 이름으로 직렬화된다(`PROPERTY( Name = … )` 로 갈리면 진다).
    for ( const utf8* pName : ScriptReadMember::kFrameProfileReport )
    {
        SW_EXPECT_TRUE_MSG( hasKey( text, pName ), pName );
    }
    for ( const utf8* pName : ScriptReadMember::kFrameProfileMemoryTag )
    {
        SW_EXPECT_TRUE_MSG( hasKey( text, pName ), pName );
    }
    for ( const utf8* pName : ScriptReadMember::kFrameProfileScopeSummary )
    {
        SW_EXPECT_TRUE_MSG( hasKey( text, pName ), pName );
    }
    SW_EXPECT_TRUE( text.find( "\"_schemaVersion\"" ) != string::npos );

    FrameProfileReport read;
    SW_REQUIRE_TRUE( JSONSerializer::deserialize( &read, *FrameProfileReport::StaticType(), text ).isRead() );
    SW_EXPECT_EQUAL( FrameProfileReport::kSchemaVersion, read._schemaVersion );
    SW_EXPECT_EQUAL( string( "Vulkan" ), read._rhiBackend );
    SW_EXPECT_EQUAL( int64( 600 ), read._frames );
    SW_REQUIRE_EQUAL( size_t( 5 ), read._listWorstFrameMicro.size() );
    SW_EXPECT_EQUAL( int64( 40000 ), read._listWorstFrameMicro[0] );
    SW_REQUIRE_EQUAL( size_t( 1 ), read._listHitchCount.size() );
    SW_EXPECT_EQUAL( int64( 16667 ), read._listHitchCount[0]._thresholdMicro );
    SW_EXPECT_EQUAL( int64( 4 ), read._listHitchCount[0]._frameCount );
    SW_EXPECT_EQUAL( int64( 125 ), read._allocationsPerFrameX10 );
    SW_REQUIRE_EQUAL( size_t( 1 ), read._listScope.size() );
    SW_EXPECT_EQUAL( string( "GT.Frame" ), read._listScope[0]._name );
    SW_EXPECT_EQUAL( int64( 40 ), read._listScope[0]._sampledFrames );
    SW_EXPECT_EQUAL( int64( 16000 ), read._listScope[0]._avgMicro );
    SW_EXPECT_EQUAL( int64( 125 ), read._listScope[0]._idleWorkersX10 );
    SW_REQUIRE_EQUAL( size_t( 2 ), read._listWorkerBusyMicro.size() );
    SW_EXPECT_EQUAL( int64( 9000000 ), read._listWorkerBusyMicro[0] );
    SW_EXPECT_EQUAL( int64( 16650 ), read._p95FrameMicro );
    SW_EXPECT_EQUAL( int64( 5368709120 ), read._peakResidentBytes );
    SW_REQUIRE_EQUAL( size_t( 1 ), read._listMemoryTag.size() );
    SW_EXPECT_EQUAL( string( "Texture" ), read._listMemoryTag[0]._name );
    SW_EXPECT_EQUAL( int64( 300000000 ), read._listMemoryTag[0]._peakBytes );
    SW_EXPECT_EQUAL( int64( 1073741824 ), read._listMemoryTag[0]._budgetBytes );
    SW_EXPECT_EQUAL( int64( 1000 ), read._listMemoryTag[0]._liveBytesFirst );
    SW_EXPECT_EQUAL( int64( 2000 ), read._listMemoryTag[0]._liveBytesLast );
    SW_EXPECT_EQUAL( int64( 125 ), read._listMemoryTag[0]._slopeBytesPerRound );
    SW_EXPECT_EQUAL( 200u, read._scale );
    SW_EXPECT_TRUE( read._bMemoryBaseline );
}

SW_TEST_FILE_END()
