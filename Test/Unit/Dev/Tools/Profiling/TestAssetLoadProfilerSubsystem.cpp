#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Tools/Profiling/AssetLoadProfilerSubsystem.h"

#include "Engine/Animation/Facial/VisemeTrack.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/IAssetTypeSource.h"
#include "Engine/Data/Content/ScopedGameplayFrame.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAssetLoadProfilerSubsystem )

// 에셋 로드 기록의 켜짐 — 로드 워커가 읽는 것은 게임 스레드가 뜬 사본이다(nogpu).

using namespace sw;

namespace
{
    /** @struct AssetLoadProfilerSubsystemTestAccess @brief `AssetLoadProfilerSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetLoadProfilerSubsystemTestAccess
    {
        static constexpr const utf8* kIsEnabled = "isEnabled";

        static bool isEnabled( const AssetLoadProfilerSubsystem& self ) { return test::ReflectedMethod<bool()>::call( self, kIsEnabled ); }
    };

    /** @struct GameplayReadTestUtil @brief 임시 도메인의 파일을 읽고 엔진 기록부가 센 동기 읽기 수를 봅니다. */
    struct GameplayReadTestUtil
    {
        static uint32 getCount()
        {
            const AssetLoadProfilerSubsystem* const pProfiler = engine::EngineScopeUtil::findSubsystem<AssetLoadProfilerSubsystem>();
            return pProfiler != nullptr ? pProfiler->getSyncReadTotal()._count : 0;
        }
        static bool writeFile( const test::ScopedScratchDomain& domain, const utf8* pName ) { return FileUtil::writeFile( domain.makeDiskPath( pName ), "<A/>" ).has_value(); }
        static bool readFile( const utf8* pName )
        {
            string text;
            return AssetIO::readTextAsset( test::ScopedScratchDomain::makeID( pName ), text );
        }
    };
} // namespace

/**
 * @brief [AssetLoadProfilerTest] 콘솔이 `gv_assetLoadProfile` 을 바꿔도 다시 뜨기(`refreshEnabled`) 전까지 사본은 그대로고, 뜬 뒤에 새 값이다
 * @details 변이: `isEnabled` 가 변수를 직접 읽으면(다른 스레드의 잠금 없는 읽기) 첫 기대가 진다.
 */
SW_TEST_CASE( AssetLoadProfilerTest, OtherThreadsReadTheRefreshedCopy )
{
    GlobalVariableManager& variables = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>();
    GlobalVariableInfo*    pInfo     = variables.findVariable( "gv_assetLoadProfile" );
    SW_REQUIRE_NOT_NULL( pInfo );
    test::ScopedGlobalVariableValue profileValue{ *pInfo, "1" }; // 케이스가 어떻게 끝나도 앞 값으로 되돌린다
    SW_REQUIRE_TRUE( profileValue.isApplied() );

    AssetLoadProfilerSubsystem profiler;
    profiler.refreshEnabled();
    SW_EXPECT_TRUE( AssetLoadProfilerSubsystemTestAccess::isEnabled( profiler ) );

    SW_REQUIRE_TRUE( profileValue.set( "0" ) );
    SW_EXPECT_TRUE( AssetLoadProfilerSubsystemTestAccess::isEnabled( profiler ) ); // 아직 뜨지 않았다
    profiler.refreshEnabled();
    SW_EXPECT_FALSE( AssetLoadProfilerSubsystemTestAccess::isEnabled( profiler ) );
}

/**
 * @brief [AssetLoadProfilerTest] 플레이 프레임 안에서 게임 스레드가 파일을 읽으면 세고 경고한다
 * @details 변이: `AssetIO` 입구의 `SW_DEV_CALL` 이나 구현의 등록 줄을 빼면 수와 로그 기대가 진다.
 */
SW_TEST_CASE( AssetLoadProfilerTest, GameplayReadIsReported )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy liveRun{ false };
    SW_REQUIRE_TRUE( GameplayReadTestUtil::writeFile( domain, "gameplay_read.xml" ) );
    const uint32 before = GameplayReadTestUtil::getCount();
    SW_EXPECT_LOG( "AssetLoad.SyncReadInGameplay" );
    {
        const ScopedGameplayFrame gameplayFrame{ true };
        SW_EXPECT_TRUE( GameplayReadTestUtil::readFile( "gameplay_read.xml" ) );
    }
    SW_EXPECT_EQUAL( before + 1, GameplayReadTestUtil::getCount() );
}

/**
 * @brief [AssetLoadProfilerTest] 에셋 계층을 지나지 않고 디스크를 바로 읽어도 플레이 프레임이면 한 번 세고, 허용 구간과 워커의 읽기는 세지 않는다
 * @details 변이: `FileReadDiagnostics` 가 기록부에 알리지 않으면 수와 로그 기대가 진다(셰이더 캐시 · 설정 파일의 동기 읽기가 보이지 않던 상태).
 */
SW_TEST_CASE( AssetLoadProfilerTest, DirectFileReadIsReported )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy liveRun{ false };
    SW_REQUIRE_TRUE( GameplayReadTestUtil::writeFile( domain, "direct_read.xml" ) );
    const auto readDirect = [&domain]()
    {
        string text;
        return FileUtil::readTextFile( domain.makeDiskPath( "direct_read.xml" ), text ).has_value();
    };
    const uint32 before = GameplayReadTestUtil::getCount();
    SW_EXPECT_TRUE( readDirect() ); // 플레이 프레임 밖
    SW_EXPECT_LOG( "AssetLoad.SyncReadInGameplay" );
    const ScopedGameplayFrame gameplayFrame{ true };
    {
        const ScopedSyncReadAllowance loadingScreen;
        SW_EXPECT_TRUE( readDirect() );
    }
    bool   bWorkerRead = false;
    thread worker{ ThreadTestAccess::getKey(), "TestWorker", [&bWorkerRead, &readDirect]()
    { bWorkerRead = readDirect(); } };
    worker.join();
    SW_EXPECT_TRUE( bWorkerRead );
    SW_EXPECT_EQUAL( before, GameplayReadTestUtil::getCount() );
    SW_EXPECT_TRUE( readDirect() );
    SW_EXPECT_EQUAL( before + 1, GameplayReadTestUtil::getCount() );
}

/** @brief [AssetLoadProfilerTest] 플레이 프레임 밖 · 허용 구간(로딩 화면) · 워커의 읽기는 세지 않는다. 경고가 나면 케이스가 진다 */
SW_TEST_CASE( AssetLoadProfilerTest, ReadsOutsideGameplayAreNotReported )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy liveRun{ false };
    SW_REQUIRE_TRUE( GameplayReadTestUtil::writeFile( domain, "loading_read.xml" ) );
    const uint32 before = GameplayReadTestUtil::getCount();
    {
        const ScopedGameplayFrame notPlaying{ false };
        SW_EXPECT_TRUE( GameplayReadTestUtil::readFile( "loading_read.xml" ) );
    }
    const ScopedGameplayFrame gameplayFrame{ true };
    {
        const ScopedSyncReadAllowance loadingScreen;
        SW_EXPECT_TRUE( GameplayReadTestUtil::readFile( "loading_read.xml" ) );
    }
    bool   bWorkerRead = false;
    thread worker{ ThreadTestAccess::getKey(), "TestWorker", [&bWorkerRead]()
    { bWorkerRead = GameplayReadTestUtil::readFile( "loading_read.xml" ); } };
    worker.join();
    SW_EXPECT_TRUE( bWorkerRead );
    SW_EXPECT_EQUAL( before, GameplayReadTestUtil::getCount() );
}

/** @brief [AssetLoadProfilerTest] 미리 읽어 쥔 에셋을 플레이 프레임에서 얻는 것은 읽기가 아니다 */
SW_TEST_CASE( AssetLoadProfilerTest, PreloadedAssetIsNotReported )
{
    static constexpr string_view             kPath = "engine/animation/lip_sync.xml";
    const test::ScopedDeterministicRunPolicy liveRun{ false };
    const shared_ptr<const LipSyncSettings>  pHeld     =SharedAssetCache<LipSyncSettings>::load( kPath ).snapshot();
    const uint32                             before    = GameplayReadTestUtil::getCount();
    {
        const ScopedGameplayFrame gameplayFrame{ true };
        SW_EXPECT_TRUE( SharedAssetCache<LipSyncSettings>::load( kPath ).snapshot() == pHeld );
    }
    SW_EXPECT_NOT_NULL( pHeld.get() );
    SW_EXPECT_EQUAL( before, GameplayReadTestUtil::getCount() );
}

/**
 * @brief [AssetLoadProfilerTest] 들고 있던 팩 목록은 종류 표를 무효로 한 뒤에도 플레이 프레임에서 매니페스트를 읽지 않는다
 * @details 콘텐츠 감시의 첫 틱이 표를 무효로 한다. 변이: `invalidate` 가 목록을 비우기만 하면 첫 플레이 프레임이 팩마다 매니페스트를 읽는다.
 */
SW_TEST_CASE( AssetLoadProfilerTest, InvalidatedPackListIsNotReadInGameplay )
{
    const test::ScopedDeterministicRunPolicy liveRun{ false };
    SW_REQUIRE_TRUE( ContentPackList::loadCached( "game" ).has_value() );
    engine::EngineScopeUtil::getSubsystem<IAssetTypeSource>().invalidate();
    const uint32 before = GameplayReadTestUtil::getCount();
    {
        const ScopedGameplayFrame gameplayFrame{ true };
        SW_EXPECT_TRUE( ContentPackList::loadCached( "game" ).has_value() );
    }
    SW_EXPECT_EQUAL( before, GameplayReadTestUtil::getCount() );
}

SW_TEST_FILE_END()
