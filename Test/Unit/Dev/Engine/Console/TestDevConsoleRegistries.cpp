// DevConsoleRegistryTest — 개발 명령 · 디버그 HUD 레지스트리: 등록 규칙, 찾기 · 이름 모으기, 인자 읽기, HUD 켜짐 상태 글(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace
{
    DevCommandResult doNothingCommand( const vector<string>& /*listArgument*/ )
    {
        return DevCommandReply::ok( string{} );
    }

    void writeNothing( DebugHUDSectionWriter& /*writer*/ )
    {
    }

    DevCommandRegistration makeCommand( const utf8* pName )
    {
        return DevCommandRegistration{ pName, "usage", "help", &doNothingCommand, nullptr };
    }

    DebugHUDSectionRegistration makeSection( const utf8* pName, int32 order = 0, uint8 flags = DebugHUDSectionFlag::kNone )
    {
        return DebugHUDSectionRegistration{ pName, "Title", &writeNothing, order, flags };
    }
} // namespace

/** @brief [DevConsoleRegistryTest] 남길 줄은 등록이 비밀로 밝힌 자리만 가린다 — 자리 이름이 무엇이든(`<ticket>`) 가리고, 낱말이 밀리면 그 자리부터 모두 가리고, 비밀이 없는 명령의 줄은 그대로다 */
SW_TEST_CASE( DevConsoleRegistryTest, MaskedLineHidesSecretArguments )
{
    // 틀리면: 가리지 않으면 비밀번호가 로그 파일에 남고, 자리를 하나 어긋나 세면 계정 이름이 가려지고 비밀번호가 남는다.
    const DevCommandRegistration login{ "net.login", "net.login <host:port> <account> <password> [build]", "help", &doNothingCommand, nullptr, nullptr, nullptr, 1u << 3 };
    SW_EXPECT_EQUAL( string( "net.login 127.0.0.1:1 alice *** 1.0.0" ), DevCommandRegistrySubsystem::makeMaskedLine( login, "net.login 127.0.0.1:1 alice hunter2 1.0.0" ) );
    SW_EXPECT_EQUAL( string( "net.login 127.0.0.1:1 alice ***" ), DevCommandRegistrySubsystem::makeMaskedLine( login, "net.login 127.0.0.1:1 alice \"two words\"" ) );
    SW_EXPECT_EQUAL( string( "net.login 127.0.0.1:1 alice *** *** ***" ), DevCommandRegistrySubsystem::makeMaskedLine( login, "net.login 127.0.0.1:1 alice two words 1.0.0" ) );
    SW_EXPECT_EQUAL( string( "net.login 127.0.0.1:1" ), DevCommandRegistrySubsystem::makeMaskedLine( login, "net.login 127.0.0.1:1" ) );

    // 자리 이름으로 짐작하던 때는 `password` · `secret` 이 아닌 이름의 토큰 · 티켓이 로그에 그대로 남았다.
    const DevCommandRegistration redeem{ "net.redeem", "net.redeem <ticket> <server>", "help", &doNothingCommand, nullptr, nullptr, nullptr, 1u << 1 };
    SW_EXPECT_EQUAL( string( "net.redeem *** eu-1" ), DevCommandRegistrySubsystem::makeMaskedLine( redeem, "net.redeem 0123abcd eu-1" ) );

    const DevCommandRegistration plain{ "teleport", "teleport <object> <x>", "help", &doNothingCommand, nullptr };
    SW_EXPECT_EQUAL( string( "teleport  Player  \"1\"" ), DevCommandRegistrySubsystem::makeMaskedLine( plain, "teleport  Player  \"1\"" ) );
}

/**
 * @brief [DevConsoleRegistryTest] 명령: 이름은 대소문자를 가리지 않고 둘째 등록은 거절한다. 이름이나 본문이 없으면 받지 않고 사유를 로그로 남긴다. 뺀 뒤에는 찾지 못한다
 * @details 음성 대조: 빈 이름 · 본문 없는 줄을 로그 없이 거절하면 아래 두 로그 선언이 채워지지 않아 진다(등록자가 그 명령 없이 조용히 기동하던 결함).
 */
SW_TEST_CASE( DevConsoleRegistryTest, CommandRegistration )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    SW_EXPECT_LOG( "Registration.EmptyName" );
    SW_EXPECT_LOG( "Registration.NullItem" );
    DevCommandRegistrySubsystem  registry;
    const DevCommandRegistration first  = makeCommand( "debug.draw" );
    const DevCommandRegistration second = makeCommand( "DEBUG.DRAW" );
    SW_REQUIRE_TRUE( registry.registerEntry( &first ) );
    SW_EXPECT_FALSE( registry.registerEntry( &second ) );
    SW_EXPECT_TRUE( registry.findCommand( "Debug.Draw" ) == &first );
    SW_EXPECT_EQUAL( uint32( 1 ), registry.getCount() );

    SW_EXPECT_FALSE( registry.registerEntry( nullptr ) );
    const DevCommandRegistration noName = makeCommand( "" );
    SW_EXPECT_FALSE( registry.registerEntry( &noName ) );
    const DevCommandRegistration noBody{ "nobody", "", "", nullptr, nullptr };
    SW_EXPECT_FALSE( registry.registerEntry( &noBody ) );

    registry.unregisterEntry( &second ); // 등록되지 않은 줄은 아무 일도 없다
    SW_EXPECT_EQUAL( uint32( 1 ), registry.getCount() );
    registry.unregisterEntry( &first );
    SW_EXPECT_TRUE( registry.findCommand( "debug.draw" ) == nullptr );
}

/** @brief [DevConsoleRegistryTest] 이름 모으기는 접두어(대소문자 무시)로 거르고 사전순이다 */
SW_TEST_CASE( DevConsoleRegistryTest, CollectNamesByPrefix )
{
    DevCommandRegistrySubsystem  registry;
    const DevCommandRegistration zebra = makeCommand( "net.zebra" );
    const DevCommandRegistration alpha = makeCommand( "net.alpha" );
    const DevCommandRegistration other = makeCommand( "hud" );
    SW_REQUIRE_TRUE( registry.registerEntry( &zebra ) );
    SW_REQUIRE_TRUE( registry.registerEntry( &alpha ) );
    SW_REQUIRE_TRUE( registry.registerEntry( &other ) );

    vector<string> listName{ "stale" };
    registry.collectNames( "NET.", listName );
    SW_REQUIRE_EQUAL( size_t( 2 ), listName.size() );
    SW_EXPECT_EQUAL( string( "net.alpha" ), listName[0] );
    SW_EXPECT_EQUAL( string( "net.zebra" ), listName[1] );
    registry.collectNames( "", listName );
    SW_EXPECT_EQUAL( size_t( 3 ), listName.size() );
}

/** @brief [DevConsoleRegistryTest] 개수 인자: 숫자만, 상한 1000000 까지다. 부호 · 공백 · 소수 · 빈 글 · 상한을 넘는 수는 거절한다 */
SW_TEST_CASE( DevConsoleRegistryTest, CountArgument )
{
    uint32 value = 77;
    SW_EXPECT_TRUE( DevCommandRegistrySubsystem::readCountArgument( "0", value ) );
    SW_EXPECT_EQUAL( uint32( 0 ), value );
    SW_EXPECT_TRUE( DevCommandRegistrySubsystem::readCountArgument( "1000000", value ) );
    SW_EXPECT_EQUAL( uint32( 1000000 ), value );

    value = 77;
    for ( const utf8* pBad : { "", "-1", "+1", " 1", "1.5", "abc", "1000001", "10000000", "99999999999999999999999" } )
    {
        SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readCountArgument( pBad, value ) );
    }
    SW_EXPECT_EQUAL( uint32( 77 ), value );
}

/** @brief [DevConsoleRegistryTest] 범위 인자: 정수 · 실수를 양 끝을 넣은 범위 안에서만 받는다. 글 · 범위 밖 · NaN 은 거절하고 값은 그대로다(`netplay.wait` 의 음수 초 결함) */
SW_TEST_CASE( DevConsoleRegistryTest, RangeArguments )
{
    int32 seconds = 7;
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readIntArgument( "-1", 0, 60, seconds ) );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readIntArgument( "soon", 0, 60, seconds ) );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readIntArgument( "61", 0, 60, seconds ) );
    SW_EXPECT_EQUAL( 7, seconds );
    SW_REQUIRE_TRUE( DevCommandRegistrySubsystem::readIntArgument( "0", 0, 60, seconds ) );
    SW_EXPECT_EQUAL( 0, seconds );
    SW_REQUIRE_TRUE( DevCommandRegistrySubsystem::readIntArgument( "60", 0, 60, seconds ) );
    SW_EXPECT_EQUAL( 60, seconds );

    float32 hour = 7.0f;
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readFloatArgument( "-0.5", 0.0f, 24.0f, hour ) );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readFloatArgument( "nan", 0.0f, 24.0f, hour ) );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readFloatArgument( "24.5", 0.0f, 24.0f, hour ) );
    SW_EXPECT_EQUAL( 7.0f, hour );
    SW_REQUIRE_TRUE( DevCommandRegistrySubsystem::readFloatArgument( "24", 0.0f, 24.0f, hour ) );
    SW_EXPECT_EQUAL( 24.0f, hour );

    // 0 을 빼는 실수(창 길이 · 고정 간격)와 int32 를 넘는 재화 양(`cheat.money`)
    float32 window = 3.0f;
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readPositiveFloatArgument( "0", window ) );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readPositiveFloatArgument( "-1", window ) );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readPositiveFloatArgument( "nan", window ) );
    SW_EXPECT_EQUAL( 3.0f, window );
    SW_REQUIRE_TRUE( DevCommandRegistrySubsystem::readPositiveFloatArgument( "0.25", window ) );
    SW_EXPECT_EQUAL( 0.25f, window );

    int64 amount = 5;
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readInt64Argument( "0", 1, MathUtil::kMaxInt64, amount ) );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readInt64Argument( "9223372036854775808", 1, MathUtil::kMaxInt64, amount ) );
    SW_EXPECT_EQUAL( int64( 5 ), amount );
    SW_REQUIRE_TRUE( DevCommandRegistrySubsystem::readInt64Argument( "5000000000", 1, MathUtil::kMaxInt64, amount ) );
    SW_EXPECT_EQUAL( int64( 5000000000 ), amount );
}

/** @brief [DevConsoleRegistryTest] 경로 인자는 절대 경로만 받고 거절하면 이유를 답한다. 불리언 인자는 없으면 기본값을 둔다 */
SW_TEST_CASE( DevConsoleRegistryTest, PathAndBoolArguments )
{
    const expected<AbsolutePath, DevCommandFailure> absolutePath = DevCommandRegistrySubsystem::readDiskPathArgument( test::makeScratchPath( "a.txt" ).str() );
    SW_REQUIRE_TRUE( absolutePath.has_value() );
    SW_EXPECT_FALSE( absolutePath->empty() );
    const expected<AbsolutePath, DevCommandFailure> relativePath = DevCommandRegistrySubsystem::readDiskPathArgument( "relative/a.txt" );
    SW_REQUIRE_TRUE( relativePath.has_value() == false );
    SW_EXPECT_TRUE( relativePath.error()._reason.find( "relative/a.txt" ) != string::npos );

    bool bValue = true;
    SW_EXPECT_TRUE( readOptionalBoolArgument( {}, 0, bValue ) );
    SW_EXPECT_TRUE( bValue );
    SW_EXPECT_TRUE( readOptionalBoolArgument( { "off" }, 0, bValue ) );
    SW_EXPECT_FALSE( bValue );
    SW_EXPECT_FALSE( readOptionalBoolArgument( { "maybe" }, 0, bValue ) );
}

/** @brief [DevConsoleRegistryTest] HUD 섹션: 명령 낱말 · 불리언 철자 · 구분자가 든 이름은 받지 않는다. 순서는 차례, 같으면 이름이다. 리비전은 바뀔 때만 오른다 */
SW_TEST_CASE( DevConsoleRegistryTest, HUDSectionRegistration )
{
    SW_EXPECT_LOG( "DebugHUDSubsystem.DebugHUDSectionReserved" );
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    SW_EXPECT_LOG( "Registration.NullItem" );
    DebugHUDRegistrySubsystem registry;
    for ( const utf8* pBad : { "list", "OPACITY", "on", "off", "1", "two words", "a,b", "-minus" } )
    {
        const DebugHUDSectionRegistration bad = makeSection( pBad );
        SW_EXPECT_FALSE( registry.registerEntry( &bad ) );
    }
    SW_EXPECT_FALSE( registry.registerEntry( nullptr ) );
    SW_EXPECT_EQUAL( uint64( 0 ), registry.getRevision() );

    const DebugHUDSectionRegistration late  = makeSection( "zeta", 5 );
    const DebugHUDSectionRegistration bravo = makeSection( "bravo", 1 );
    const DebugHUDSectionRegistration alpha = makeSection( "alpha", 1 );
    const DebugHUDSectionRegistration twin  = makeSection( "ALPHA", 9 );
    SW_REQUIRE_TRUE( registry.registerEntry( &late ) );
    SW_REQUIRE_TRUE( registry.registerEntry( &bravo ) );
    SW_REQUIRE_TRUE( registry.registerEntry( &alpha ) );
    const uint64 revision = registry.getRevision();
    SW_EXPECT_FALSE( registry.registerEntry( &twin ) );
    SW_EXPECT_EQUAL( revision, registry.getRevision() );

    const vector<const DebugHUDSectionRegistration*> listSection = registry.getSections();
    SW_REQUIRE_EQUAL( size_t( 3 ), listSection.size() );
    SW_EXPECT_TRUE( listSection[0] == &alpha );
    SW_EXPECT_TRUE( listSection[1] == &bravo );
    SW_EXPECT_TRUE( listSection[2] == &late );
    SW_EXPECT_TRUE( registry.findSection( "Bravo" ) == &bravo );

    registry.unregisterEntry( &bravo );
    SW_EXPECT_TRUE( registry.findSection( "bravo" ) == nullptr );
    SW_EXPECT_EQUAL( revision + 1, registry.getRevision() );
}

/** @brief [DevConsoleRegistryTest] HUD 범주: 줄 본문 없이 그리기만 해도 받고, 둘 다 없으면 받지 않고 사유를 로그로 남긴다 */
SW_TEST_CASE( DevConsoleRegistryTest, HUDCategoryDrawOnly )
{
    SW_EXPECT_LOG( "Registration.NullItem" );
    DebugHUDRegistrySubsystem         registry;
    const DebugHUDSectionRegistration drawOnly{ "navmesh", "Title", nullptr, 0, DebugHUDSectionFlag::kNone, []( const DebugHUDSectionDraw& /*draw*/ ) {}, "Nav" };
    const DebugHUDSectionRegistration empty{ "empty", "Title", nullptr, 0, DebugHUDSectionFlag::kNone };
    SW_EXPECT_TRUE( registry.registerEntry( &drawOnly ) );
    SW_EXPECT_FALSE( registry.registerEntry( &empty ) );
    SW_EXPECT_TRUE( registry.findSection( "navmesh" ) == &drawOnly );
}

/** @brief [DevConsoleRegistryTest] HUD 상태 글: 없으면 기본값, 낱말이 정하고 마지막이 이긴다. 고쳐 쓰기는 기본값과 같으면 낱말을 빼고 다른 낱말은 둔다 */
SW_TEST_CASE( DevConsoleRegistryTest, HUDStateText )
{
    const DebugHUDSectionRegistration offByDefault = makeSection( "fps" );
    const DebugHUDSectionRegistration onByDefault  = makeSection( "net", 0, DebugHUDSectionFlag::kDefaultOn );
    SW_EXPECT_FALSE( DebugHUDSectionState::isSectionShown( "", offByDefault ) );
    SW_EXPECT_TRUE( DebugHUDSectionState::isSectionShown( "", onByDefault ) );
    SW_EXPECT_TRUE( DebugHUDSectionState::isSectionShown( "net FPS", offByDefault ) );
    SW_EXPECT_FALSE( DebugHUDSectionState::isSectionShown( "-net", onByDefault ) );
    SW_EXPECT_FALSE( DebugHUDSectionState::isSectionShown( "fps,-fps", offByDefault ) );
    SW_EXPECT_FALSE( DebugHUDSectionState::isSectionShown( "fpsx", offByDefault ) ); // 앞만 같은 이름은 다른 낱말이다

    SW_EXPECT_EQUAL( string( "fps" ), DebugHUDSectionState::makeStateText( "", "fps", true, false ) );
    SW_EXPECT_EQUAL( string( "-net" ), DebugHUDSectionState::makeStateText( "", "net", false, true ) );
    SW_EXPECT_EQUAL( string( "" ), DebugHUDSectionState::makeStateText( "fps", "fps", false, false ) );
    SW_EXPECT_EQUAL( string( "net -physics fps" ), DebugHUDSectionState::makeStateText( "net, FPS  -physics", "fps", true, false ) );
    SW_EXPECT_EQUAL( string( "net" ), DebugHUDSectionState::makeStateText( "-fps net", "fps", false, false ) );
}
