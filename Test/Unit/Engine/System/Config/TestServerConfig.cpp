// ServerConfig — 저장소의 서버 설정이 모두 엄격하게 읽히고, 저장소 · 캐시 항목 표가 값 구조체 본문으로 읽히며, `_base` 위의 바깥 판이 키 단위로 합쳐진다(nogpu). 비밀(`ServerSecret`)은 서버 코드라 `Test/Unit/Engine/System/Config/Server` 가 본다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringUtil.h"

#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/ServerConfig.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestServerConfig )

namespace
{
    constexpr const utf8* kPolicyJSON = R"("_ops": { "_maxConnections": 64, "_idleTimeout": 10, "_requestTimeout": 5000, "_processSampleInterval": 1000, "_minFrameDumpInterval": 10000, "_loadWarningInterval": 60000, "_crashTailTicks": 40, "_livenessTimeout": 10000 },
                                               "_admin": { "_idleTimeout": 300 }, "_maxGameConnectionsPerShard": 128)";
} // namespace

/**
 * @brief [ServerConfigTest] 저장소의 서버 설정이 모두 읽히고, 저장소 · 캐시 항목 표가 값 구조체 본문으로 읽힌다
 * @details 서버 설정은 Shipping 도 디스크에서 읽는다 — 틀린 키 · 모양은 배포 서버의 기동 실패다. 활성 게임만이 아니라 모든 파일을 본다.
 */
SW_TEST_CASE( ServerConfigTest, RepositoryServerConfigsLoad )
{
    const sw::AbsolutePath       serverDirectory = sw::ProcessRoots::get()._project.join( "Config/Server" );
    sw::vector<sw::AbsolutePath> listFile;
    SW_REQUIRE_TRUE( sw::FileUtil::collectFiles( serverDirectory, ".json", listFile, sw::ScanDepth::TopOnly ) );
    SW_REQUIRE_TRUE_MSG( listFile.empty() == false, serverDirectory.c_str() );
    for ( const sw::AbsolutePath& filePath : listFile )
    {
        sw::string text;
        SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( filePath, text ).has_value() );
        sw::ConfigSubsystem manager;
        SW_EXPECT_TRUE_MSG( manager.loadConfigFromDetachedText<sw::ServerConfig>( text, filePath.c_str() ), filePath.c_str() );
        const sw::ServerConfig* pConfig = manager.getConfig<sw::ServerConfig>();
        SW_REQUIRE_NOT_NULL( pConfig );
        SW_EXPECT_TRUE_MSG( pConfig->_tickRateHz > 0 && pConfig->_gamePort > 0, filePath.c_str() );
    }

    // 항목 표는 이름 → 값 구조체 본문이다(래핑 없음).
    sw::string json = "{ ";
    json += kPolicyJSON;
    json += R"(, "_mapStore": { "accounts": { "_driver": "sqlite", "_connection": "accounts.db" } },
                 "_mapCache": { "presence": { "_driver": "resp", "_endpoint": "127.0.0.1:6379", "_secretEnvironment": "SW_CACHE_AUTH" } } })";
    sw::ConfigSubsystem manager;
    SW_REQUIRE_TRUE( manager.loadConfigFromDetachedText<sw::ServerConfig>( json, "inline" ) );
    const sw::ServerConfig* pConfig = manager.getConfig<sw::ServerConfig>();
    SW_REQUIRE_NOT_NULL( pConfig );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pConfig->_mapStore.size() );
    SW_EXPECT_EQUAL( sw::string( "sqlite" ), pConfig->_mapStore.at( "accounts" )._driver );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pConfig->_mapCache.size() );
    SW_EXPECT_EQUAL( sw::string( "SW_CACHE_AUTH" ), pConfig->_mapCache.at( "presence" )._secretEnvironment );
}

/**
 * @brief [ServerConfigTest] 바깥 판(`Hub.external.json`)이 `_base` 위에 다른 칸만 덮는다 — 바탕의 칸 · 항목은 남고 덮은 항목만 바뀐다
 * @details 항목 목록이 배열이면 덮어쓰기가 통째로 바꿔 바깥 판이 바탕의 사본이 된다. 표라서 키 단위로 합쳐진다.
 */
SW_TEST_CASE( ServerConfigTest, BaseLayerMergesStoreTableByKey )
{
    sw::ConfigSubsystem manager;
    SW_REQUIRE_TRUE( manager.loadConfig<sw::ServerConfig>( "Config/Server/Online/Hub.external.json" ) );
    const sw::ServerConfig* pConfig = manager.getConfig<sw::ServerConfig>();
    SW_REQUIRE_NOT_NULL( pConfig );
    // 바탕(Hub.json)에서 온 칸
    SW_EXPECT_EQUAL( 17790, pConfig->_gamePort );
    SW_EXPECT_EQUAL( 64, pConfig->_ops._maxConnections );
    SW_EXPECT_TRUE( pConfig->_mapStore.count( "local" ) == 1 && pConfig->_mapStore.at( "local" )._driver == "memory" );
    // 바깥 판이 더한 항목
    SW_REQUIRE_TRUE( pConfig->_mapStore.count( "main" ) == 1 );
    SW_EXPECT_EQUAL( sw::string( "postgres" ), pConfig->_mapStore.at( "main" )._driver );
    SW_EXPECT_EQUAL( sw::string( "SW_HUB_DB_PASSWORD" ), pConfig->_mapStore.at( "main" )._secretEnvironment );
    SW_REQUIRE_TRUE( pConfig->_mapCache.count( "main" ) == 1 );
    SW_EXPECT_EQUAL( sw::string( "resp" ), pConfig->_mapCache.at( "main" )._driver );
}

/**
 * @brief [ServerConfigTest] 정지 시한은 드레인 + 정리 · 저장 + 여유 30 초다. Windows 서비스가 SCM 에 알리는 정지 대기 힌트이고 systemd `TimeoutStopSec` 와 같은 셈이다
 * @details 힌트가 고정 15 초였을 때는 드레인 60 초 서버를 SCM 이 멈춘 서비스로 봤다. 변이: 드레인이나 정리 시간을 빼면 값이 진다.
 */
SW_TEST_CASE( ServerConfigTest, StopTimeoutCoversDrainAndGrace )
{
    sw::string json = "{ ";
    json += kPolicyJSON;
    json += R"(, "_drainWait": 60, "_shutdownGrace": 15 })";
    sw::ConfigSubsystem manager;
    SW_REQUIRE_TRUE( manager.loadConfigFromDetachedText<sw::ServerConfig>( json, "inline" ) );
    const sw::ServerConfig* pConfig = manager.getConfig<sw::ServerConfig>();
    SW_REQUIRE_NOT_NULL( pConfig );
    SW_EXPECT_EQUAL( int64{ 105000 }, pConfig->getStopTimeout().toMilliseconds() );
}

/** @brief [ServerConfigTest] 옛 배열 꼴(`_listStore` · `_listCache`)은 모르는 키로 읽기 경계에서 거절된다 */
SW_TEST_CASE( ServerConfigTest, RejectsOldEntryArrays )
{
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    for ( const utf8* pOldKey : { "_listStore", "_listCache" } )
    {
        sw::string json = "{ ";
        json += kPolicyJSON;
        json += ", \"";
        json += pOldKey;
        json += R"(": [ { "_name": "local", "_driver": "memory" } ] })";
        sw::ConfigSubsystem manager;
        SW_EXPECT_FALSE_MSG( manager.loadConfigFromDetachedText<sw::ServerConfig>( json, "inline" ), pOldKey );
    }
}

/**
 * @brief [ServerConfigTest] 결함: 게임 포트 연결 상한이 설정에 없어 샤드마다 엔드포인트 기본값 16 명만 받았다. 상한은 필수라 빠지거나 0 이면 읽기가 거절하고, 저장소 설정은 적힌 값을 읽는다
 */
SW_TEST_CASE( ServerConfigTest, GameConnectionLimitIsRequired )
{
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    constexpr sw::string_view kLimitField = R"(, "_maxGameConnectionsPerShard": 128)";
    for ( const sw::string_view replacement : { sw::string_view{}, sw::string_view{ R"(, "_maxGameConnectionsPerShard": 0)" } } )
    {
        const sw::string    text = sw::string( "{ " ) + sw::StringUtil::replace( kPolicyJSON, kLimitField, replacement ) + " }";
        sw::ConfigSubsystem manager;
        SW_EXPECT_FALSE_MSG( manager.loadConfigFromDetachedText<sw::ServerConfig>( text, "inline" ), text.c_str() );
    }
    sw::ConfigSubsystem manager;
    SW_REQUIRE_TRUE( manager.loadConfig<sw::ServerConfig>( "Config/Server/Online/Hub.json" ) );
    SW_EXPECT_EQUAL( 128, manager.getConfig<sw::ServerConfig>()->_maxGameConnectionsPerShard );
}

/** @brief [ServerConfigTest] 결함: 쿠버네티스 예시의 서버 설정이 옛 칸 이름(단위 꼬리)으로 남아 서버가 기동을 거절했다. 어떤 테스트도 그 파일을 읽지 않았다 */
SW_TEST_CASE( ServerConfigTest, KubernetesExampleLoads )
{
    const sw::AbsolutePath path = sw::ProcessRoots::get()._project.join( "deploy/kubernetes/server.yaml" );
    sw::string             text;
    SW_REQUIRE_TRUE_MSG( sw::FileUtil::readTextFile( path, text ).has_value(), path.c_str() );
    constexpr sw::string_view kConfigKey = "server.json: |";
    const size_t              keyBegin   = text.find( kConfigKey );
    SW_REQUIRE_TRUE( keyBegin != sw::string::npos );
    const size_t jsonBegin = keyBegin + kConfigKey.size();
    const size_t jsonEnd   = text.find( "\n---", jsonBegin );
    SW_REQUIRE_TRUE( jsonEnd != sw::string::npos );
    sw::ConfigSubsystem manager;
    SW_EXPECT_TRUE( manager.loadConfigFromDetachedText<sw::ServerConfig>( text.substr( jsonBegin, jsonEnd - jsonBegin ), path.c_str() ) );
}

namespace
{
    /** @brief 칸 하나는 범위 안이지만 서버가 열 수 없는 설정 — 기동 때만 지던 규칙이다. */
    struct InvalidServerConfig
    {
        const utf8* _pJSON; ///< 정책 칸 뒤에 붙일 JSON 칸
        const utf8* _pExpectedID;
    };

    const InvalidServerConfig kArrInvalidServerConfig[] = {
        {                           R"("_listenAddress": "game.example")",     "ServerConfig.ListenAddressInvalid"},
        {                               R"("_listenAddress": "10.0.0.5")", "ServerConfig.ListenAddressNotBindable"},
        {R"("_adminServicePort": 7781, "_adminListenAddress": "0.0.0.0")", "ServerConfig.AdminListenAddressPublic"},
        {                   R"("_gamePort": 0, "_gamePortShardCount": 4)",      "ServerConfig.ShardLayoutInvalid"},
        {               R"("_gamePort": 65534, "_gamePortShardCount": 4)",      "ServerConfig.ShardLayoutInvalid"},
        {                                    R"("_gameStreamPort": 7778)",      "ServerConfig.ShardLayoutInvalid"},
        {                                   R"("_bGamePortReuse": true)",      "ServerConfig.ShardLayoutInvalid"},
        {         R"("_listGameStreamTrustedProxy": [ "proxy.example" ])",      "ServerConfig.TrustedProxyInvalid"},
    };
} // namespace

/**
 * @brief [ServerConfigTest] 서버가 열 수 없는 설정은 읽기가 거절한다 — `--check-config` 가 "ok" 라 한 설정이 기동(`makeServerParams`)에서 지지 않는다
 * @details 검사가 `ServerConfig::validate` 하나라 읽기 · `--check-config` · 게임 세션이 같은 규칙을 지난다. 변이: 규칙 하나를 빼면 그 줄이 진다.
 */
SW_TEST_CASE_EACH( ServerConfigTest, InvalidConfigIsRejectedAtRead, kArrInvalidServerConfig )
{
    sw::string json = "{ ";
    json += kPolicyJSON;
    json += ", ";
    json += param._pJSON;
    json += " }";
    SW_EXPECT_LOG( param._pExpectedID );
    sw::ConfigSubsystem manager;
    SW_EXPECT_FALSE_MSG( manager.loadConfigFromDetachedText<sw::ServerConfig>( json, "inline" ), param._pJSON );
}

SW_TEST_FILE_END()
