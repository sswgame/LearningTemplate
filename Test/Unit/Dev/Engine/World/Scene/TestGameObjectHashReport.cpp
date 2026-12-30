// GameObjectHashReport — 오브젝트별 상태 해시 글(여러 줄 · 틱 · 한 줄 판)의 되읽기와 거절, 한 줄 상한.
#include "pch.h"

#include "Core/String/DebugReplyLine.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/World/Scene/GameObjectHashReport.h"

#include "Engine/World/Scene/GameObjectHash.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGameObjectHashReport )

using namespace sw;

/**
 * @brief [GameObjectHashReportTest] 오브젝트별 해시 글은 이름에 공백이 있어도 되읽히고, 형식이 다른 글은 거절한다
 * @details 어긋난 틱에서 두 프로세스의 `state.objects` 답을 견줘 어느 오브젝트가 다른지 찾는 길이다.
 */
SW_TEST_CASE( GameObjectHashReportTest, AnObjectReportRoundTripsNamesWithSpaces )
{
    const vector<GameObjectHash> listObject = {
        GameObjectHash{       "Door", 0x1111ull},
        GameObjectHash{"Spawn Point", 0x3333ull}
    };
    string text;
    GameObjectHashReport::writeObjectReport( listObject, text );
    vector<GameObjectHash> listParsed;
    SW_REQUIRE_TRUE( GameObjectHashReport::parseObjectReport( text, listParsed ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listParsed.size() );
    SW_EXPECT_TRUE( listParsed[1]._name == "Spawn Point" );
    SW_EXPECT_EQUAL( uint64( 0x3333ull ), listParsed[1]._hash );

    SW_EXPECT_FALSE( GameObjectHashReport::parseObjectReport( "not a hash line\n", listParsed ) );
    SW_EXPECT_TRUE( listParsed.empty() );
}

/**
 * @brief [GameObjectHashReportTest] 틱을 단 오브젝트 목록은 틱과 함께 되읽히고, 틱 머리가 없거나 숫자가 아니면 거절한다
 */
SW_TEST_CASE( GameObjectHashReportTest, ATickedObjectReportRoundTripsAndRejectsAMissingTick )
{
    const vector<GameObjectHash> listObject = {
        GameObjectHash{"Door", 0x1111ull},
        GameObjectHash{"Hero", 0x2222ull}
    };
    string text;
    GameObjectHashReport::writeTickedObjectReport( 42, listObject, text );
    uint64                 tick = 0;
    vector<GameObjectHash> listParsed;
    SW_REQUIRE_TRUE( GameObjectHashReport::parseTickedObjectReport( text, tick, listParsed ) );
    SW_EXPECT_EQUAL( uint64( 42 ), tick );
    SW_REQUIRE_EQUAL( size_t( 2 ), listParsed.size() );
    SW_EXPECT_TRUE( listParsed[1]._name == "Hero" );

    string plain;
    GameObjectHashReport::writeObjectReport( listObject, plain );
    SW_EXPECT_FALSE( GameObjectHashReport::parseTickedObjectReport( plain, tick, listParsed ) );
    SW_EXPECT_FALSE( GameObjectHashReport::parseTickedObjectReport( "tick x\n", tick, listParsed ) );
    SW_EXPECT_TRUE( listParsed.empty() );
}

/**
 * @brief [GameObjectHashReportTest] 한 줄 판 오브젝트 목록은 공백 · 쉼표 · 콜론 · 퍼센트가 든 이름도 로그 꼬리가 붙은 채 되읽히고, 항목이 틀리면 거절한다
 * @details 표준 입력 명령의 답은 로그 한 줄로만 나가므로(클라이언트 칸이 이 길로 읽는다) 여러 줄 판을 쓸 수 없다.
 */
SW_TEST_CASE( GameObjectHashReportTest, AnObjectLineRoundTripsAwkwardNamesInsideALogLine )
{
    const vector<GameObjectHash> listObject = {
        GameObjectHash{ "Door 1", 0x1111ull},
        GameObjectHash{"a,b:c%d", 0x2222ull}
    };
    string line;
    SW_REQUIRE_TRUE( GameObjectHashReport::writeObjectReportLine( 42, listObject, line ) );
    SW_EXPECT_TRUE( line.find( '\n' ) == string::npos );
    uint64                                   tick = 0;
    vector<GameObjectHash>                   listParsed;
    StringBuilder<constant::buffer::kMax256> logLine;
    logLine.appendFormat( "[12:00:00][Info] %# (client)", line );
    SW_REQUIRE_TRUE( GameObjectHashReport::tryParseObjectReportLine( logLine.view(), tick, listParsed ) );
    SW_EXPECT_EQUAL( uint64( 42 ), tick );
    SW_REQUIRE_EQUAL( size_t( 2 ), listParsed.size() );
    SW_EXPECT_TRUE( listParsed[0]._name == "Door 1" && listParsed[0]._hash == 0x1111ull );
    SW_EXPECT_TRUE( listParsed[1]._name == "a,b:c%d" && listParsed[1]._hash == 0x2222ull );

    SW_REQUIRE_TRUE( GameObjectHashReport::writeObjectReportLine( 7, {}, line ) );
    SW_REQUIRE_TRUE( GameObjectHashReport::tryParseObjectReportLine( line, tick, listParsed ) );
    SW_EXPECT_TRUE( listParsed.empty() );
    SW_EXPECT_EQUAL( uint64( 7 ), tick );

    SW_EXPECT_FALSE( GameObjectHashReport::tryParseObjectReportLine( "no prefix 1 2", tick, listParsed ) );
    fixed_string<constant::buffer::kMax64> badLine;
    formatstring( badLine, "%# 5 zz:Door", GameObjectHashReport::kObjectReportLinePrefix );
    SW_EXPECT_FALSE( GameObjectHashReport::tryParseObjectReportLine( badLine, tick, listParsed ) );
    fixed_string<constant::buffer::kMax64> badNameLine;
    formatstring( badNameLine, "%# 5 00000000000000aa:Do%%2", GameObjectHashReport::kObjectReportLinePrefix );
    SW_EXPECT_FALSE( GameObjectHashReport::tryParseObjectReportLine( badNameLine, tick, listParsed ) );
    SW_EXPECT_TRUE( listParsed.empty() );
}

/** @brief [GameObjectHashReportTest] 한 줄 상한(`DebugReplyLine::kMaxBytes`)을 넘는 목록은 쓰는 쪽이 오류로 멈추고, 읽는 쪽도 넘는 줄을 거절한다 */
SW_TEST_CASE( GameObjectHashReportTest, AnObjectLineOverTheLimitIsAnErrorOnBothSides )
{
    SW_EXPECT_LOG( "State.ReportLineTooLong" ); // 쓰는 쪽이 멈출 때 알린다
    // 오브젝트 하나가 `<16자리>:<이름>,` — 이름 8 글자면 26 바이트다.
    vector<GameObjectHash> listObject;
    for ( size_t index = 0; index < DebugReplyLine::kMaxBytes / 26 + 8; ++index )
    {
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "Obj%#", 10000 + index );
        listObject.push_back( GameObjectHash{ textBuilder.toString(), index } );
    }
    string line = "stale";
    SW_EXPECT_FALSE( GameObjectHashReport::writeObjectReportLine( 1, listObject, line ) );
    SW_EXPECT_TRUE( line.empty() ); // 반쯤 쓴 줄을 남기지 않는다

    // 상한 안의 목록은 쓰이고 되읽힌다.
    listObject.resize( 20 );
    SW_REQUIRE_TRUE( GameObjectHashReport::writeObjectReportLine( 1, listObject, line ) );
    SW_EXPECT_TRUE( line.size() <= DebugReplyLine::kMaxBytes );
    uint64                 tick = 0;
    vector<GameObjectHash> listParsed;
    SW_EXPECT_TRUE( GameObjectHashReport::tryParseObjectReportLine( line, tick, listParsed ) );
    SW_EXPECT_EQUAL( size_t( 20 ), listParsed.size() );

    // 읽는 쪽: 같은 상수를 넘는 줄(유효한 항목이라도)은 거절한다.
    string tooLong( GameObjectHashReport::kObjectReportLinePrefix );
    tooLong += " 1 ";
    while ( tooLong.size() <= DebugReplyLine::kMaxBytes )
    {
        tooLong += "00000000000000aa:Door,";
    }
    tooLong.pop_back();
    SW_EXPECT_FALSE( GameObjectHashReport::tryParseObjectReportLine( tooLong, tick, listParsed ) );
    SW_EXPECT_TRUE( listParsed.empty() );
}

SW_TEST_FILE_END()
