#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Process/Process.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/System/Config/ConfigReader.h"
#include "Engine/System/Config/Network/ServerConfig.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerRuntime.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Server/OnlineConfigTestKitConfig.h"
#include "Unit/Game/Framework/Runtime/Online/Server/OnlineRuntimeFixture.h"

SW_TEST_FILE_BEGIN( TestOnlineServerConfig )

// OnlineServerConfigTest — 온라인 서버 설정의 키트 설정 읽기(`_settings` 객체 · 모르는 키 거절 · 형식 오류 · 없는 칸은 초기값), 설정 파일 경로,
// 키트 팩토리 레지스트리(이름으로 찾기 · 내리기 · 만들기 함수 없는 팩토리 거절). 파일 · 네트워크 없음(nogpu).

namespace
{
    sw::OnlineServerKitEntry makeEntry( const utf8* pSettingsJSON )
    {
        sw::OnlineServerKitEntry entry;
        entry._name     = "testkit";
        entry._settings = pSettingsJSON;
        return entry;
    }

    sw::unique_ptr<sw::IOnlineServerKit> createNothing()
    {
        return nullptr;
    }

    /** @brief @p config 의 키트 @p pKit 설정 글을 JSON 으로 읽습니다. 없거나 JSON 이 아니면 테스트가 진다. */
    bool parseKitSettings( const sw::OnlineServerConfig& config, const utf8* pKit, sw::JSONDocument& outDocument )
    {
        const auto iter = config._mapKit.find( sw::string( pKit ) );
        return iter != config._mapKit.end() && outDocument.parse( iter->second, pKit ) && outDocument.getRoot().isObject();
    }
} // namespace

/**
 * @brief [OnlineServerConfigTest] 온라인 설정의 `_settings` 객체가 키트 설정 구조체로 읽힌다 — 글 · 정수 · 참거짓 · 글 목록, 적지 않은 칸은 초기값
 */
SW_TEST_CASE( OnlineServerConfigTest, SettingsObjectFillsTheKitConfig )
{
    sw::OnlineServerConfig config;
    SW_REQUIRE_TRUE( sw::ConfigReader::readConfigJSON( config, R"({ "_topology": "MultiServer", "_serverID": 7, "_ttlSweepMinuteOfDay": 300, "_backfillRolloutHours": 24, "_maxPendingCallsPerService": 1024, "_maxTotalPendingReceiveBytes": 67108864, "_sendStallTimeout": 60, "_maxDecompressRatio": 256, "_maxPingsPerSecond": 4, "_maxOutstandingPings": 4, "_maxRequestTimeout": 300, "_maxRefusedRequestsPerSecond": 128, "_maxReadsPerEvent": 16, "_maxReadBytesPerEvent": 262144, "_maxHTTP2ControlRepliesPerSecond": 32, "_listTrustedProxy": [], "_seatReservation": 30, "_serverType": "game", "_region": "local", "_capacity": 100, "_maxConnections": 4096, "_ioThreadCount": 2, "_storeWorkerCount": 4, "_requestBurstPerRemote": 10, "_requestBurstPerAccount": 30, "_mapRequestWeight": { "Leaderboard.GetScoresOf": 10 }, "_maxConnectionsPerRemote": 64, "_handshakeTimeout": 10,
"_auditRetention": { "_expireAfterDays": 365, "_maxScanPerSweep": 20000, "_maxDeletePerSweep": 5000 },
"_ledgerRetention": { "_expireAfterDays": 0, "_maxScanPerSweep": 1, "_maxDeletePerSweep": 1 },
"_closedReportTTL": { "_expireAfterDays": 0, "_maxScanPerSweep": 1, "_maxDeletePerSweep": 1 },
"_mailSentTTL": { "_expireAfterDays": 0, "_maxScanPerSweep": 1, "_maxDeletePerSweep": 1 },
"_scheduleRunTTL": { "_expireAfterDays": 0, "_maxScanPerSweep": 1, "_maxDeletePerSweep": 1 },
"_mapKit": { "testkit": { "_port": 7777, "_bDebug": true, "_listMode": [ "duel", "squad" ] } } })", "online config" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), config._mapKit.size() );
    sw::OnlineConfigTestKitConfig kitConfig;
    {
        const sw::expected<void> result = makeEntry( config._mapKit.at( sw::string( "testkit" ) ).c_str() ).readSettings( kitConfig );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? sw::string_view{} : result.error().message() );
    }
    SW_EXPECT_EQUAL( 7777, kitConfig._port );
    SW_EXPECT_TRUE( kitConfig._bDebug );
    SW_REQUIRE_EQUAL( size_t( 2 ), kitConfig._listMode.size() );
    SW_EXPECT_EQUAL( sw::string( "squad" ), kitConfig._listMode[1] );
    SW_EXPECT_EQUAL( 42, kitConfig._untouched );
    SW_EXPECT_EQUAL( 365, config._auditRetention._expireAfterDays ); // 기반 표 TTL 은 구조체 칸으로 읽는다
    SW_EXPECT_EQUAL( 5000, config._auditRetention._maxDeletePerSweep );
    SW_EXPECT_TRUE( config._topology == sw::OnlineServerTopology::MultiServer );
    SW_EXPECT_EQUAL( 7, config._serverID );
    SW_REQUIRE_EQUAL( size_t( 1 ), config._mapRequestWeight.size() );
    SW_EXPECT_EQUAL( 10, config._mapRequestWeight.at( sw::string( "Leaderboard.GetScoresOf" ) ) );
}

/**
 * @brief [OnlineServerConfigTest] 서버 구성(`_topology`) · 서버 id · 운영 한도를 적지 않은 설정은 읽지 못한다 — 여러 대 배포가 "한 대" 기본값으로, 공개 서버가 코드의 한도로 조용히 서지 않는다
 */
SW_TEST_CASE( OnlineServerConfigTest, TopologyServerIDAndLimitsAreRequired )
{
    // 빠진 칸의 초기값(0)은 반사의 `Min` 밖이라 읽기 공통 끝도 칸마다 알린다 — 빠졌다는 오류와 함께 난다.
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    const auto loadsWithout = []( sw::string_view fieldText )
    {
        sw::string   text     = sw::test::OnlineRuntimeFixture::withBaseSettings( R"({ "_mapKit": {} })" );
        const size_t position = text.find( fieldText );
        SW_EXPECT_TRUE( position != sw::string::npos );
        if ( position == sw::string::npos )
            return true; // 지울 칸이 없으면 뒤 단언이 지게 둔다(npos 를 지우면 케이스가 아니라 실행 전체가 죽는다)
        text.erase( position, fieldText.size() );
        sw::OnlineServerConfig config;
        return sw::ConfigReader::readConfigJSON( config, text, "online config" );
    };
    SW_EXPECT_TRUE( loadsWithout( "" ) );
    SW_EXPECT_FALSE( loadsWithout( R"("_topology": "SingleServer", )" ) );
    SW_EXPECT_FALSE( loadsWithout( R"("_serverID": 1, )" ) );
    for ( const utf8* pField : { R"("_serverType": "game", )", R"("_region": "local", )", R"("_capacity": 100, )", R"("_maxConnections": 4096, )", R"("_ioThreadCount": 2, )",
                                 R"("_requestBurstPerRemote": 1000000, )", R"("_requestBurstPerAccount": 1000000,)", R"("_mapRequestWeight": {}, )", R"("_maxConnectionsPerRemote": 64, )", R"("_handshakeTimeout": 10, )", R"("_storeWorkerCount": 4, )",
                                 R"("_maxTotalPendingReceiveBytes": 67108864, )", R"("_sendStallTimeout": 60, )", R"("_maxDecompressRatio": 256, )", R"("_maxPingsPerSecond": 4, )", R"("_maxOutstandingPings": 4, )", R"("_maxRequestTimeout": 300, )",
                                 R"("_maxRefusedRequestsPerSecond": 128, )", R"("_maxReadsPerEvent": 16, )", R"("_maxReadBytesPerEvent": 262144, )", R"("_maxHTTP2ControlRepliesPerSecond": 32, )" } )
    {
        SW_EXPECT_FALSE( loadsWithout( pField ) );
    }
}

/**
 * @brief [OnlineServerConfigTest] 바이트 상한(`_limit`)은 적은 칸만 바뀌고, 범위 밖 값 · 칸 사이 규칙(콘텐츠는 요청에, 요청은 프레임에) 어김 · 모르는 칸은 읽기 실패다
 */
SW_TEST_CASE( OnlineServerConfigTest, LimitsAreReadAndRefusedOutOfRange )
{
    const auto loads = []( const utf8* pLimit, sw::OnlineServerConfig& outConfig )
    {
        sw::string settings( R"({ "_mapKit": {}, "_limit": )" );
        settings.append( pLimit ).append( " }" );
        return sw::ConfigReader::readConfigJSON( outConfig, sw::test::OnlineRuntimeFixture::withBaseSettings( settings ), "online config" );
    };
    sw::OnlineServerConfig config;
    SW_REQUIRE_TRUE( loads( R"({ "_maxRequestBytes": 131072, "_maxUserContentBytes": 98304 })", config ) );
    SW_EXPECT_EQUAL( 131072, config._limit._maxRequestBytes );
    SW_EXPECT_EQUAL( 98304, config._limit._maxUserContentBytes );
    SW_EXPECT_EQUAL( sw::OnlineLimitSettings{}._maxRecordBytes, config._limit._maxRecordBytes ); // 적지 않은 칸은 선언의 기본값

    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_LOG( "OnlineLimitSettings.RequestTooSmall" );
    SW_EXPECT_LOG( "OnlineLimitSettings.FrameTooSmall" );
    for ( const utf8* pBroken : { R"({ "_maxRequestBytes": 1 })", R"({ "_maxRecordBytes": 8388608 })", R"({ "_maxFrameBytes": 4194304 })", R"({ "_maxRequestByte": 65536 })",
                                  R"({ "_maxUserContentBytes": 65536 })", R"({ "_maxRequestBytes": 1048576 })" } )
    {
        sw::OnlineServerConfig broken;
        SW_EXPECT_FALSE_MSG( loads( pBroken, broken ), pBroken );
    }
}

/**
 * @brief [OnlineServerConfigTest] 설정을 적지 않은 키트는 빈 객체로 읽는다 — 초기값 그대로이고, 필수 칸이 있으면 빠졌다고 알린다
 */
SW_TEST_CASE( OnlineServerConfigTest, MissingSettingsReadAsEmptyObject )
{
    sw::OnlineConfigTestKitConfig kitConfig;
    SW_EXPECT_TRUE( makeEntry( "" ).readSettings( kitConfig ) );
    SW_EXPECT_EQUAL( 1, kitConfig._port );

    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    sw::OnlineConfigTestRequiredConfig required;
    const sw::expected<void>           result = makeEntry( "" ).readSettings( required );
    SW_REQUIRE_FALSE( result.has_value() );
    SW_EXPECT_TRUE( result.error().detail() == "testkit" );
}

/**
 * @brief [OnlineServerConfigTest] 모르는 키(철자 틀림)와 형식이 틀린 값은 오류이고 오류 글에 키트 이름을 싣는다
 */
SW_TEST_CASE( OnlineServerConfigTest, SettingsRejectUnknownKeyAndMalformedValue )
{
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    sw::OnlineConfigTestKitConfig kitConfig;
    const sw::expected<void>      unknownKey = makeEntry( R"({ "_prot": 9001 })" ).readSettings( kitConfig );
    SW_REQUIRE_FALSE( unknownKey.has_value() );
    SW_EXPECT_TRUE( unknownKey.error().detail() == "testkit" );
    SW_EXPECT_FALSE( makeEntry( R"({ "_port": "77x" })" ).readSettings( kitConfig ) );
}

/**
 * @brief [OnlineServerConfigTest] 파일 경로는 빈 글이면 "정하지 않음"이고, 상대 경로는 프로젝트 루트 아래로 푼다
 */
SW_TEST_CASE( OnlineServerConfigTest, ResolveFileHandlesEmptyAndRelativePaths )
{
    const sw::OnlineServerKitEntry                     entry = makeEntry( "" );
    const sw::expected<sw::optional<sw::AbsolutePath>> empty = entry.resolveFile( "", "_file" );
    SW_REQUIRE_TRUE( empty.has_value() );
    SW_EXPECT_FALSE( empty->has_value() );
    const sw::expected<sw::optional<sw::AbsolutePath>> relative = entry.resolveFile( "Config/Server/a.txt", "_file" );
    SW_REQUIRE_TRUE( relative.has_value() );
    SW_REQUIRE_TRUE( relative->has_value() );
    SW_EXPECT_TRUE( ( *relative )->str().find( "a.txt" ) != sw::string::npos );
}

/**
 * @brief [OnlineServerConfigTest] 온라인 설정 경로는 서버 설정 경로의 `.json` 을 `.online.json` 으로 바꾼 것이다(확장자가 없으면 붙인다)
 */
SW_TEST_CASE( OnlineServerConfigTest, ConfigPathReplacesJSONExtension )
{
    SW_EXPECT_EQUAL( sw::string( "Config/Server/Hub.online.json" ), sw::OnlineServerConfig::makeConfigPath( "Config/Server/Hub.json" ) );
    SW_EXPECT_EQUAL( sw::string( "Config/Server/Hub.online.json" ), sw::OnlineServerConfig::makeConfigPath( "Config/Server/Hub" ) );
    SW_EXPECT_EQUAL( sw::string( "a.b.online.json" ), sw::OnlineServerConfig::makeConfigPath( "a.b.json" ) );
}

/**
 * @brief [OnlineServerConfigTest] 키트 레지스트리: 올린 팩토리를 이름으로 찾고 목록에 담으며, 내리면 사라진다. 만들기 함수가 없는 팩토리는 올리지 않는다
 */
SW_TEST_CASE( OnlineServerConfigTest, KitRegistryFindsAndForgetsFactories )
{
    using KitRegistry = sw::NamedEntryRegistry<sw::OnlineServerKitFactory>;
    SW_EXPECT_LOG( "Registration.NullItem" ); // 만들기 함수가 없는 팩토리
    const sw::OnlineServerKitFactory factory{ "__test_online_kit", &createNothing };
    const sw::OnlineServerKitFactory noCreate{ "__test_online_kit_nocreate", nullptr };

    SW_EXPECT_NULL( KitRegistry::find( "__test_online_kit" ) );
    sw::Subscription registration = KitRegistry::subscribeEntry( &factory );
    SW_EXPECT_TRUE( registration.isActive() );
    SW_EXPECT_FALSE( KitRegistry::subscribeEntry( &noCreate ).isActive() );
    SW_EXPECT_FALSE( KitRegistry::subscribeEntry( nullptr ).isActive() );
    SW_EXPECT_TRUE( KitRegistry::find( "__test_online_kit" ) == &factory );
    SW_EXPECT_NULL( KitRegistry::find( "__test_online_kit_nocreate" ) );
    SW_EXPECT_NULL( KitRegistry::find( "__test_online" ) ); // 앞부분만 같은 이름은 아니다

    int32 foundCount = 0;
    for ( const sw::OnlineServerKitFactory* pFactory : sw::OnlineServerKitFactory::getEntries().getItems() )
    {
        foundCount += pFactory == &factory ? 1 : 0;
    }
    SW_EXPECT_EQUAL( 1, foundCount );

    registration.reset();
    SW_EXPECT_NULL( KitRegistry::find( "__test_online_kit" ) );
}

/**
 * @brief [OnlineServerConfigTest] 같은 이름의 다른 팩토리는 거절 로그와 함께 올리지 않는다 — 먼저 올린 것이 남는다
 */
SW_TEST_CASE( OnlineServerConfigTest, KitRegistryRejectsDuplicateName )
{
    using KitRegistry = sw::NamedEntryRegistry<sw::OnlineServerKitFactory>;
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    const sw::OnlineServerKitFactory first{ "__test_online_kit_dup", &createNothing };
    const sw::OnlineServerKitFactory second{ "__test_online_kit_dup", &createNothing };

    sw::Subscription registration = KitRegistry::subscribeEntry( &first );
    SW_EXPECT_TRUE( registration.isActive() );
    SW_EXPECT_FALSE( KitRegistry::subscribeEntry( &first ).isActive() ); // 같은 항목을 다시 올리면 거절 로그 없이 빈 구독이고, 그 구독이 풀려도 먼저 받은 구독의 등록은 그대로다
    SW_EXPECT_TRUE( KitRegistry::find( "__test_online_kit_dup" ) == &first );
    SW_EXPECT_FALSE( KitRegistry::subscribeEntry( &second ).isActive() );
    SW_EXPECT_TRUE( KitRegistry::find( "__test_online_kit_dup" ) == &first ); // 거절된 구독이 풀려도 남은 것은 그대로
    registration.reset();
    SW_EXPECT_NULL( KitRegistry::find( "__test_online_kit_dup" ) );
}

/**
 * @brief [OnlineServerConfigTest] 저장소의 온라인 서버 설정 쌍(`Config/Server/Online`)이 모두 엄격하게 읽히고 저장소 · 캐시 항목이 이름으로 풀린다
 * @details 온라인 설정은 키트 설정까지 기동에서 읽으므로, 파일 모양이 틀리면 전용 서버가 뜨지 않는다. 활성 게임만이 아니라 모든 파일을 본다.
 */
SW_TEST_CASE( OnlineServerConfigTest, RepositoryOnlineConfigsResolve )
{
    const sw::AbsolutePath       directory = sw::ProcessRoots::get()._project.join( "Config/Server/Online" );
    sw::vector<sw::AbsolutePath> listFile;
    SW_REQUIRE_TRUE( sw::FileUtil::collectFiles( directory, ".json", listFile, sw::ScanDepth::TopOnly ) );
    int32 pairCount = 0;
    for ( const sw::AbsolutePath& filePath : listFile )
    {
        if ( filePath.str().find( ".online.json" ) != sw::string::npos )
            continue;
        sw::OnlineServerConfig onlineConfig;
        SW_REQUIRE_TRUE_MSG( sw::OnlineServerConfig::readFile( onlineConfig, sw::FileUtil::toDiskPath( sw::OnlineServerConfig::makeConfigPath( filePath.str() ) ) ) == sw::ReadResult::Read,
                             filePath.c_str() ); // 바탕(`_base`)을 합쳐 읽는 길은 전용 서버와 같다
        sw::ServerConfig serverConfig;
        SW_REQUIRE_TRUE_MSG( sw::ConfigReader::readConfigFile( serverConfig, filePath ) == sw::ReadResult::Read, filePath.c_str() ); // 서버 설정도 `_base` 를 합쳐 읽는 길이 전용 서버와 같다
        // 비밀값은 환경 변수로만 온다 — 값이 아니라 설정의 짝이 맞는지 보는 테스트라 빈칸을 가짜 값으로 채운다.
        SW_EXPECT_TRUE_MSG( serverConfig._bOnlineServices, filePath.c_str() ); // 짝이 있는 서버 설정은 온라인을 켠다(끄면 서버가 기동을 멈춘다)
        sw::vector<sw::string> listSecretName;
        const auto             addSecret = [&listSecretName]( const sw::string& name )
        {
            sw::string ignoredValue;
            const bool bSecretSet = name.empty() == false && sw::Process::tryReadEnvironment( name, ignoredValue ) == false && sw::Process::trySetEnvironment( name, "test-secret" );
            if ( bSecretSet )
                listSecretName.push_back( name );
        };
        for ( const auto& store : serverConfig._mapStore )
        {
            addSecret( store.second._secretEnvironment );
        }
        for ( const auto& cache : serverConfig._mapCache )
        {
            addSecret( cache.second._secretEnvironment );
        }
        sw::OnlineServerRuntime::Desc settings;
        {
            const sw::expected<void> result = sw::OnlineServerRuntime::resolveStores( serverConfig, onlineConfig, settings );
            SW_EXPECT_TRUE_MSG( result.has_value(), result.has_value() ? sw::string_view{} : result.error().message() );
        }
        for ( const sw::string& name : listSecretName )
        {
            (void)sw::Process::tryUnsetEnvironment( name );
        }
        ++pairCount;
    }
    SW_EXPECT_TRUE( pairCount > 0 );
}

/**
 * @brief [OnlineServerConfigTest] 저장소의 GM 키트 설정은 첫 관리자 목록이 비어 있고, 그 서버 설정은 GM 리슨을 루프백에 연다
 * @details 관리자 계정은 배포하는 쪽의 서버 설정에만 적는다. 저장소 설정에 계정이 들어가면 그 설정으로 뜬 서버마다 같은 GM 이 생긴다.
 */
SW_TEST_CASE( OnlineServerConfigTest, RepositoryAdminKitHasNoSeedAdmin )
{
    const sw::AbsolutePath root = sw::ProcessRoots::get()._project;
    for ( const utf8* pName : { "Config/Server/Online/Hub.json", "Config/Server/Online/Hub.external.json" } )
    {
        sw::ServerConfig config;
        SW_REQUIRE_TRUE_MSG( sw::ConfigReader::readConfigFile( config, sw::ConfigReader::resolveConfigPath( pName ) ) == sw::ReadResult::Read, pName );
        SW_EXPECT_TRUE_MSG( config._adminServicePort > 0, pName );
        sw::OnlineServerConfig onlineConfig;
        SW_REQUIRE_TRUE_MSG( sw::OnlineServerConfig::readFile( onlineConfig, sw::FileUtil::toDiskPath( sw::OnlineServerConfig::makeConfigPath( root.join( pName ).str() ) ) ) == sw::ReadResult::Read, pName );
        sw::JSONDocument adminKit;
        SW_REQUIRE_TRUE_MSG( parseKitSettings( onlineConfig, "admin", adminKit ), pName );
        SW_EXPECT_EQUAL( size_t( 0 ), adminKit.getRoot().get( "_listSeedAdmin" ).size() );
    }
}

/**
 * @brief [OnlineServerConfigTest] `_base` 위에 덮으면 키트 설정이 키 단위로 합쳐진다 — 덮는 파일이 적은 키만 바뀌고 나머지 바탕 키 · 키트는 남는다
 * @details 저장소의 바깥 판(`Hub.external.online.json`)이 바탕 판의 차이만 적는다. 바탕의 개발 칸(시드 계정 · 가벼운 해시)은 덮는 쪽이 빈 값으로 끈다.
 */
SW_TEST_CASE( OnlineServerConfigTest, BaseLayerMergesKitSettingsByKey )
{
    sw::OnlineServerConfig baseConfig;
    sw::OnlineServerConfig externalConfig;
    const sw::AbsolutePath root = sw::ProcessRoots::get()._project;
    SW_REQUIRE_TRUE( sw::OnlineServerConfig::readFile( baseConfig, root.join( "Config/Server/Online/Hub.online.json" ) ) == sw::ReadResult::Read );
    SW_REQUIRE_TRUE( sw::OnlineServerConfig::readFile( externalConfig, root.join( "Config/Server/Online/Hub.external.online.json" ) ) == sw::ReadResult::Read );

    SW_EXPECT_EQUAL( sw::string( "main" ), externalConfig._storeName );            // 덮은 맨 위 칸
    SW_EXPECT_EQUAL( baseConfig._maxConnections, externalConfig._maxConnections ); // 적지 않은 맨 위 칸은 바탕 값
    SW_EXPECT_EQUAL( baseConfig._mapKit.size(), externalConfig._mapKit.size() );   // 적지 않은 키트도 바탕에서 온다
    SW_EXPECT_TRUE( baseConfig._mapKit.at( sw::string( "chat" ) ) == externalConfig._mapKit.at( sw::string( "chat" ) ) );

    sw::JSONDocument baseAccount;
    sw::JSONDocument externalAccount;
    SW_REQUIRE_TRUE( parseKitSettings( baseConfig, "account", baseAccount ) );
    SW_REQUIRE_TRUE( parseKitSettings( externalConfig, "account", externalAccount ) );
    SW_EXPECT_EQUAL( sw::string( "SW_HUB_TICKET_KEY" ), externalAccount.getRoot().get( "_ticketKeySecretEnvironment" ).asString() ); // 더한 키
    SW_EXPECT_EQUAL( size_t( 0 ), externalAccount.getRoot().get( "_listSeedTestAccount" ).size() );                                  // 배열은 통째로 바뀐다
    SW_EXPECT_TRUE( baseAccount.getRoot().get( "_listSeedTestAccount" ).size() > 0 );
    SW_EXPECT_EQUAL( baseAccount.getRoot().get( "_login" ).describe(), externalAccount.getRoot().get( "_login" ).describe() ); // 적지 않은 키는 바탕 값
}

/**
 * @brief [OnlineServerConfigTest] 옛 배열 꼴(`_listKit`)은 모르는 키로 거절하고, 바탕 파일이 없으면 읽지 못한다
 * @details `_base` 사슬 · 순환 규칙은 설정 층 테스트(`ConfigManagerTest.BaseChainIsRelativeToTheFileAndRejectsCycles`)가 본다. 여기서는 온라인 설정도 그 길을 지나는지만 본다.
 */
SW_TEST_CASE( OnlineServerConfigTest, RejectsOldKitArrayAndMissingBase )
{
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_LOG( "Config.BaseMissing" );
    sw::OnlineServerConfig config;
    const sw::string       oldArray = sw::test::OnlineRuntimeFixture::withBaseSettings( R"({ "_listKit": [ { "_name": "testkit", "_settings": {} } ] })" );
    SW_EXPECT_FALSE( sw::ConfigReader::readConfigJSON( config, oldArray, "old array" ) );
    const sw::AbsolutePath missingBasePath = sw::test::TestRunner::makeScratchPath( "MissingBase.online.json" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( missingBasePath, R"({ "_base": "__missing.online.json" })" ).has_value() );
    SW_EXPECT_TRUE( sw::OnlineServerConfig::readFile( config, missingBasePath ) == sw::ReadResult::Invalid );
}

SW_TEST_FILE_END()
