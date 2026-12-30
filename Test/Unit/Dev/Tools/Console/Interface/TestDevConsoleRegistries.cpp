// DevConsoleRegistryTest — 개발 명령 · 디버그 HUD 레지스트리: 등록 규칙, 찾기 · 이름 모으기, 인자 읽기, HUD 켜짐 상태 글(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Console/Interface/DevCommandRegistrySubsystemTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"

SW_TEST_FILE_BEGIN( TestDevConsoleRegistries )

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

    /** @brief 인자 없는 명령 줄입니다(사용법 글이 이름뿐이다). */
    DevCommandRegistration makeCommand( const utf8* pName )
    {
        return DevCommandRegistration{ pName, pName, "help", &doNothingCommand };
    }

    /// 개수 집합을 견줄 때 0 부터 이 개수까지 넣어 본다(가변 인자가 한 칸으로 모이는 31 을 넘긴다).
    constexpr size_t kProbeCount = 40;

    /** @brief 명령 `cmd` 의 사용법 글 @p pUsage 가 받는 개수가 0..`kProbeCount` 에서 @p listAccepted 와 꼭 같으면 true 입니다. */
    bool hasExactCounts( const utf8* pUsage, std::initializer_list<size_t> listAccepted )
    {
        const DevCommandRegistration::ArgumentCounts counts = DevCommandRegistration::ArgumentCounts::parse( "cmd", pUsage );
        for ( size_t count = 0; count <= kProbeCount; ++count )
        {
            bool bWanted = false;
            for ( const size_t accepted : listAccepted )
            {
                bWanted = bWanted || accepted == count;
            }
            if ( counts.hasCount( count ) != bWanted )
                return false;
        }
        return counts.isValid();
    }

    /** @brief 사용법 글 @p pUsage 가 @p minCount 개 이상이면 모두 받고 그 아래는 받지 않으면 true 입니다(가변 인자). */
    bool hasCountsFrom( const utf8* pUsage, size_t minCount )
    {
        const DevCommandRegistration::ArgumentCounts counts = DevCommandRegistration::ArgumentCounts::parse( "cmd", pUsage );
        for ( size_t count = 0; count <= kProbeCount; ++count )
        {
            if ( counts.hasCount( count ) != ( count >= minCount ) )
                return false;
        }
        return counts.isValid();
    }

    // 등록 매크로의 static_assert 가 쓰는 길이다 — 컴파일 때 구해져야 틀린 사용법 글이 빌드를 멈춘다.
    static_assert( DevCommandRegistration::ArgumentCounts::parse( "cmd", "cmd <x> [y]" ).hasCount( 2 ), "사용법 글의 개수는 컴파일 때 구해진다" );
    static_assert( DevCommandRegistration::ArgumentCounts::parse( "cmd", "cmd <x" ).isValid() == false, "닫지 않은 꺾쇠는 문법 오류다" );

    DebugHUDSectionRegistration makeSection( const utf8* pName, int32 order = 0, DebugHUDSectionFlag flags = DebugHUDSectionFlag::None )
    {
        return DebugHUDSectionRegistration{ pName, "Title", &writeNothing, order, flags };
    }
} // namespace

/** @brief [DevConsoleRegistryTest] 남길 줄은 등록이 비밀로 밝힌 자리만 가린다 — 자리 이름이 무엇이든(`<ticket>`) 가리고, 낱말이 밀리면 그 자리부터 모두 가리고, 비밀이 없는 명령의 줄은 그대로다 */
SW_TEST_CASE( DevConsoleRegistryTest, MaskedLineHidesSecretArguments )
{
    // 틀리면: 가리지 않으면 비밀번호가 로그 파일에 남고, 자리를 하나 어긋나 세면 계정 이름이 가려지고 비밀번호가 남는다.
    const DevCommandRegistration login{ "net.login", "net.login <host:port> <account> <password> [build]", "help", &doNothingCommand, DevCommandTrait::secretArguments<1u << 3>() };
    SW_EXPECT_EQUAL( string( "net.login 127.0.0.1:1 alice *** 1.0.0" ), DevCommandRegistrySubsystem::makeMaskedLine( login, "net.login 127.0.0.1:1 alice hunter2 1.0.0" ) );
    SW_EXPECT_EQUAL( string( "net.login 127.0.0.1:1 alice ***" ), DevCommandRegistrySubsystem::makeMaskedLine( login, "net.login 127.0.0.1:1 alice \"two words\"" ) );
    SW_EXPECT_EQUAL( string( "net.login 127.0.0.1:1 alice *** *** ***" ), DevCommandRegistrySubsystem::makeMaskedLine( login, "net.login 127.0.0.1:1 alice two words 1.0.0" ) );
    SW_EXPECT_EQUAL( string( "net.login 127.0.0.1:1" ), DevCommandRegistrySubsystem::makeMaskedLine( login, "net.login 127.0.0.1:1" ) );

    // 자리 이름으로 짐작하던 때는 `password` · `secret` 이 아닌 이름의 토큰 · 티켓이 로그에 그대로 남았다.
    const DevCommandRegistration redeem{ "net.redeem", "net.redeem <ticket> <server>", "help", &doNothingCommand, DevCommandTrait::secretArguments<1u << 1>() };
    SW_EXPECT_EQUAL( string( "net.redeem *** eu-1" ), DevCommandRegistrySubsystem::makeMaskedLine( redeem, "net.redeem 0123abcd eu-1" ) );

    // 사용법 글을 공백으로 세면 `<slot or bag slot>` 이 네 낱말이 되어 밀린 줄을 알아보지 못하고 비밀번호의 뒤 낱말이 남는다.
    const DevCommandRegistration store{ "net.store", "net.store <slot or bag slot> <password>", "help", &doNothingCommand, DevCommandTrait::secretArguments<1u << 2>() };
    SW_EXPECT_EQUAL( string( "net.store 1 *** ***" ), DevCommandRegistrySubsystem::makeMaskedLine( store, "net.store 1 two words" ) );

    const DevCommandRegistration plain{ "teleport", "teleport <object> <x>", "help", &doNothingCommand };
    SW_EXPECT_EQUAL( string( "teleport  Player  \"1\"" ), DevCommandRegistrySubsystem::makeMaskedLine( plain, "teleport  Player  \"1\"" ) );
}

/**
 * @brief [DevConsoleRegistryTest] 명령: 이름은 대소문자를 가리지 않고 둘째 등록은 거절한다. 이름이나 본문이 없으면 받지 않고 사유를 로그로 남긴다. 구독을 놓으면 찾지 못한다
 * @details 음성 대조: 빈 이름 · 본문 없는 줄을 로그 없이 거절하면 아래 두 로그 선언이 채워지지 않아 진다(등록자가 그 명령 없이 조용히 기동하던 결함).
 *          같은 줄을 다시 올리면 빈 구독이고, 그것을 놓아도 첫 구독이 쥔 등록은 남는다. 음성 대조: 다시 올린 쪽에도 등록을 쥐여 주면 그 구독을 놓을 때 줄이 빠져 수 단언이 진다
 *          (옛 `registerEntry` 가 `AlreadyPresent` 를 true 로 돌려 둘째 등록자가 뗄 때 줄을 빼던 꼴).
 */
SW_TEST_CASE( DevConsoleRegistryTest, CommandRegistration )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    SW_EXPECT_LOG( "Registration.EmptyName" );
    SW_EXPECT_LOG( "Registration.NullItem" );
    DevCommandRegistrySubsystem  registry;
    const DevCommandRegistration first  = makeCommand( "debug.draw" );
    const DevCommandRegistration second = makeCommand( "DEBUG.DRAW" );
    Subscription                 firstRegistration  = registry.subscribeEntry( &first );
    Subscription                 secondRegistration = registry.subscribeEntry( &second );
    SW_REQUIRE_TRUE( firstRegistration.isActive() );
    SW_EXPECT_FALSE( secondRegistration.isActive() );
    SW_EXPECT_TRUE( registry.findCommand( "Debug.Draw" ) == &first );
    SW_EXPECT_EQUAL( uint32( 1 ), registry.getCount() );

    SW_EXPECT_FALSE( registry.subscribeEntry( nullptr ).isActive() );
    const DevCommandRegistration noName = makeCommand( "" );
    SW_EXPECT_FALSE( registry.subscribeEntry( &noName ).isActive() );
    const DevCommandRegistration noBody{ "nobody", "nobody", "", nullptr, nullptr };
    SW_EXPECT_FALSE( registry.subscribeEntry( &noBody ).isActive() );

    secondRegistration.reset();
    SW_EXPECT_EQUAL( uint32( 1 ), registry.getCount() );
    Subscription againRegistration = registry.subscribeEntry( &first );
    SW_EXPECT_FALSE( againRegistration.isActive() );
    againRegistration.reset();
    SW_EXPECT_TRUE( registry.findCommand( "debug.draw" ) == &first );
    firstRegistration.reset();
    SW_EXPECT_TRUE( registry.findCommand( "debug.draw" ) == nullptr );
}

/**
 * @brief [DevConsoleRegistryTest] 사용법 글에서 받는 인자 개수를 구한다: 필수 `<x>`, 선택 `[x]`, 가변 `...`, 갈래 `|`. 문법에 맞지 않는 글은 받는 개수가 없다
 */
SW_TEST_CASE( DevConsoleRegistryTest, UsageTextGivesArgumentCounts )
{
    // 틀리면: 꺾쇠 안 공백을 낱말로 세면 `<demo object>` 가 2 개가 되고, 갈래를 최소 · 최대로 뭉치면 2 개나 4 개인 명령이 3 개를 받는다.
    SW_EXPECT_TRUE( hasExactCounts( "cmd", { 0 } ) );
    SW_EXPECT_TRUE( hasExactCounts( "cmd <object> <x> <y> <z>", { 4 } ) );
    SW_EXPECT_TRUE( hasExactCounts( "cmd <demo object> <left|right>", { 2 } ) );
    SW_EXPECT_TRUE( hasExactCounts( "cmd <server|client<N>|all> word scene=<asset path>", { 3 } ) );

    SW_EXPECT_TRUE( hasExactCounts( "cmd [on|off]", { 0, 1 } ) );
    SW_EXPECT_TRUE( hasExactCounts( "cmd <name> [<anchor object>] [count]", { 1, 2, 3 } ) );
    SW_EXPECT_TRUE( hasExactCounts( "cmd <a> [build [trustFile]]", { 1, 2, 3 } ) );
    SW_EXPECT_TRUE( hasExactCounts( "cmd [<name> <on|off>]", { 0, 2 } ) );

    SW_EXPECT_TRUE( hasCountsFrom( "cmd [note...]", 0 ) );
    SW_EXPECT_TRUE( hasCountsFrom( "cmd <count> <text...>", 2 ) );
    SW_EXPECT_TRUE( hasCountsFrom( "cmd <id>=<value> ...", 1 ) );
    SW_EXPECT_TRUE( hasCountsFrom( "cmd <out> <in1> <in2> [...]", 3 ) );

    SW_EXPECT_TRUE( hasExactCounts( "cmd <agent> <target> | cmd <agent> <x> <y> <z>", { 2, 4 } ) );
    SW_EXPECT_TRUE( hasExactCounts( "cmd on | off | <pass> <draw>", { 1, 2 } ) );
    SW_EXPECT_TRUE( hasExactCounts( "cmd [add <name> <scene> [yaw] | remove <name>]", { 0, 2, 3, 4 } ) );
    SW_EXPECT_TRUE( hasCountsFrom( "cmd [up|down [<preset>] [key=value ...] | spike <seconds> | stats]", 0 ) );

    for ( const utf8* pBad : { "", "other <x>", "cmdx <x>", "cmd <x", "cmd x>", "cmd [x", "cmd x]", "cmd []", "cmd [x]y", "cmd a[b]", "cmd x | ", "cmd x |y", "cmd x| y", "cmd [x | ]" } )
    {
        SW_EXPECT_FALSE( DevCommandRegistration::ArgumentCounts::parse( "cmd", pBad ).isValid() );
    }
    SW_EXPECT_FALSE( DevCommandRegistration::ArgumentCounts::parse( nullptr, "cmd" ).isValid() );
    SW_EXPECT_FALSE( DevCommandRegistration::ArgumentCounts::parse( "cmd", nullptr ).isValid() );
    SW_EXPECT_FALSE( DevCommandRegistration::ArgumentCounts::parse( "", "" ).isValid() );
}

/**
 * @brief [DevConsoleRegistryTest] 인자 개수가 사용법 글과 다른 호출은 본문을 부르지 않고 인자 오류로 거절한다. 사용법 글이 문법에 맞지 않는 줄은 등록되지 않고 어떤 호출도 본문에 닿지 않는다
 * @details 음성 대조: 입구 검사가 없으면 본문(`doNothingCommand` 는 늘 성공한다)의 성공이 돌아와 거절 단언이 진다.
 */
SW_TEST_CASE( DevConsoleRegistryTest, RunRejectsWrongArgumentCountBeforeTheBody )
{
    SW_EXPECT_LOG( "DevCommand.UsageGrammar" );
    const DevCommandRegistration teleport{ "teleport", "teleport <object> <x> [y]", "help", &doNothingCommand };
    SW_EXPECT_TRUE( DevCommandRegistrySubsystemTestAccess::run( teleport, { "Player", "1" } ).has_value() );
    SW_EXPECT_TRUE( DevCommandRegistrySubsystemTestAccess::run( teleport, { "Player", "1", "2" } ).has_value() );
    for ( const vector<string>& listWrong : {
              vector<string>{},
              vector<string>{ "Player" },
              vector<string>{ "Player", "1", "2", "3" }
    } )
    {
        const DevCommandResult refused = DevCommandRegistrySubsystemTestAccess::run( teleport, listWrong );
        SW_REQUIRE_TRUE( refused.has_value() == false );
        SW_EXPECT_TRUE( refused.error()._reason.empty() ); // 까닭이 비면 콘솔 · `<DevCommand>` 단계가 사용법 글을 답한다
    }
    // 나눈 줄로 부르는 길(콘솔 · 시나리오)도 같은 입구를 지난다. 0 번 낱말은 명령 이름이라 세지 않는다.
    SW_EXPECT_TRUE( DevCommandRegistrySubsystem::runTokens( teleport, { "teleport", "Player", "1" } ).has_value() );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::runTokens( teleport, { "teleport", "Player" } ).has_value() );

    DevCommandRegistrySubsystem  registry;
    const DevCommandRegistration malformed{ "broken", "broken <x", "help", &doNothingCommand };
    SW_EXPECT_FALSE( registry.subscribeEntry( &malformed ).isActive() );
    SW_EXPECT_TRUE( registry.findCommand( "broken" ) == nullptr );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystemTestAccess::run( malformed, {} ).has_value() );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystemTestAccess::run( malformed, { "1" } ).has_value() );
}

/** @brief [DevConsoleRegistryTest] 이름 모으기는 접두어(대소문자 무시)로 거르고 사전순이다 */
SW_TEST_CASE( DevConsoleRegistryTest, CollectNamesByPrefix )
{
    DevCommandRegistrySubsystem  registry;
    const DevCommandRegistration zebra = makeCommand( "net.zebra" );
    const DevCommandRegistration alpha = makeCommand( "net.alpha" );
    const DevCommandRegistration other = makeCommand( "hud" );
    const Subscription           zebraRegistration = registry.subscribeEntry( &zebra );
    const Subscription           alphaRegistration = registry.subscribeEntry( &alpha );
    const Subscription           otherRegistration = registry.subscribeEntry( &other );
    SW_REQUIRE_TRUE( zebraRegistration.isActive() && alphaRegistration.isActive() && otherRegistration.isActive() );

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

    // 실수 셋(`object.move` 의 x y z): 첫 자리부터 셋을 읽고, 모자라거나 하나라도 틀리면 앞 성분도 쓰지 않는다.
    float3 position{ 7.0f, 7.0f, 7.0f };
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readFloat3Argument( { "Player", "1", "2" }, 1, position ) );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readFloat3Argument( { "Player", "1", "2", "nan" }, 1, position ) );
    SW_EXPECT_TRUE( position == float3( 7.0f, 7.0f, 7.0f ) );
    SW_REQUIRE_TRUE( DevCommandRegistrySubsystem::readFloat3Argument( { "Player", "1", "-2", "3.5" }, 1, position ) );
    SW_EXPECT_TRUE( position == float3( 1.0f, -2.0f, 3.5f ) );
}

/** @brief [DevConsoleRegistryTest] 경로 인자는 절대 경로만 받고 거절하면 이유를 답한다. 불리언 인자는 없으면 기본값을 둔다 */
SW_TEST_CASE( DevConsoleRegistryTest, PathAndBoolArguments )
{
    const expected<AbsolutePath, DevCommandFailure> absolutePath = DevCommandRegistrySubsystem::readDiskPathArgument( test::TestRunner::makeScratchPath( "a.txt" ).str() );
    SW_REQUIRE_TRUE( absolutePath.has_value() );
    SW_EXPECT_FALSE( absolutePath->empty() );
    const expected<AbsolutePath, DevCommandFailure> relativePath = DevCommandRegistrySubsystem::readDiskPathArgument( "relative/a.txt" );
    SW_REQUIRE_TRUE( relativePath.has_value() == false );
    SW_EXPECT_TRUE( relativePath.error()._reason.find( "relative/a.txt" ) != string::npos );

    bool bValue = true;
    SW_EXPECT_TRUE( DevCommandRegistrySubsystem::readOptionalBoolArgument( {}, 0, bValue ) );
    SW_EXPECT_TRUE( bValue );
    SW_EXPECT_TRUE( DevCommandRegistrySubsystem::readOptionalBoolArgument( { "off" }, 0, bValue ) );
    SW_EXPECT_FALSE( bValue );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::readOptionalBoolArgument( { "maybe" }, 0, bValue ) );
}

/**
 * @brief [DevConsoleRegistryTest] 에셋 인자는 `guid:` 참조를 색인의 지금 경로로 풀고 경로 글은 그대로 낸다. 색인에 없는 GUID 는 그 글을 든 까닭으로 거절한다
 * @details 변이: 인자를 글 그대로 돌려주면 시나리오 `<DevCommand line="scene.open guid:…">` 가 `guid:` 글을 에셋 id 로 읽어 "없는 리소스" 로 진다.
 */
SW_TEST_CASE( DevConsoleRegistryTest, AssetArgumentResolvesGUIDReferences )
{
    const AssetGUID         guid = *AssetGUID::tryParse( "0000000000000000000000000000c0de" );
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ guid, "dev/game/maps/a.scene.xml" } } } );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };

    const expected<string, DevCommandFailure> byGUID  = DevCommandRegistrySubsystem::readAssetArgument( "guid:0000000000000000000000000000c0de" );
    const expected<string, DevCommandFailure> byPath  = DevCommandRegistrySubsystem::readAssetArgument( "scratch/assetmove/renamed.scene.xml" );
    const expected<string, DevCommandFailure> unknown = DevCommandRegistrySubsystem::readAssetArgument( "guid:0000000000000000000000000000dead" );

    SW_REQUIRE_TRUE( byGUID.has_value() && byPath.has_value() );
    SW_EXPECT_EQUAL( string( "dev/game/maps/a.scene.xml" ), *byGUID );
    SW_EXPECT_EQUAL( string( "scratch/assetmove/renamed.scene.xml" ), *byPath );
    SW_REQUIRE_TRUE( unknown.has_value() == false );
    SW_EXPECT_TRUE( unknown.error()._reason.find( "guid:0000000000000000000000000000dead" ) != string::npos );
}

/**
 * @brief [DevConsoleRegistryTest] HUD 섹션: 명령 낱말 · 불리언 철자 · 구분자가 든 이름은 받지 않는다. 순서는 차례, 같으면 이름이다. 리비전은 바뀔 때만 오른다
 * @details 구독을 놓으면 그 섹션이 빠지고 리비전이 오른다. 거절된 등록의 빈 구독은 놓아도 할 일이 없어 첫 섹션 · 리비전이 그대로다.
 */
SW_TEST_CASE( DevConsoleRegistryTest, HUDSectionRegistration )
{
    SW_EXPECT_LOG( "DebugHUDSubsystem.DebugHUDSectionReserved" );
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    SW_EXPECT_LOG( "Registration.NullItem" );
    DebugHUDRegistrySubsystem registry;
    for ( const utf8* pBad : { "list", "OPACITY", "on", "off", "1", "two words", "a,b", "-minus" } )
    {
        const DebugHUDSectionRegistration bad = makeSection( pBad );
        SW_EXPECT_FALSE( registry.subscribeEntry( &bad ).isActive() );
    }
    SW_EXPECT_FALSE( registry.subscribeEntry( nullptr ).isActive() );
    SW_EXPECT_EQUAL( uint64( 0 ), registry.getRevision() );

    const DebugHUDSectionRegistration late  = makeSection( "zeta", 5 );
    const DebugHUDSectionRegistration bravo = makeSection( "bravo", 1 );
    const DebugHUDSectionRegistration alpha = makeSection( "alpha", 1 );
    const DebugHUDSectionRegistration twin  = makeSection( "ALPHA", 9 );
    const Subscription                lateRegistration  = registry.subscribeEntry( &late );
    Subscription                      bravoRegistration = registry.subscribeEntry( &bravo );
    const Subscription                alphaRegistration = registry.subscribeEntry( &alpha );
    SW_REQUIRE_TRUE( lateRegistration.isActive() && bravoRegistration.isActive() && alphaRegistration.isActive() );
    const uint64 revision         = registry.getRevision();
    Subscription twinRegistration = registry.subscribeEntry( &twin );
    SW_EXPECT_FALSE( twinRegistration.isActive() );
    SW_EXPECT_EQUAL( revision, registry.getRevision() );

    const vector<const DebugHUDSectionRegistration*> listSection = registry.getSections();
    SW_REQUIRE_EQUAL( size_t( 3 ), listSection.size() );
    SW_EXPECT_TRUE( listSection[0] == &alpha );
    SW_EXPECT_TRUE( listSection[1] == &bravo );
    SW_EXPECT_TRUE( listSection[2] == &late );
    SW_EXPECT_TRUE( registry.findSection( "Bravo" ) == &bravo );

    twinRegistration.reset();
    SW_EXPECT_TRUE( registry.findSection( "alpha" ) == &alpha );
    SW_EXPECT_EQUAL( revision, registry.getRevision() );

    bravoRegistration.reset();
    SW_EXPECT_TRUE( registry.findSection( "bravo" ) == nullptr );
    SW_EXPECT_EQUAL( revision + 1, registry.getRevision() );
}

/** @brief [DevConsoleRegistryTest] HUD 범주: 줄 본문 없이 그리기만 해도 받고, 둘 다 없으면 받지 않고 사유를 로그로 남긴다 */
SW_TEST_CASE( DevConsoleRegistryTest, HUDCategoryDrawOnly )
{
    SW_EXPECT_LOG( "Registration.NullItem" );
    DebugHUDRegistrySubsystem         registry;
    const DebugHUDSectionRegistration drawOnly{ "navmesh", "Title", nullptr, 0, DebugHUDSectionFlag::None, []( const DebugHUDSectionDraw& /*draw*/ ) {}, "Nav" };
    const DebugHUDSectionRegistration empty{ "empty", "Title", nullptr, 0, DebugHUDSectionFlag::None };
    const Subscription                drawOnlyRegistration = registry.subscribeEntry( &drawOnly );
    SW_EXPECT_TRUE( drawOnlyRegistration.isActive() );
    SW_EXPECT_FALSE( registry.subscribeEntry( &empty ).isActive() );
    SW_EXPECT_TRUE( registry.findSection( "navmesh" ) == &drawOnly );
}

/** @brief [DevConsoleRegistryTest] HUD 상태 글: 없으면 기본값, 낱말이 정하고 마지막이 이긴다. 고쳐 쓰기는 기본값과 같으면 낱말을 빼고 다른 낱말은 둔다 */
SW_TEST_CASE( DevConsoleRegistryTest, HUDStateText )
{
    const DebugHUDSectionRegistration offByDefault = makeSection( "fps" );
    const DebugHUDSectionRegistration onByDefault  = makeSection( "net", 0, DebugHUDSectionFlag::DefaultOn );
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

SW_TEST_FILE_END()
