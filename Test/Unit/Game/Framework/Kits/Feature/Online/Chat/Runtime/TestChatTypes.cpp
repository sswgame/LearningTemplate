// ChatTypesTest — 채널 id 규칙: 종류 표의 모양마다의 종류, 이름 없는 id · 모르는 모양 · 글자 · 길이 거절, 만든 id(길드 · 파티 · 귓속말)가 규칙 안이고 옛 키 글과 같은 바이트이며
// 화면이 드는 채팅 기록(`ChatLog`)의 약한 참조도 본다. 귓속말 키는 두 계정의 순서와 무관하다. 서버는 받은 채널 id 를 이 함수로 거른다(ChatLogic).
#include "pch.h"

#include "Core/Memory/WeakRef.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatLog.h"
#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatTypes.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestChatTypes )

using namespace sw;

/** @brief [ChatTypesTest] 종류 표의 모양이 종류를 정하고, 이름 없는 id · 모르는 모양 · 숫자 칸이 아닌 길드 id · 허락하지 않은 글자 · 상한 + 1 은 거절한다 */
SW_TEST_CASE( ChatTypesTest, TryParseReadsTheTypeTableAndRejectsTheRest )
{
    // 틀리면: 표 줄이 종류와 어긋나면 종류 단언이, 이름 길이 · 숫자 칸 · 글자 · 상한 검사 중 하나를 빼면 해당 거짓 단언이 진다.
    ChatChannelType type = ChatChannelType::Count;
    SW_REQUIRE_TRUE( ChatChannelID::tryParse( "world.kr_1", type ) );
    SW_EXPECT_TRUE( type == ChatChannelType::World );
    SW_REQUIRE_TRUE( ChatChannelID::tryParse( "custom.trade", type ) );
    SW_EXPECT_TRUE( type == ChatChannelType::Custom );

    type = ChatChannelType::Count;
    SW_EXPECT_FALSE( ChatChannelID::tryParse( "world.", type ) );
    SW_EXPECT_FALSE( ChatChannelID::tryParse( "team.red", type ) );
    SW_EXPECT_FALSE( ChatChannelID::tryParse( "World.kr", type ) );
    SW_EXPECT_FALSE( ChatChannelID::tryParse( "world.kr-1", type ) );
    SW_EXPECT_FALSE( ChatChannelID::tryParse( "guild.1", type ) );
    SW_EXPECT_FALSE( ChatChannelID::tryParse( "whisper.x", type ) );
    SW_EXPECT_FALSE( ChatChannelID::tryParse( "whisper.0000000000000003.0000000000000002", type ) ); // 순서가 뒤집힌 쌍은 다른 채널이 된다
    SW_EXPECT_FALSE( ChatChannelID::tryParse( "", type ) );
    SW_EXPECT_TRUE( type == ChatChannelType::Count ); // 거절은 종류를 쓰지 않는다

    string longest{ "world." };
    longest.append( static_cast<size_t>( ChatLimit::kMaxChannelIDSize ) - longest.size(), 'a' );
    SW_EXPECT_TRUE( ChatChannelID::tryParse( longest, type ) );
    longest.push_back( 'a' );
    SW_EXPECT_FALSE( ChatChannelID::tryParse( longest, type ) );
}

/** @brief [ChatTypesTest] 만든 id 는 그 종류로 다시 읽히고 상한 안이며 옛 키 글과 같은 바이트다. 귓속말 키는 두 계정의 순서와 무관하다 */
SW_TEST_CASE( ChatTypesTest, MadeIDsParseBackAsTheirType )
{
    // 틀리면: 만들기가 상한을 넘는 id 를 내면(가장 큰 id) tryParse 가 거절해 REQUIRE 가, 모양 글이 옛 접두 · 구분과 다르면 표본 단언이(저장된 기록을 못 찾는다),
    //         귓속말 키가 순서를 따르면 같음 단언이 진다.
    ChatChannelType type = ChatChannelType::Count;
    SW_REQUIRE_TRUE( ChatChannelID::tryParse( ChatChannelID::makeGuild( ~0ull ), type ) );
    SW_EXPECT_TRUE( type == ChatChannelType::Guild );
    SW_REQUIRE_TRUE( ChatChannelID::tryParse( ChatChannelID::makeParty( 1 ), type ) );
    SW_EXPECT_TRUE( type == ChatChannelType::Party );
    SW_EXPECT_EQUAL( string( "guild.000000000000002a" ), ChatChannelID::makeGuild( 0x2a ) );
    SW_EXPECT_EQUAL( string( "party.0000000000000001" ), ChatChannelID::makeParty( 1 ) );

    const string whisper = ChatChannelID::makeWhisper( ~0ull, 2 );
    SW_EXPECT_EQUAL( string( "whisper.0000000000000002.ffffffffffffffff" ), whisper );
    SW_EXPECT_EQUAL( whisper, ChatChannelID::makeWhisper( 2, ~0ull ) );
    SW_REQUIRE_TRUE( ChatChannelID::tryParse( whisper, type ) );
    SW_EXPECT_TRUE( type == ChatChannelType::Whisper );
    AccountID low  = kInvalidAccountID;
    AccountID high = kInvalidAccountID;
    SW_REQUIRE_TRUE( ChatChannelID::tryParseWhisper( whisper, low, high ) );
    SW_EXPECT_EQUAL( AccountID( 2 ), low );
    SW_EXPECT_EQUAL( AccountID( ~0ull ), high );
    SW_EXPECT_TRUE( whisper != ChatChannelID::makeWhisper( 2, 3 ) );
}

/** @brief [ChatTypesTest] 화면이 든 약한 참조는 모델이 사라지면 빈다 — 화면(엔진 UI 소유)이 게임 쪽 모델보다 오래 살아도 사라진 모델을 부르지 않는다 */
SW_TEST_CASE( ChatTypesTest, ScreenReferenceEmptiesWhenTheModelIsDestroyed )
{
    WeakRef<ChatLog> reference;
    {
        ChatLog model;
        reference = WeakRef<ChatLog>{ model };
        SW_EXPECT_TRUE( reference.get() == &model );
    }
    SW_EXPECT_NULL( reference.get() );
}

SW_TEST_FILE_END()
