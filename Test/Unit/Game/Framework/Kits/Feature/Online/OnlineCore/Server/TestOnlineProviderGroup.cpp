#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/IClock.h"

#include "Engine/Network/HTTP/HTTPMessageParser.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroupTestAccess.h"

namespace sw
{
    /** @brief 가짜 제공자 항목의 설정입니다. `mode` 가 만들기의 결과를 고른다. */
    REFLECT()
    struct ProviderGroupTestSettings
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY()
        string _mode{};
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestOnlineProviderGroup )

// OnlineProviderGroupTest — 키트 제공자 그룹(`OnlineProviderGroup<TConfig>`)의 틀: 적은 순서대로 제공자를 세우고, 하나라도 실패하면(비밀 없음 · 신뢰 PEM 없는 https · 빈 제공자)
// 만든 것을 모두 버리고 제공자 이름을 붙인 오류로 멈춘다. 가짜 설정 형식이 계약을 준다. 실제 HTTP 클라이언트를 시작하지만 요청은 보내지 않는다(nogpu).

namespace
{
    struct FakeProvider
    {
        sw::string _name;
    };

    /** @brief 항목의 `mode` 가 만들기의 결과를 고르는 가짜 설정입니다. */
    struct FakeGroupConfig
    {
        using Provider = FakeProvider;

        static constexpr const utf8* kProvidersOption = "_fakeProvidersFile";
        static constexpr const utf8* kTrustOption     = "_fakeTrustFile";

        sw::string _name;
        sw::string _mode;

        static sw::expected<void> readEntry( const sw::OnlineProviderEntry& entry, FakeGroupConfig& outConfig )
        {
            const auto [settings, bRead] = entry.readSettings<sw::ProviderGroupTestSettings>( "fake provider" );
            if ( bRead == false )
                return sw::unexpected( sw::Error{ sw::Error::Type::InvalidArgument, "the fake provider entry is not readable" } );
            outConfig._name = settings._name;
            outConfig._mode = settings._mode;
            return {};
        }

        static sw::expected<sw::unique_ptr<FakeProvider>> createProvider( const FakeGroupConfig& config, sw::string_view trustFile, sw::OnlineProviderClients& clients )
        {
            if ( config._mode == "http2" )
            {
                const sw::expected<sw::OwnedHTTPClient*> startedHTTP2 = clients.startHTTPClient( sw::HTTPProtocolMode::RequireHTTP2 );
                if ( startedHTTP2.has_value() == false )
                    return sw::unexpected( startedHTTP2.error() );
                return sw::make_unique<FakeProvider>( FakeProvider{ config._name } );
            }
            const sw::expected<sw::OwnedHTTPClient*> started = clients.startHTTPClient( sw::HTTPProtocolMode::Negotiated );
            if ( started.has_value() == false )
                return sw::unexpected( started.error() );
            if ( config._mode == "noSecret" )
                return sw::unexpected( sw::Error{ sw::Error::Type::NotFound, "the secret environment variable is not set", "FAKE_ENV" } );
            if ( config._mode == "https" )
            {
                const sw::SecureURL      url = sw::SecureURL::parseFromConfig( "https://provider.example" ).value();
                const sw::expected<void> tls = ( *started )->registerHostTLS( url, trustFile, kTrustOption );
                if ( tls.has_value() == false )
                    return sw::unexpected( tls.error() );
            }
            if ( config._mode == "null" )
                return sw::unique_ptr<FakeProvider>{};
            return sw::make_unique<FakeProvider>( FakeProvider{ config._name } );
        }

        sw::string_view getProviderName() const { return _name; }
    };

    using FakeGroup = sw::OnlineProviderGroup<FakeGroupConfig>;

    /** @brief 온라인 서버 설정 파일이 주는 HTTP/2 연결 상한입니다. */
    sw::HTTP2ConnectionDesc makeHTTP2Settings( int32 maxControlRepliesPerSecond = 32 )
    {
        sw::HTTP2ConnectionDesc settings;
        settings._maxControlRepliesPerSecond = maxControlRepliesPerSecond;
        return settings;
    }

    /** @brief 실패의 문장과 대상을 이은 글입니다(성공이면 빈 글). */
    sw::string describe( const sw::expected<void>& result )
    {
        if ( result.has_value() )
            return sw::string{};
        sw::StringBuilder<sw::constant::buffer::kMax512> text;
        text.appendFormat( "%#", result.error() );
        return text.toString();
    }

    sw::optional<sw::AbsolutePath> writeProviders( sw::string_view fileName, sw::string_view text )
    {
        const sw::AbsolutePath path = sw::test::TestRunner::makeScratchPath( fileName );
        SW_EXPECT_TRUE( sw::FileUtil::writeFile( path, text ).has_value() );
        return path;
    }
} // namespace

/**
 * @brief [OnlineProviderGroupTest] 파일을 정하지 않으면 제공자 없이 성공하고, 정하면 적은 순서대로 모두 세운다
 */
SW_TEST_CASE( OnlineProviderGroupTest, BuildsEveryProviderInOrder )
{
    sw::SystemMonotonicClock clock;
    FakeGroup                group;
    SW_REQUIRE_TRUE( sw::OnlineProviderGroupTestAccess::initialize( group, sw::nullopt, sw::nullopt, clock, makeHTTP2Settings() ) );
    SW_EXPECT_EQUAL( 0, group.getProviderCount() );

    const sw::optional<sw::AbsolutePath> providersFile = writeProviders( "group.json", R"({ "providers": [ { "name": "a" }, { "name": "b" } ] })" );
    SW_REQUIRE_TRUE( sw::OnlineProviderGroupTestAccess::initialize( group, providersFile, sw::nullopt, clock, makeHTTP2Settings() ) );
    SW_REQUIRE_EQUAL( 2, group.getProviderCount() );
    SW_EXPECT_EQUAL( sw::string( "a" ), group.getProvider( 0 )->_name );
    SW_EXPECT_EQUAL( sw::string( "b" ), group.getProvider( 1 )->_name );
    group.shutdown();
    SW_EXPECT_EQUAL( 0, group.getProviderCount() );
}

/**
 * @brief [OnlineProviderGroupTest] 비밀이 없는 제공자 하나가 그룹 전체를 멈추고(가짜로 대신 뜨지 않는다), 앞서 세운 제공자도 버린다. 오류는 제공자 이름으로 시작한다
 */
SW_TEST_CASE( OnlineProviderGroupTest, MissingSecretDiscardsTheWholeGroup )
{
    sw::SystemMonotonicClock             clock;
    FakeGroup                            group;
    const sw::optional<sw::AbsolutePath> providersFile = writeProviders( "secret.json", R"({ "providers": [ { "name": "a" }, { "name": "b", "mode": "noSecret" } ] })" );
    const sw::expected<void>             result        = sw::OnlineProviderGroupTestAccess::initialize( group, providersFile, sw::nullopt, clock, makeHTTP2Settings() );
    SW_REQUIRE_FALSE( result.has_value() );
    SW_EXPECT_TRUE( result.error().detail() == "b: FAKE_ENV" );
    SW_EXPECT_EQUAL( 0, group.getProviderCount() );
}

/**
 * @brief [OnlineProviderGroupTest] `https://` 주소에 신뢰 PEM 옵션이 없으면 TLS 를 등록하지 않고 옵션 이름을 적은 오류로 멈춘다(검증 없는 TLS 로 뜨지 않는다)
 */
SW_TEST_CASE( OnlineProviderGroupTest, HTTPSWithoutTrustFileIsRejected )
{
    sw::SystemMonotonicClock             clock;
    FakeGroup                            group;
    const sw::optional<sw::AbsolutePath> providersFile = writeProviders( "https.json", R"({ "providers": [ { "name": "a", "mode": "https" } ] })" );
    const sw::string                     error         = describe( sw::OnlineProviderGroupTestAccess::initialize( group, providersFile, sw::nullopt, clock, makeHTTP2Settings() ) );
    SW_EXPECT_TRUE( error.find( "needs a CA bundle PEM" ) != sw::string::npos );
    SW_EXPECT_TRUE( error.find( "a: _fakeTrustFile" ) != sw::string::npos );
    SW_EXPECT_EQUAL( 0, group.getProviderCount() );
}

/**
 * @brief [OnlineProviderGroupTest] 설정 형식이 빈 제공자를 돌려주면(설정이 틀림) 그룹이 오류로 바꾼다 — 빈 포인터가 등록으로 새지 않는다
 */
SW_TEST_CASE( OnlineProviderGroupTest, NullProviderIsAnError )
{
    sw::SystemMonotonicClock             clock;
    FakeGroup                            group;
    const sw::optional<sw::AbsolutePath> providersFile = writeProviders( "null.json", R"({ "providers": [ { "name": "a", "mode": "null" } ] })" );
    const sw::string                     error         = describe( sw::OnlineProviderGroupTestAccess::initialize( group, providersFile, sw::nullopt, clock, makeHTTP2Settings() ) );
    SW_EXPECT_TRUE( error.find( "the online provider has invalid settings: a" ) != sw::string::npos );
    SW_EXPECT_EQUAL( 0, group.getProviderCount() );
}

/**
 * @brief [OnlineProviderGroupTest] 제어 프레임 상한(`_maxControlRepliesPerSecond`)이 빠지면 HTTP/2 만 받는 제공자의 클라이언트가 서지 않아 그룹이 멈춘다(결함: 상한 없이 PING · SETTINGS 에 모두 답했다)
 */
SW_TEST_CASE( OnlineProviderGroupTest, RequireHTTP2ClientNeedsControlReplyLimit )
{
    SW_EXPECT_LOG( "HTTPClient.MissingControlReplyLimit" );
    sw::SystemMonotonicClock             clock;
    FakeGroup                            group;
    const sw::optional<sw::AbsolutePath> providersFile = writeProviders( "http2.json", R"({ "providers": [ { "name": "a", "mode": "http2" } ] })" );
    const sw::string                     error         = describe( sw::OnlineProviderGroupTestAccess::initialize( group, providersFile, sw::nullopt, clock, makeHTTP2Settings( 0 ) ) );
    SW_EXPECT_TRUE( error.find( "cannot start the HTTP client" ) != sw::string::npos );
    SW_EXPECT_EQUAL( 0, group.getProviderCount() );
    SW_REQUIRE_TRUE( sw::OnlineProviderGroupTestAccess::initialize( group, providersFile, sw::nullopt, clock, makeHTTP2Settings() ) );
    SW_EXPECT_EQUAL( 1, group.getProviderCount() );
    group.shutdown();
}

SW_TEST_FILE_END()

#include "TestOnlineProviderGroup.cpp.gen.inl"
