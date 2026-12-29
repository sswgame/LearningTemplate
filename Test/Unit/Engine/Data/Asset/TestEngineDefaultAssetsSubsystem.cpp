// EngineDefaultSettingsTest — 엔진 기본 설정 표: 기동이 등록한 형식을 모두 읽어 두고, 디스크 IO 를 막은 스레드(렌더 스레드 패킷)에서 읽어도 디스크를 읽지 않는다.
#include "pch.h"

#include "Core/Concurrency/ScopedDisallowDiskIO.h"
#include "Core/File/ProcessRoots.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/System/Config/EngineDefaultSettings.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestEngineDefaultAssetsSubsystem )

using namespace sw;

namespace
{
    /** @struct EngineDefaultAssetsSubsystemTestAccess @brief `EngineDefaultAssetsSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EngineDefaultAssetsSubsystemTestAccess
    {
        static constexpr const utf8* kListLoadedSettingsField = "_listLoadedSettings";

        static const vector<EngineDefaultAssetsSubsystem::LoadedSettings>& getLoadedSettings( const EngineDefaultAssetsSubsystem& self ) { return test::ReflectedFieldRead::readReference<vector<EngineDefaultAssetsSubsystem::LoadedSettings>>( self, kListLoadedSettingsField ); }
    };
} // namespace

/**
 * @brief [EngineDefaultSettingsTest] 등록한 기본 설정은 기동이 모두 걷어 읽어 칸에 걸었고, 디스크 IO 를 막은 구간에서 읽어도 단언이 없다
 * @details 이 층은 위 층 형식을 include 하지 못해 등록자의 칸(`getDefault` 가 읽는 그 칸)으로 본다. 형식의 `getDefault` 는 `MeshLODSystemTest.DefaultSettingsReadWithoutDiskIO` 가 본다.
 *          변이: `EngineDefaultAssetsSubsystem::initializeSubsystem` 에서 `loadDefaultSettings` 를 빼거나, 호스트 걷기가 사슬을 남기지 않거나, 등록자가 사슬에 붙지 않으면 진다.
 */
SW_TEST_CASE( EngineDefaultSettingsTest, StartupLoadsEveryRegisteredDefault )
{
    const test::ScopedAssertCapture     capture;
    const EngineDefaultAssetsSubsystem* pDefaultAssets = engine::EngineScopeUtil::findSubsystem<EngineDefaultAssetsSubsystem>();
    SW_REQUIRE_NOT_NULL( pDefaultAssets );
    uint32 hostCount = 0;
    {
        const ScopedDisallowDiskIO forbidden;
        for ( const EngineDefaultAssetsSubsystem::LoadedSettings& loaded : EngineDefaultAssetsSubsystemTestAccess::getLoadedSettings( *pDefaultAssets ) )
        {
            hostCount += string_view{ loaded._moduleName } == "Engine" ? 1u : 0u;
            SW_EXPECT_TRUE_MSG( loaded._pAutoRegister->_target.get() == loaded._pValue.get(), loaded._moduleName.c_str() );
        }
    }
    SW_EXPECT_TRUE( hostCount >= 4u );                                                    // MeshLODSettings · CharacterLODSettings · NavMeshSettings · RenderBlendPresetTable
    SW_EXPECT_TRUE( EngineDefaultSettingsAutoRegister::getChain().getHead() == nullptr ); // 걷은 뒤라 다음 모듈 라이브러리가 제 것만 단다
    SW_EXPECT_EQUAL( 0u, capture.getCount() );
}

/**
 * @brief [EngineDefaultSettingsTest] 고정 자리의 기동 설정(`EngineStartupSettings`)도 같은 기동이 읽어 칸에 걸었고, 디스크 IO 를 막은 구간에서 처음 불러도 단언이 없다
 * @details 단위 테스트는 소스 트리에서 돌아 개발 정책 표(정체성 규칙)도 읽혀 있다. 참조 칸 표는 EngineDev 의 것이라 `AssetReferenceFieldsTest` 가 본다. 셰이더 DDC · 경고 목록은 모든 프로세스가 읽는다.
 *          변이: 등록자의 `_pIsNeeded` 를 거꾸로 보거나, 기동이 사슬을 읽지 않거나, 표를 처음 부르는 쪽이 디스크를 읽으면 진다.
 */
SW_TEST_CASE( EngineDefaultSettingsTest, StartupSettingsReadWithoutDiskIO )
{
    SW_REQUIRE_TRUE( ProcessRoots::get()._bSourceTree != 0 );
    const test::ScopedAssertCapture     capture;
    const EngineDefaultAssetsSubsystem* pDefaultAssets = engine::EngineScopeUtil::findSubsystem<EngineDefaultAssetsSubsystem>();
    SW_REQUIRE_NOT_NULL( pDefaultAssets );
    uint32 hostCount = 0;
    for ( const EngineDefaultAssetsSubsystem::LoadedSettings& loaded : EngineDefaultAssetsSubsystemTestAccess::getLoadedSettings( *pDefaultAssets ) )
    {
        hostCount += string_view{ loaded._moduleName } == "Engine" ? 1u : 0u;
    }
    SW_EXPECT_TRUE( hostCount >= 7u ); // 기본 설정 넷 + 정체성 규칙 · 셰이더 DDC · 경고 목록
    {
        const ScopedDisallowDiskIO forbidden;
        SW_EXPECT_FALSE( pDefaultAssets->getIdentityRules()._listImportedFolder.empty() );
    }
    SW_EXPECT_EQUAL( 0u, capture.getCount() );
}

SW_TEST_FILE_END()
