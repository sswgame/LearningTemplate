// 비주얼 로그 파일(`*.vlog.json`) 읽기: 질의가 기대는 프레임 순서를 지키지 않은 파일은 거절하고, 저장한 파일은 같은 기록으로 돌아온다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/DebugDraw/VisualLoggerSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/DebugDraw/VisualLoggerSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestVisualLoggerFile )

using namespace sw;

/**
 * @brief [VisualLoggerFileTest] 기록 프레임이 줄거나 파일의 다음 프레임을 넘으면 거절하고 지금 기록을 그대로 둔다. 순서가 맞으면 읽는다
 * @details 변이: 읽기가 순서를 보지 않으면 `collect` 의 lower_bound 가 정렬되지 않은 범위를 받아 기록을 빠뜨리고, `tryGetFrameRange` 가 앞뒤 프레임을 거꾸로 낸다.
 */
SW_TEST_CASE( VisualLoggerFileTest, OutOfOrderFramesAreRefused )
{
    const auto writeLog = []( const utf8* pName, uint64 headerFrame, uint64 firstFrame, uint64 secondFrame ) -> AbsolutePath
    {
        const utf8* const                         pEntry = R"("object": 0, "category": "AI", "shape": "Text", "text": "t", "radius": 0, "position": [0, 0, 0], "extent": [0, 0, 0], "color": [1, 1, 1, 1])";
        StringBuilder<constant::buffer::kMax1024> text;
        text.appendFormat( R"({ "version": %#, "frame": %#, "entries": [ { "frame": %#, %# }, { "frame": %#, %# } ] })", VisualLoggerSubsystem::kFileFormat._version, headerFrame, firstFrame, pEntry,
                           secondFrame, pEntry );
        const AbsolutePath path = test::TestRunner::makeScratchPath( pName );
        SW_EXPECT_TRUE( FileUtil::writeFile( path, text.view() ).has_value() );
        return path;
    };

    VisualLoggerSubsystem logger;
    SW_REQUIRE_TRUE( VisualLoggerSubsystemTestAccess::loadFromFile( logger, writeLog( "ordered.vlog.json", 5, 2, 4 ) ) );
    uint64 firstFrame = 0;
    uint64 lastFrame  = 0;
    SW_REQUIRE_TRUE( logger.tryGetFrameRange( firstFrame, lastFrame ) );
    SW_EXPECT_EQUAL( uint64( 2 ), firstFrame );
    SW_EXPECT_EQUAL( uint64( 4 ), lastFrame );

    SW_EXPECT_LOG( "VisualLoggerSubsystem.VisualLogEntryBroken" );
    SW_EXPECT_FALSE( VisualLoggerSubsystemTestAccess::loadFromFile( logger, writeLog( "reversed.vlog.json", 5, 4, 2 ) ) );
    SW_EXPECT_FALSE( VisualLoggerSubsystemTestAccess::loadFromFile( logger, writeLog( "ahead.vlog.json", 3, 2, 4 ) ) ); // 다음에 적을 프레임보다 뒤다
    SW_EXPECT_EQUAL( size_t( 2 ), logger.getEntryCount() );
    SW_REQUIRE_TRUE( logger.tryGetFrameRange( firstFrame, lastFrame ) );
    SW_EXPECT_EQUAL( uint64( 2 ), firstFrame );
}

/**
 * @brief [VisualLoggerFileTest] 저장한 파일을 새 로거가 읽으면 프레임 · 오브젝트 · 분류 · 모양 · 자리 · 벡터 · 색 · 반지름 · 글이 모두 같다(빈 설명도 그대로다)
 */
SW_TEST_CASE( VisualLoggerFileTest, SavedEntriesReadBackTheSame )
{
    VisualLoggerSubsystem logger;
    logger.setEnabled( true );
    const float4 color{ 0.25f, 0.5f, 0.75f, 1.0f };
    VisualLoggerSubsystemTestAccess::logText( logger, 7, hashed_string( "AI" ), AbsolutePosition{
                                                                                    float3{ 1.0f, 2.0f, 3.0f }
    },
                                              "\"chase\"", color );
    VisualLoggerSubsystemTestAccess::endFrame( logger );
    VisualLoggerSubsystemTestAccess::logSphere( logger, 0, hashed_string( "Sense" ), AbsolutePosition{
                                                                                         float3{ -1.5f, 0.0f, 4.0f }
    },
                                                2.5f, color );
    VisualLoggerSubsystemTestAccess::logBox( logger, 9, hashed_string( "Move" ), AbsolutePosition{ float3{} }, float3{ 0.5f, 1.0f, 2.0f }, color, "box" );
    logger.setEnabled( false );

    const AbsolutePath path = test::TestRunner::makeScratchPath( "roundtrip.vlog.json" );
    SW_REQUIRE_TRUE( logger.saveToFile( path ) );
    VisualLoggerSubsystem reread;
    SW_REQUIRE_TRUE( VisualLoggerSubsystemTestAccess::loadFromFile( reread, path ) );
    SW_EXPECT_EQUAL( logger.getFrame(), reread.getFrame() );
    vector<VisualLogEntry> listWritten;
    vector<VisualLogEntry> listRead;
    VisualLoggerSubsystemTestAccess::collect( logger, 0, 1, 0, hashed_string{}, listWritten );
    VisualLoggerSubsystemTestAccess::collect( reread, 0, 1, 0, hashed_string{}, listRead );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listWritten.size() );
    SW_REQUIRE_EQUAL( listWritten.size(), listRead.size() );
    for ( size_t index = 0; index < listRead.size(); ++index )
    {
        const VisualLogEntry& written = listWritten[index];
        const VisualLogEntry& read    = listRead[index];
        SW_EXPECT_EQUAL( written._frame, read._frame );
        SW_EXPECT_EQUAL( written._objectID, read._objectID );
        SW_EXPECT_TRUE( written._category == read._category );
        SW_EXPECT_TRUE( written._shape == read._shape );
        SW_EXPECT_EQUAL( written._text, read._text );
        SW_EXPECT_TRUE( written._position._value == read._position._value );
        SW_EXPECT_TRUE( written._extent == read._extent );
        SW_EXPECT_TRUE( written._color == read._color );
        SW_EXPECT_EQUAL( written._radius, read._radius );
    }
}

SW_TEST_FILE_END()
