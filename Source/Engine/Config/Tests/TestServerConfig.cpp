// ServerConfig — 저장소의 서버 설정이 모두 엄격하게 읽히고, 저장소 · 캐시 항목 배열이 값 구조체 본문으로 읽힌다(nogpu). 비밀(`ServerSecret`)은 서버 코드라 `Config/Server/Tests` 가 본다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/ServerConfig.h"
#include "Engine/Reflection/TypeInfo.h"

/**
 * @brief [ServerConfigTest] 저장소의 서버 설정이 모두 읽히고, 저장소 · 캐시 항목 배열이 값 구조체 본문으로 읽힌다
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

    // 항목 배열은 값 구조체 본문의 배열이다(래핑 없음).
    const sw::string    json = R"({ "_ops": { "_maxConnections": 64, "_idleTimeoutSeconds": 10, "_requestTimeoutMs": 5000, "_processSampleIntervalMs": 1000, "_minFrameDumpIntervalMs": 10000, "_loadWarningIntervalMs": 60000, "_crashTailTicks": 40, "_livenessTimeoutMs": 10000 },
                                  "_admin": { "_idleTimeoutSeconds": 300 },
                                  "_listStore": [ { "_name": "accounts", "_driver": "sqlite", "_connection": "Saved/accounts.db" } ],
                                  "_listCache": [ { "_name": "presence", "_driver": "resp", "_endpoint": "127.0.0.1:6379", "_secretEnvironment": "SW_CACHE_AUTH" } ] })";
    sw::ConfigSubsystem manager;
    SW_REQUIRE_TRUE( manager.loadConfigFromDetachedText<sw::ServerConfig>( json, "inline" ) );
    const sw::ServerConfig* pConfig = manager.getConfig<sw::ServerConfig>();
    SW_REQUIRE_NOT_NULL( pConfig );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pConfig->_listStore.size() );
    SW_EXPECT_EQUAL( sw::string( "sqlite" ), pConfig->_listStore[0]._driver );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pConfig->_listCache.size() );
    SW_EXPECT_EQUAL( sw::string( "SW_CACHE_AUTH" ), pConfig->_listCache[0]._secretEnvironment );
}
