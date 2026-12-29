#include "pch.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Tools/Profiling/AssetLoadProfilerSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct AssetLoadProfilerSubsystemTestAccess @brief `AssetLoadProfilerSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetLoadProfilerSubsystemTestAccess
    {
        static void reset( AssetLoadProfilerSubsystem& self )
        {
            ScopedLock<mutex> lock{ self._mutex };
            // 프레임 프로파일러 구간 번호는 그대로 둔다(같은 이름은 같은 번호다) — 누적만 비운다.
            for ( AssetLoadProfilerSubsystem::TypeEntry& entry : self._listType )
            {
                const hashed_string type = entry._summary._type;
                entry._summary           = AssetLoadTypeSummary{};
                entry._summary._type     = type;
            }
            self._listSlowest.clear();
            self._syncLoadTotal = AssetLoadProfilerSubsystem::SyncLoadTotal{};
            self._uniqueSyncLoadPath.clear();
        }
        static bool                                      isEnabled( const AssetLoadProfilerSubsystem& self ) { return self.isEnabled(); }
        static void                                      setSceneUpdateActive( AssetLoadProfilerSubsystem& self, bool bActive ) { self.setSceneUpdateActive( bActive ); }
        static void                                      recordSyncLoad( AssetLoadProfilerSubsystem& self, const utf8* pType, string_view path, uint64 elapsedNanoseconds ) { self.recordSyncLoad( pType, path, elapsedNanoseconds ); }
        static AssetLoadProfilerSubsystem::SyncLoadTotal getSceneUpdateSyncLoads( const AssetLoadProfilerSubsystem& self ) { return self.getSceneUpdateSyncLoads(); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestAssetLoadProfilerSubsystem )

// 에셋 로드 기록의 켜짐 — 로드 워커가 읽는 것은 게임 스레드가 뜬 사본이다(nogpu).

using namespace sw;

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

/** @brief [AssetLoadProfilerTest] 씬 갱신 안의 동기 로드만 세고 비우면 처음으로 돌아간다 */
SW_TEST_CASE( AssetLoadProfilerTest, SyncLoadsCountOnlyInsideTheSceneUpdate )
{
    AssetLoadProfilerSubsystem profiler;
    AssetLoadProfilerSubsystemTestAccess::recordSyncLoad( profiler, "Mesh", "a.mesh", AssetLoadProfilerSubsystem::kSyncLoadLogNanoseconds );
    SW_EXPECT_EQUAL( 0u, AssetLoadProfilerSubsystemTestAccess::getSceneUpdateSyncLoads( profiler )._count );

    AssetLoadProfilerSubsystemTestAccess::setSceneUpdateActive( profiler, true );
    AssetLoadProfilerSubsystemTestAccess::recordSyncLoad( profiler, "Mesh", "a.mesh", AssetLoadProfilerSubsystem::kSyncLoadLogNanoseconds );
    AssetLoadProfilerSubsystemTestAccess::recordSyncLoad( profiler, "Mesh", "a.mesh", AssetLoadProfilerSubsystem::kSyncLoadLogNanoseconds );
    AssetLoadProfilerSubsystemTestAccess::recordSyncLoad( profiler, "Mesh", "b.mesh", AssetLoadProfilerSubsystem::kSyncLoadLogNanoseconds - 1 ); // 문턱 아래라 알리지 않는다
    AssetLoadProfilerSubsystemTestAccess::setSceneUpdateActive( profiler, false );
    AssetLoadProfilerSubsystemTestAccess::recordSyncLoad( profiler, "Mesh", "c.mesh", AssetLoadProfilerSubsystem::kSyncLoadLogNanoseconds );
    const AssetLoadProfilerSubsystem::SyncLoadTotal total = AssetLoadProfilerSubsystemTestAccess::getSceneUpdateSyncLoads( profiler );
    SW_EXPECT_EQUAL( 3u, total._count );
    SW_EXPECT_EQUAL( AssetLoadProfilerSubsystem::kSyncLoadLogNanoseconds * 3 - 1, total._nanoseconds );
    AssetLoadProfilerSubsystemTestAccess::reset( profiler );
    SW_EXPECT_EQUAL( 0u, AssetLoadProfilerSubsystemTestAccess::getSceneUpdateSyncLoads( profiler )._count );
}

SW_TEST_FILE_END()
