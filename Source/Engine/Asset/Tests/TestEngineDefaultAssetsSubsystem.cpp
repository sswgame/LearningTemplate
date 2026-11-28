// EngineDefaultSettingsTest — 엔진 기본 설정 표: 기동이 등록한 형식을 모두 읽어 두고, 디스크 IO 를 막은 스레드(렌더 스레드 패킷)에서 읽어도 디스크를 읽지 않는다.
#include "pch.h"

#include "Core/Concurrency/DiskIOForbiddenScope.h"
#include "Core/TestFramework/ScopedAssertCapture.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Foundation/EngineSubsystems.h"

using namespace sw;

/**
 * @brief [EngineDefaultSettingsTest] 등록한 기본 설정은 기동이 모두 걷어 읽어 칸에 걸었고, 디스크 IO 를 막은 구간에서 읽어도 단언이 없다
 * @details 이 층은 위 층 형식을 include 하지 못해 등록자의 칸(`getDefault` 가 읽는 그 칸)으로 본다. 형식의 `getDefault` 는 `MeshLODSystemTest.DefaultSettingsReadWithoutDiskIO` 가 본다.
 *          변이: `EngineDefaultAssetsSubsystem::initializeSubsystem` 에서 `loadDefaultSettings` 를 빼거나, 호스트 걷기가 사슬을 남기지 않거나, 등록자가 사슬에 붙지 않으면 진다.
 */
SW_TEST_CASE( EngineDefaultSettingsTest, StartupLoadsEveryRegisteredDefault )
{
    const test::ScopedAssertCapture     capture;
    const EngineDefaultAssetsSubsystem* pDefaultAssets = engine::findSubsystem<EngineDefaultAssetsSubsystem>();
    SW_REQUIRE_NOT_NULL( pDefaultAssets );
    uint32 hostCount = 0;
    {
        const DiskIOForbiddenScope forbidden;
        for ( const EngineDefaultAssetsSubsystem::LoadedSettings& loaded : pDefaultAssets->getLoadedSettings() )
        {
            hostCount += string_view{ loaded._moduleName } == "Engine" ? 1u : 0u;
            SW_EXPECT_TRUE_MSG( loaded._pRegistrar->_slot.get() == loaded._pValue.get(), loaded._moduleName.c_str() );
        }
    }
    SW_EXPECT_TRUE( hostCount >= 3u );                                                 // MeshLODSettings · CharacterLODSettings · NavMeshSettings
    SW_EXPECT_TRUE( EngineDefaultSettingsRegistrar::getChain().getHead() == nullptr ); // 걷은 뒤라 다음 모듈 라이브러리가 제 것만 단다
    SW_EXPECT_EQUAL( 0u, capture.getCount() );
}
