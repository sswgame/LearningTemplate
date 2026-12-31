// NetSimulationHarnessTest — 하니스 월드의 시작: 빌린 씬(에디터 재생)은 쓸 에셋을 읽은 뒤 함께 시작하고, 스스로 만든 씬은 바로 시작한다(nogpu, 루프백).
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/AssetStreamingQueueSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Dev/Tools/Network/Session/Interface/NetSimulationHarnessTestAccess.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Scene/PreloadRefTestComponent.h"

SW_TEST_FILE_BEGIN( TestNetSimulationHarness )

using namespace sw;

namespace
{
    /** @brief 월드마다 프리팹 하나를 가리키는 오브젝트를 둡니다. 세션은 없습니다. */
    struct PreloadRefGame final : public INetSimulationGame
    {
        string _prefabID{};

        unique_ptr<INetSimulationSession> createSession( NetSimulationWorld& world ) override
        {
            SW_EXPECT_TRUE( PreloadRefTestComponent::addObject( world.getObjectManager(), _prefabID ) );
            return nullptr;
        }
    };

    /** @brief 에디터 재생처럼 미리보기 씬을 빌려 줍니다. */
    class BorrowedSceneSource final : public INetSimulationSceneSource
    {
    public:
        Scene* acquireScene( NetPeerRole /*role*/, int32 /*worldIndex*/ ) override
        {
            ScenePreviewPolicy policy{};
            policy._tick = ScenePreviewTick::External;
            return engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().createPreviewScene( "NetSimulationHarnessTest", policy );
        }
        void releaseScene( Scene& scene ) override { (void)engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().destroyPreviewScene( &scene ); }
    };
} // namespace

/**
 * @brief [NetSimulationHarnessTest] 빌린 씬의 월드는 쓸 에셋이 캐시에 든 뒤 모두 같은 틱에 시작하고, 그 전에는 틱을 세지 않는다.
 *        없으면 재생을 시작한 에디터 프레임이 월드마다 에셋을 동기로 읽었다. 틱을 세면 읽기 속도에 따라 같은 시드가 다른 결과를 낸다
 */
SW_TEST_CASE( NetSimulationHarnessTest, BorrowedWorldsStartTogetherAfterTheirAssetsAreRead )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false }; // 결정적 실행은 기다리지 않는다
    const test::ScopedScratchDomain          domain;
    PreloadRefGame                           game;
    game._prefabID = test::ScopedScratchDomain::makeID( "netsim_part.prefab.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "netsim_part.prefab.xml" ), PreloadRefTestComponent::kPlainPrefabXML ).has_value() );

    BorrowedSceneSource  sceneSource;
    NetSimulationHarness harness;
    NetSimulationDesc    desc{};
    desc._pSceneSource = &sceneSource;
    SW_REQUIRE_TRUE( harness.initialize( engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().getSceneEngineSubsystems(), desc, &game ) );
    NetSimulationWorld& server = NetSimulationHarnessTestAccess::getServer( harness );
    SW_EXPECT_FALSE( server.getObjectManager().hasBegunPlay() ); // 요청을 낸 프레임이다
    const expected<int32> client = harness.addClient( NetSimulationLinkConditions{} );
    SW_REQUIRE_TRUE( client.has_value() );
    SW_EXPECT_EQUAL( uint32{ 0 }, harness.getTick() );

    AssetStreamingQueueSubsystem& queue = engine::EngineScopeUtil::getSubsystem<AssetStreamingQueueSubsystem>();
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&]()
    {
        queue.update();
        NetSimulationHarnessTestAccess::step( harness );
        return harness.getTick() > 0;
    } ) );
    NetSimulationWorld* const pClient = harness.findWorld( client.value() );
    SW_REQUIRE_NOT_NULL( pClient );
    SW_EXPECT_TRUE( server.getObjectManager().hasBegunPlay() );
    SW_EXPECT_TRUE( pClient->getObjectManager().hasBegunPlay() );
    SW_EXPECT_EQUAL( uint32{ 1 }, server.getLocalTick() );
    SW_EXPECT_EQUAL( uint32{ 1 }, pClient->getLocalTick() );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<PrefabCache>().isCached( game._prefabID ) );
}

/** @brief [NetSimulationHarnessTest] 스스로 만든 씬의 월드는 바로 시작한다 — 화면 없는 테스트 · 자동화가 부른 스텝 수만큼 틱이 간다 */
SW_TEST_CASE( NetSimulationHarnessTest, OwnedWorldsStartAtOnce )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    const test::ScopedScratchDomain          domain;
    PreloadRefGame                           game;
    game._prefabID = test::ScopedScratchDomain::makeID( "netsim_owned.prefab.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "netsim_owned.prefab.xml" ), PreloadRefTestComponent::kPlainPrefabXML ).has_value() );

    NetSimulationHarness harness;
    SW_REQUIRE_TRUE( harness.initialize( engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().getSceneEngineSubsystems(), NetSimulationDesc{}, &game ) );
    SW_EXPECT_TRUE( NetSimulationHarnessTestAccess::getServer( harness ).getObjectManager().hasBegunPlay() );
    harness.stepTicks( 1 );
    SW_EXPECT_EQUAL( uint32{ 1 }, harness.getTick() );
}

SW_TEST_FILE_END()
