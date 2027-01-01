// ServerConfig — 저장소의 서버 설정이 모두 엄격하게 읽히고, 저장소 · 캐시 항목 표가 값 구조체 본문으로 읽히며, `_base` 위의 바깥 판이 키 단위로 합쳐진다(nogpu). 비밀(`ServerSecret`)은 서버 코드라 `Test/Unit/Engine/System/Config/Server` 가 본다.
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/System/Config/ConfigReader.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestServerConfig )

namespace
{
    constexpr const utf8* kPolicyJSON = R"("_ops": { "_maxConnections": 64, "_idleTimeout": 10, "_requestTimeout": 5000, "_processSampleInterval": 1000, "_minFrameDumpInterval": 10000, "_loadWarningInterval": 60000, "_crashTailTicks": 40, "_livenessTimeout": 10000 },
                                               "_admin": { "_idleTimeout": 300 }, "_maxGameConnectionsPerShard": 128)";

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
        sw::ServerConfig config;
        SW_REQUIRE_TRUE_MSG( sw::ConfigReader::readConfigJSON( config, text, "server config" ), filePath.c_str() );
        SW_EXPECT_TRUE_MSG( config._tickRateHz > 0 && config._gamePort > 0, filePath.c_str() );
    }

    // 항목 표는 이름 → 값 구조체 본문이다(래핑 없음).
    sw::string json = "{ ";
    json += kPolicyJSON;
    json += R"(, "_mapStore": { "accounts": { "_driver": "sqlite", "_connection": "accounts.db" } },
                 "_mapCache": { "presence": { "_driver": "resp", "_endpoint": "127.0.0.1:6379", "_secretEnvironment": "SW_CACHE_AUTH" } } })";
    sw::ServerConfig config;
    SW_REQUIRE_TRUE( sw::ConfigReader::readConfigJSON( config, json, "server config" ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, config._mapStore.size() );
    SW_EXPECT_EQUAL( sw::string( "sqlite" ), config._mapStore.at( "accounts" )._driver );
    SW_REQUIRE_EQUAL( size_t{ 1 }, config._mapCache.size() );
    SW_EXPECT_EQUAL( sw::string( "SW_CACHE_AUTH" ), config._mapCache.at( "presence" )._secretEnvironment );
}

/**
 * @brief [ServerConfigTest] 바깥 판(`Hub.external.json`)이 `_base` 위에 다른 칸만 덮는다 — 바탕의 칸 · 항목은 남고 덮은 항목만 바뀐다
 * @details 항목 목록이 배열이면 덮어쓰기가 통째로 바꿔 바깥 판이 바탕의 사본이 된다. 표라서 키 단위로 합쳐진다.
 */
SW_TEST_CASE( ServerConfigTest, BaseLayerMergesStoreTableByKey )
{
    sw::ServerConfig config;
    SW_REQUIRE_TRUE( sw::ConfigReader::readConfigFile( config, sw::ConfigReader::resolveConfigPath( "Config/Server/Online/Hub.external.json" ) ) == sw::ReadResult::Read );
    // 바탕(Hub.json)에서 온 칸
    SW_EXPECT_EQUAL( 17790, config._gamePort );
    SW_EXPECT_EQUAL( 64, config._ops._maxConnections );
    SW_EXPECT_TRUE( config._mapStore.count( "local" ) == 1 && config._mapStore.at( "local" )._driver == "memory" );
    // 바깥 판이 더한 항목
    SW_REQUIRE_TRUE( config._mapStore.count( "main" ) == 1 );
    SW_EXPECT_EQUAL( sw::string( "postgres" ), config._mapStore.at( "main" )._driver );
    SW_EXPECT_EQUAL( sw::string( "SW_HUB_DB_PASSWORD" ), config._mapStore.at( "main" )._secretEnvironment );
    SW_REQUIRE_TRUE( config._mapCache.count( "main" ) == 1 );
    SW_EXPECT_EQUAL( sw::string( "resp" ), config._mapCache.at( "main" )._driver );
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
    sw::ServerConfig config;
    SW_REQUIRE_TRUE( sw::ConfigReader::readConfigJSON( config, json, "server config" ) );
    SW_EXPECT_EQUAL( int64{ 105000 }, config.getStopTimeout().toMilliseconds() );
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
        sw::ServerConfig config;
        SW_EXPECT_FALSE_MSG( sw::ConfigReader::readConfigJSON( config, json, "server config" ), pOldKey );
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
        sw::string text = "{ ";
        text += sw::StringUtil::replace( kPolicyJSON, kLimitField, replacement );
        text += " }";
        sw::ServerConfig config;
        SW_EXPECT_FALSE_MSG( sw::ConfigReader::readConfigJSON( config, text, "server config" ), text.c_str() );
    }
    sw::ServerConfig config;
    SW_REQUIRE_TRUE( sw::ConfigReader::readConfigFile( config, sw::ConfigReader::resolveConfigPath( "Config/Server/Online/Hub.json" ) ) == sw::ReadResult::Read );
    SW_EXPECT_EQUAL( 128, config._maxGameConnectionsPerShard );
}

/**
 * @brief [ServerConfigTest] 서버가 열 수 없는 설정은 읽기가 거절한다 — `--check-config` 가 "ok" 라 한 설정이 기동(`NetSessionParams::tryMakeServer`)에서 지지 않는다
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
    sw::ServerConfig config;
    SW_EXPECT_FALSE_MSG( sw::ConfigReader::readConfigJSON( config, json, "server config" ), param._pJSON );
}

/**
 * @brief [ServerConfigTest] 게임 세션의 방어용 상한(`_netLimit`)은 적은 칸만 바뀌고, 칸마다 최소 · 최대 안에서만 읽힌다
 * @details 칸 이름과 끝값은 리플렉션이 아니라 여기 적는다 — 범위 선언을 지우면 진다. 상태 하나의 상한은 비신뢰 메시지 하나 이상, 나눈 상태 전체의 상한은 조각 하나보다 커야 한다.
 */
SW_TEST_CASE( ServerConfigTest, NetLimitsAreReadAndRefusedOutOfRange )
{
    struct LimitCase
    {
        const utf8*                    _pKey;
        int32 sw::NetLimitSettings::*  _pField;
        int32                          _min;
        int32                          _max;
    };
    const LimitCase arrCase[] = {
        {       "_maxObjectStateBytes",        &sw::NetLimitSettings::_maxObjectStateBytes, sw::NetLimitSettings::kMinObjectStateLimit, sw::NetLimitSettings::kMaxObjectStateLimit},
        {        "_maxSplitStateBytes",         &sw::NetLimitSettings::_maxSplitStateBytes,  sw::NetLimitSettings::kMinSplitStateLimit,  sw::NetLimitSettings::kMaxSplitStateLimit},
        {        "_maxTurnActionBytes",         &sw::NetLimitSettings::_maxTurnActionBytes,                                          1,  sw::NetLimitSettings::kMaxTurnActionLimit},
        {          "_maxCallTextBytes",           &sw::NetLimitSettings::_maxCallTextBytes,                                          1,    sw::NetLimitSettings::kMaxCallTextLimit},
        {          "_maxCallArguments",           &sw::NetLimitSettings::_maxCallArguments,                                          1,     sw::NetLimitSettings::kMaxCallArgumentLimit},
        {"_maxFutureDestructionEvents", &sw::NetLimitSettings::_maxFutureDestructionEvents,                                          1,                                      65536},
    };
    const auto read = []( const utf8* pKey, int32 value, sw::ServerConfig& outConfig )
    {
        sw::StringBuilder<sw::constant::buffer::kMax1024> json;
        json.appendFormat( "{ %#, \"_netLimit\": { \"%#\": %# } }", kPolicyJSON, pKey, value );
        return sw::ConfigReader::readConfigJSON( outConfig, json.view(), "server config" );
    };
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.OrphanValue" ); // 부모 읽기가 `_netLimit` 을 읽지 못했다고 더해 알린다
    for ( const LimitCase& limitCase : arrCase )
    {
        for ( const int32 valid : { limitCase._min, limitCase._max } )
        {
            sw::ServerConfig config;
            SW_EXPECT_TRUE_MSG( read( limitCase._pKey, valid, config ), limitCase._pKey );
            sw::NetLimitSettings wanted;
            wanted.*limitCase._pField = valid;
            for ( const LimitCase& other : arrCase )
            {
                SW_EXPECT_EQUAL( wanted.*other._pField, config._netLimit.*other._pField ); // 적지 않은 칸은 초기값 그대로다
            }
        }
        for ( const int32 invalid : { limitCase._min - 1, limitCase._max + 1 } )
        {
            sw::ServerConfig config;
            SW_EXPECT_FALSE_MSG( read( limitCase._pKey, invalid, config ), limitCase._pKey );
        }
    }
}

SW_TEST_FILE_END()
