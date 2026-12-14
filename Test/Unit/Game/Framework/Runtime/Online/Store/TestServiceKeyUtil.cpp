// ServiceKeyUtilTest — 저장소 키 · 레코드 도우미: 고정폭 16 진 키의 순서 · 왕복과 거절(길이 · 대문자 · 글자),
// 강형 키(`ServiceKey`)의 만들기 · 읽기 · 접두 · 레이아웃 오류와 저장된 키 글 표본의 바이트 왕복,
// 길이 붙은 문자열의 상한 그대로 · 상한 + 1 · 잘린 몸, 토큰 글 허용 목록(상한 · 부호 · 거절할 바이트).
#include "pch.h"

#include "Core/Path/PathKey.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestServiceKeyUtil )

using namespace sw;

/** @brief [ServiceKeyUtilTest] 16 진 키는 16 자 소문자이고 키 사전순이 수 순서와 같으며, 읽기는 그 모양만 받는다 */
SW_TEST_CASE( ServiceKeyUtilTest, HexKeysAreFixedWidthLowercaseAndOrdered )
{
    // 틀리면: 0 을 채우지 않으면 길이 · 순서 단언이, 대문자 검사를 빼면 "ABCDEF..." 단언이(같은 값이 두 키가 된다), 길이 검사를 빼면 15 · 17 자 단언이 진다.
    SW_EXPECT_EQUAL( string( "0000000000000000" ), ServiceKeyUtil::makeHex64( 0 ) );
    SW_EXPECT_EQUAL( string( "00000000000000ff" ), ServiceKeyUtil::makeHex64( 0xff ) );
    SW_EXPECT_TRUE( ServiceKeyUtil::makeHex64( 0xf ) < ServiceKeyUtil::makeHex64( 0x10 ) );
    SW_EXPECT_TRUE( ServiceKeyUtil::makeHex64( 0x7fffffffffffffffull ) < ServiceKeyUtil::makeHex64( ~0ull ) );

    uint64 value = 0;
    SW_REQUIRE_TRUE( ServiceKeyUtil::parseHex64( ServiceKeyUtil::makeHex64( 0x0123456789abcdefull ), value ) );
    SW_EXPECT_EQUAL( uint64( 0x0123456789abcdefull ), value );
    SW_REQUIRE_TRUE( ServiceKeyUtil::parseHex64( "ffffffffffffffff", value ) );
    SW_EXPECT_EQUAL( uint64( ~0ull ), value );

    value = 7;
    SW_EXPECT_FALSE( ServiceKeyUtil::parseHex64( "0123456789ABCDEF", value ) );
    SW_EXPECT_FALSE( ServiceKeyUtil::parseHex64( "000000000000000", value ) );
    SW_EXPECT_FALSE( ServiceKeyUtil::parseHex64( "00000000000000000", value ) );
    SW_EXPECT_FALSE( ServiceKeyUtil::parseHex64( "000000000000000g", value ) );
    SW_EXPECT_FALSE( ServiceKeyUtil::parseHex64( "", value ) );
    SW_EXPECT_EQUAL( uint64( 7 ), value ); // 거절은 출력을 건드리지 않는다

    string key{ "sd/srv/" };
    ServiceKeyUtil::appendHex64( key, 0x2a );
    SW_EXPECT_EQUAL( string( "sd/srv/000000000000002a" ), key );
}

namespace
{
    struct TestPairKeyShape
    {
        static constexpr const utf8* kLayout = "%x/%x";
    };
    struct TestMixedKeyShape
    {
        static constexpr const utf8* kLayout = "lb/%s/%t.%x/end";
    };
    /** @brief 채팅 기록 키(`chat_history`)와 같은 모양이다. */
    struct TestHistoryKeyShape
    {
        static constexpr const utf8* kLayout = "%s/%t.%x.%x";
    };
    /** @brief 길드 꺼내기 허용 키(`social_guild_storage_grant`)와 같은 모양이다. */
    struct TestGrantKeyShape
    {
        static constexpr const utf8* kLayout = "%x/%x/%x/%s";
    };
    /** @brief 순위표 정산 작업 id 와 같은 모양이다. */
    struct TestJobKeyShape
    {
        static constexpr const utf8* kLayout = "lb.settle.%s.%h";
    };
} // namespace

/** @brief [ServiceKeyUtilTest] 강형 키는 모양 글대로 칸을 붙이고(접두 · 구분 · 꼬리 글자 그대로), 시각의 음수는 0 이다 */
SW_TEST_CASE( ServiceKeyUtilTest, ServiceKeyFollowsTheLayoutOfItsTable )
{
    // 틀리면: 칸 사이 글자를 빼먹으면 "/" · "." 단언이, 꼬리 글자를 붙이지 않으면 "/end" 단언이, 음수 시각을 그대로 바꾸면 "ffff…" 가 되어 0 단언이 진다.
    using MixedKey = ServiceKey<TestMixedKeyShape>;
    SW_EXPECT_EQUAL( string_view( "000000000000002a/00000000000000ff" ), ServiceKey<TestPairKeyShape>( uint64( 0x2a ), uint64( 0xff ) ).view() );
    const optional<MixedKey> mixed    = MixedKey::tryMake( string_view( "board" ), UnixMilliseconds{ 16 }, uint64( 3 ) );
    const optional<MixedKey> negative = MixedKey::tryMake( string_view( "b" ), UnixMilliseconds{ -5 }, uint64( 1 ) );
    SW_REQUIRE_TRUE( mixed.has_value() && negative.has_value() );
    SW_EXPECT_EQUAL( string_view( "lb/board/0000000000000010.0000000000000003/end" ), mixed->view() );
    SW_EXPECT_EQUAL( string_view( "lb/b/0000000000000000.0000000000000001/end" ), negative->view() );

    static_assert( ServiceKeyLayout::matches<uint64, uint64>( "%x/%x" ), "two hex parts" );
    static_assert( ServiceKeyLayout::matches<uint64>( "%x/%x" ) == false, "a missing part does not compile" );
    static_assert( ServiceKeyLayout::matches<string_view, uint64>( "%x/%x" ) == false, "text in a hex part does not compile" );
    static_assert( ServiceKeyLayout::matches<uint64, UnixMilliseconds>( "%x/%x" ) == false, "a time in a plain hex part does not compile" );
    static_assert( ServiceKeyLayout::matches<uint64>( "%q" ) == false, "an unknown part marker does not compile" );
    static_assert( ServiceKeyLayout::matches<uint32>( "%h" ), "a 32-bit part fits the 8-digit mark" );
    static_assert( ServiceKeyLayout::matches<uint64>( "%h" ) == false, "a 64-bit part does not fit the 8-digit mark" );
    static_assert( ServiceKeyLayout::matches<uint64>( "%x/%x", false ), "a prefix matches the leading parts" );
    static_assert( ServiceKeyLayout::isReadable( "%s%x" ) == false, "a text part needs a delimiter or the end" );
    static_assert( ServiceKeyLayout::isReadable( "%p/%s" ) == false, "a path part is read from the end, so no text part may follow it" );
    static_assert( ServiceKeyLayout::hasBoundedText<string_view>( "%s/%s" ), "a text part before a separator can fail" );
    static_assert( ServiceKeyLayout::hasBoundedText<uint64, string_view>( "%x/%s" ) == false, "a trailing text part takes any value" );
    static_assert( ServiceKeyLayout::hasBoundedText<string_view, uint64>( "%p/%x" ) == false, "a path part takes any value" );
}

namespace
{
    /** @brief 원장 잔액 키(`ledger_balance`)와 같은 모양이다. 두 칸 모두 바깥에서 온 글이다. */
    struct TestTwoTextKeyShape
    {
        static constexpr const utf8* kLayout = "%s/%s";
    };
    /** @brief 감사 줄 키(`service_audit`)와 같은 모양이다. */
    struct TestPathKeyShape
    {
        static constexpr const utf8* kLayout = "%p/%t/%x";
    };
} // namespace

/** @brief [ServiceKeyUtilTest] 바깥 글을 받는 글 칸은 구분 글자를 담으면 키 · 접두를 만들지 않아 다른 주인의 키와 겹치지 않고, 경로 칸은 구분 글자를 담아도 끝에서 세어 읽는다 */
SW_TEST_CASE( ServiceKeyUtilTest, BoundedTextRefusesItsSeparatorAndPathPartsCountFromTheEnd )
{
    // 틀리면: 만들기가 구분 글자를 보지 않으면 `a/b` 가 `a` 의 열거 접두 `a/` 에 걸려 없음 단언이, 경로 칸을 앞에서 끊으면 `liveops/spring.sale` 단언이 진다.
    using TwoTextKey = ServiceKey<TestTwoTextKeyShape>;
    SW_EXPECT_FALSE( TwoTextKey::tryMake( string_view( "a/b" ), string_view( "c" ) ).has_value() );
    SW_EXPECT_FALSE( TwoTextKey::tryMakePrefix( string_view( "a/b" ) ).has_value() );
    const optional<string> ownerPrefix = TwoTextKey::tryMakePrefix( string_view( "a" ) );
    SW_REQUIRE_TRUE( ownerPrefix.has_value() );
    SW_EXPECT_EQUAL( string( "a/" ), *ownerPrefix );
    const optional<TwoTextKey> own = TwoTextKey::tryMake( string_view( "a" ), string_view( "b/c" ) ); // 끝 칸은 구분 글자를 담아도 키 끝까지다
    SW_REQUIRE_TRUE( own.has_value() );
    string_view owner;
    string_view rest;
    SW_REQUIRE_TRUE( TwoTextKey::tryParse( own->view(), owner, rest ) );
    SW_EXPECT_EQUAL( string_view( "a" ), owner );
    SW_EXPECT_EQUAL( string_view( "b/c" ), rest );

    using PathKey = ServiceKey<TestPathKeyShape>;
    const PathKey path( string_view( "liveops/spring.sale" ), UnixMilliseconds{ 16 }, uint64( 3 ) );
    SW_EXPECT_EQUAL( string_view( "liveops/spring.sale/0000000000000010/0000000000000003" ), path.view() );
    string_view      subject;
    UnixMilliseconds time{};
    uint64           unique = 0;
    SW_REQUIRE_TRUE( PathKey::tryParse( path.view(), subject, time, unique ) );
    SW_EXPECT_EQUAL( string_view( "liveops/spring.sale" ), subject );
    SW_EXPECT_EQUAL( int64( 16 ), time.count() );
    SW_EXPECT_EQUAL( uint64( 3 ), unique );
    SW_EXPECT_FALSE( PathKey::tryParse( "0000000000000010/0000000000000003", subject, time, unique ) ); // 꼬리 폭보다 짧다
    SW_EXPECT_FALSE( PathKey::tryParse( "a.0000000000000010/0000000000000003", subject, time, unique ) ); // 꼬리 앞 구분 글자가 다르다
}

/** @brief [ServiceKeyUtilTest] 읽기는 모양 그대로인 키만 받고 거절하면 출력을 건드리지 않으며, 접두는 앞 칸과 그 뒤 구분 글자까지이고, 글 칸이 구분 글자를 담으면 만들기가 레이아웃 오류다 */
SW_TEST_CASE( ServiceKeyUtilTest, ServiceKeyParsesOnlyItsLayout )
{
    // 틀리면: 길이를 보지 않으면 짧은 키 단언이(범위 밖 읽기), 구분 글자를 보지 않으면 "." 단언이, 끝을 보지 않으면 꼬리 글자 단언이,
    //         좁은 형식의 범위를 보지 않으면 uint32 단언이, 글 칸 검사를 빼면 tryMake 단언이 진다.
    using PairKey = ServiceKey<TestPairKeyShape>;
    uint64 first  = 0;
    uint64 second = 0;
    SW_REQUIRE_TRUE( PairKey::tryParse( PairKey( uint64( 7 ), uint64( 9 ) ).view(), first, second ) );
    SW_EXPECT_EQUAL( uint64( 7 ), first );
    SW_EXPECT_EQUAL( uint64( 9 ), second );

    first = 1;
    SW_EXPECT_FALSE( PairKey::tryParse( "", first, second ) );
    SW_EXPECT_FALSE( PairKey::tryParse( "0000000000000007", first, second ) );
    SW_EXPECT_FALSE( PairKey::tryParse( "0000000000000007.0000000000000009", first, second ) );
    SW_EXPECT_FALSE( PairKey::tryParse( "0000000000000007/0000000000000009/", first, second ) );
    SW_EXPECT_FALSE( PairKey::tryParse( "0000000000000007/000000000000000G", first, second ) );
    SW_EXPECT_EQUAL( uint64( 1 ), first );

    uint32 narrow = 0;
    SW_EXPECT_FALSE( PairKey::tryParse( "0000000100000000/0000000000000009", narrow, second ) );

    using JobKey = ServiceKey<TestJobKeyShape>;
    string_view board;
    uint32      season = 0;
    SW_EXPECT_FALSE( JobKey::tryParse( "lb.settle.a.b.00000001", board, season ) ); // 보드 칸은 첫 '.' 까지라 꼬리가 모양과 다르다
    SW_EXPECT_FALSE( JobKey::tryParse( "lb.settle.a.0000001", board, season ) );
    SW_EXPECT_FALSE( JobKey::tryParse( "lb.settle.a.00000001.", board, season ) );
    SW_EXPECT_FALSE( JobKey::tryMake( string_view( "a.b" ), uint32( 1 ) ).has_value() );
    const optional<JobKey> made = JobKey::tryMake( string_view( "a_b" ), uint32( 0x2a ) );
    SW_REQUIRE_TRUE( made.has_value() );
    SW_EXPECT_EQUAL( string_view( "lb.settle.a_b.0000002a" ), made->view() );

    SW_EXPECT_EQUAL( string( "000000000000000a/" ), ServiceKey<TestGrantKeyShape>::makePrefix( uint64( 10 ) ) );
    SW_EXPECT_EQUAL( string( "lb/" ), ServiceKey<TestMixedKeyShape>::makePrefix() );
    const optional<string> historyPrefix = ServiceKey<TestHistoryKeyShape>::tryMakePrefix( string_view( "world.kr" ) );
    SW_REQUIRE_TRUE( historyPrefix.has_value() );
    SW_EXPECT_EQUAL( string( "world.kr/" ), *historyPrefix );
}

/** @brief [ServiceKeyUtilTest] 옛 손 조립이 저장한 키 글 표본을 읽어 다시 만들면 같은 바이트다 */
SW_TEST_CASE( ServiceKeyUtilTest, StoredKeySamplesRoundTripByteForByte )
{
    // 틀리면: 칸 폭(16 · 8자) · 구분 글자 · 글 칸의 끝을 잘못 읽거나 붙이면 표본마다 같음 단언이 진다. 표본은 저장소에 이미 있는 키 꼴이라 바뀌면 옛 레코드를 못 찾는다.
    const string_view history = "world.kr_1/0000018c2b3a4f00.0000000000000002.0000000000000007";
    string_view       channel;
    UnixMilliseconds  sent{};
    uint64            server   = 0;
    uint32            sequence = 0;
    SW_REQUIRE_TRUE( ServiceKey<TestHistoryKeyShape>::tryParse( history, channel, sent, server, sequence ) );
    SW_EXPECT_EQUAL( string_view( "world.kr_1" ), channel );
    SW_EXPECT_EQUAL( int64( 0x18c2b3a4f00 ), sent.count() );
    SW_EXPECT_EQUAL( uint32( 7 ), sequence );
    const optional<ServiceKey<TestHistoryKeyShape>> historyMade = ServiceKey<TestHistoryKeyShape>::tryMake( channel, sent, server, sequence );
    SW_REQUIRE_TRUE( historyMade.has_value() );
    SW_EXPECT_EQUAL( history, historyMade->view() );

    const string_view grant = "000000000000000a/000000000000000b/000000000000000c/gold.coin";
    uint64            guild     = 0;
    uint64            depositor = 0;
    uint64            grantee   = 0;
    string_view       asset;
    SW_REQUIRE_TRUE( ServiceKey<TestGrantKeyShape>::tryParse( grant, guild, depositor, grantee, asset ) );
    SW_EXPECT_EQUAL( uint64( 12 ), grantee );
    SW_EXPECT_EQUAL( string_view( "gold.coin" ), asset );
    SW_EXPECT_EQUAL( grant, ServiceKey<TestGrantKeyShape>( guild, depositor, grantee, asset ).view() );

    const string_view job = "lb.settle.season.00000001";
    string_view       board;
    uint32            season = 0;
    SW_REQUIRE_TRUE( ServiceKey<TestJobKeyShape>::tryParse( job, board, season ) );
    SW_EXPECT_EQUAL( string_view( "season" ), board );
    SW_EXPECT_EQUAL( uint32( 1 ), season );
    const optional<ServiceKey<TestJobKeyShape>> jobMade = ServiceKey<TestJobKeyShape>::tryMake( board, season );
    SW_REQUIRE_TRUE( jobMade.has_value() );
    SW_EXPECT_EQUAL( job, jobMade->view() );
}

namespace
{
    // 아래 모양 글은 각 표의 kLayout 을 그대로 옮긴 것이다(친구 줄 · 막음 역색인, 통계 · 업적 · 계정 연동, 업적 보상 멱등 키, TTL 색인, 우편, 버스 채널, 관계 개수, 푸시 기기).
    struct TestAccountPairKeyShape
    {
        static constexpr const utf8* kLayout = "%x/%x";
    };
    struct TestAccountNameKeyShape
    {
        static constexpr const utf8* kLayout = "%x/%s";
    };
    struct TestAchievementMailKeyShape
    {
        static constexpr const utf8* kLayout = "ach.%x.%s";
    };
    struct TestTTLIndexKeyShape
    {
        static constexpr const utf8* kLayout = "%t/%s";
    };
    struct TestMailItemKeyShape
    {
        static constexpr const utf8* kLayout = "%x/%t.%x";
    };
    struct TestBusChannelShape
    {
        static constexpr const utf8* kLayout = "bus:%s";
    };
    struct TestCountKeyShape
    {
        static constexpr const utf8* kLayout = "%x";
    };
    struct TestDeviceKeyShape
    {
        static constexpr const utf8* kLayout = "%x/%s.%x";
    };
} // namespace

/** @brief [ServiceKeyUtilTest] 손 자르기로 읽던 표(친구 · 순위표 통계 · 업적 · 로그인 연동 · TTL 색인 · 우편 · 버스 채널)의 저장 키 표본을 모양으로 읽어 다시 만들면 같은 바이트다 */
SW_TEST_CASE( ServiceKeyUtilTest, HandSlicedKeySamplesRoundTripByteForByte )
{
    // 틀리면: 모양 글이 옛 조립(appendFormat "%#/%#" · "ach.%#.%#" · 접두 상수 "bus:")과 한 글자라도 다르면 같음 단언이, 끝 글 칸이 구분 글자에서 끊기면 이름 단언이 진다.
    const string_view link  = "000000000000000b/000000000000000c";
    uint64            owner = 0;
    uint64            other = 0;
    SW_REQUIRE_TRUE( ServiceKey<TestAccountPairKeyShape>::tryParse( link, owner, other ) );
    SW_EXPECT_EQUAL( uint64( 12 ), other );
    SW_EXPECT_EQUAL( link, ServiceKey<TestAccountPairKeyShape>( owner, other ).view() );
    SW_EXPECT_EQUAL( string( "000000000000000b/" ), ServiceKey<TestAccountPairKeyShape>::makePrefix( uint64( 11 ) ) );

    const string_view stat = "000000000000000b/kills.total/2";
    string_view       name;
    SW_REQUIRE_TRUE( ServiceKey<TestAccountNameKeyShape>::tryParse( stat, owner, name ) );
    SW_EXPECT_EQUAL( string_view( "kills.total/2" ), name ); // 끝 칸은 구분 글자를 담아도 키 끝까지다
    SW_EXPECT_EQUAL( stat, ServiceKey<TestAccountNameKeyShape>( owner, name ).view() );

    const string_view mail = "ach.000000000000000b.first_win";
    SW_REQUIRE_TRUE( ServiceKey<TestAchievementMailKeyShape>::tryParse( mail, owner, name ) );
    SW_EXPECT_EQUAL( string_view( "first_win" ), name );
    SW_EXPECT_EQUAL( mail, ServiceKey<TestAchievementMailKeyShape>( owner, name ).view() );

    const string_view ttl = "0000018c2b3a4f00/000000000000000b/0000018c2b3a4f00.00000000000000ff";
    UnixMilliseconds  time{};
    string_view       target;
    SW_REQUIRE_TRUE( ServiceKey<TestTTLIndexKeyShape>::tryParse( ttl, time, target ) );
    SW_EXPECT_EQUAL( string_view( "000000000000000b/0000018c2b3a4f00.00000000000000ff" ), target );
    SW_EXPECT_EQUAL( ttl, ServiceKey<TestTTLIndexKeyShape>( time, target ).view() );

    uint64 recipient = 0;
    uint64 hash      = 0;
    SW_REQUIRE_TRUE( ServiceKey<TestMailItemKeyShape>::tryParse( target, recipient, time, hash ) );
    SW_EXPECT_EQUAL( uint64( 11 ), recipient );
    SW_EXPECT_EQUAL( int64( 0x18c2b3a4f00 ), time.count() );
    SW_EXPECT_EQUAL( target, ServiceKey<TestMailItemKeyShape>( recipient, time, hash ).view() );

    const string_view channel = "bus:chat.server.1";
    string_view       topic;
    SW_REQUIRE_TRUE( ServiceKey<TestBusChannelShape>::tryParse( channel, topic ) );
    SW_EXPECT_EQUAL( string_view( "chat.server.1" ), topic );
    SW_EXPECT_EQUAL( channel, ServiceKey<TestBusChannelShape>( topic ).view() );

    // 손 조립하던 계정 접두("%#/" + makeHex64)와 개수 키(makeHex64)도 모양에서 나온 글이 같은 바이트다
    const string_view count = "000000000000000b";
    SW_REQUIRE_TRUE( ServiceKey<TestCountKeyShape>::tryParse( count, owner ) );
    SW_EXPECT_EQUAL( count, ServiceKey<TestCountKeyShape>( owner ).view() );
    SW_EXPECT_EQUAL( string( "000000000000000b/" ), ServiceKey<TestMailItemKeyShape>::makePrefix( uint64( 11 ) ) );
    const string_view device = "000000000000000b/fcm.00000000000000ff";
    string_view       provider;
    SW_REQUIRE_TRUE( ServiceKey<TestDeviceKeyShape>::tryParse( device, owner, provider, hash ) );
    SW_EXPECT_EQUAL( string_view( "fcm" ), provider );
    const optional<ServiceKey<TestDeviceKeyShape>> deviceMade = ServiceKey<TestDeviceKeyShape>::tryMake( owner, provider, hash );
    SW_REQUIRE_TRUE( deviceMade.has_value() );
    SW_EXPECT_EQUAL( device, deviceMade->view() );
    SW_EXPECT_EQUAL( string( "000000000000000b/" ), ServiceKey<TestDeviceKeyShape>::makePrefix( uint64( 11 ) ) );
}

/** @brief [ServiceKeyUtilTest] 길이 붙은 문자열은 상한 그대로를 받고, 상한 + 1 과 길이보다 짧은 몸은 거절한다 */
SW_TEST_CASE( ServiceKeyUtilTest, ReadStringHonoursTheCapAndTheBody )
{
    // 틀리면: 상한을 보지 않으면 상한 + 1 단언이, 몸 길이를 보지 않으면 잘린 몸 단언이 진다.
    BitWriter writer;
    ServiceKeyUtil::writeString( writer, "abcd" );
    const vector<uint8> bytes = writer.releaseBytes();

    string    text;
    BitReader atCap( bytes.data(), static_cast<int32>( bytes.size() ) );
    SW_REQUIRE_TRUE( ServiceKeyUtil::readString( atCap, 4, text ) );
    SW_EXPECT_EQUAL( string( "abcd" ), text );

    BitReader oversized( bytes.data(), static_cast<int32>( bytes.size() ) );
    SW_EXPECT_FALSE( ServiceKeyUtil::readString( oversized, 3, text ) );

    BitReader truncated( bytes.data(), static_cast<int32>( bytes.size() ) - 1 );
    SW_EXPECT_FALSE( ServiceKeyUtil::readString( truncated, 4, text ) );
}

/** @brief [ServiceKeyUtilTest] 토큰 글은 소문자 · 숫자 · 넘긴 부호만 받고, 빈 글 · 상한 넘김 · 그 밖의 바이트(대문자 · 공백 · 널 · 비 ASCII · 넘기지 않은 부호)는 거절한다 */
SW_TEST_CASE( ServiceKeyUtilTest, TokenTextIsAnAllowlistWithACap )
{
    // 틀리면: 허용 목록이 넓어지면(대문자 · 경로 부호 · 널) 거절 단언이, 상한을 보지 않으면 상한 + 1 단언이, 부호 목록을 보지 않으면 "a.b" 단언이 진다.
    SW_EXPECT_TRUE( StringUtil::isTokenText( "abc_09", 6, "_" ) );
    SW_EXPECT_TRUE( StringUtil::isTokenText( "a.b", 8, "_." ) );
    SW_EXPECT_TRUE( StringUtil::isTokenText( "a/b:c-d", 8, "_.:/-" ) );
    SW_EXPECT_TRUE( StringUtil::isTokenText( "abc", 3, "" ) ); // 상한 그대로

    SW_EXPECT_FALSE( StringUtil::isTokenText( "", 8, "_." ) );
    SW_EXPECT_FALSE( StringUtil::isTokenText( "abcd", 3, "_." ) ); // 상한 + 1
    SW_EXPECT_FALSE( StringUtil::isTokenText( "a.b", 8, "_" ) );   // 넘기지 않은 부호
    SW_EXPECT_FALSE( StringUtil::isTokenText( "Abc", 8, "_." ) );  // 대문자 — 같은 값이 두 키가 된다
    SW_EXPECT_FALSE( StringUtil::isTokenText( "a b", 8, "_." ) );
    SW_EXPECT_FALSE( StringUtil::isTokenText( "a/b", 8, "_." ) ); // 경로 부호는 넘긴 곳에서만
    SW_EXPECT_FALSE( StringUtil::isTokenText( string_view( "a\0b", 3 ), 8, "_." ) );
    SW_EXPECT_FALSE( StringUtil::isTokenText( "a\xc3\xa9", 8, "_." ) ); // 비 ASCII 바이트
}

SW_TEST_FILE_END()
