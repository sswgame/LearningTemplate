/**
 * @file TestNetSimulationBench.cpp
 * @brief 한 프로세스 여러 월드 하니스(`NetSimulationHarness`)의 스텝 비용입니다 — 클라이언트 월드 1 · 4 · 16 개에서 600 스텝.
 *        시간 문턱은 두지 않고 값을 로그(`NetSimulationBenchTest.*`)로 남긴다.
 * @details 재는 법: Release 에서 `App --test --test-run-disabled --test-filter=NetSimulationBenchTest.*` 5 번, 줄마다 중앙값.
 *          월드마다 바닥과 떨어지는 상자들이 있고 세션은 없다 — 월드 틱(물리 포함)과 연결 유지의 바닥 비용이고, 복제 비용은 들지 않는다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/IClock.h"

#include "Dev/Game/Base/Network/NetSimulationHarness.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Game/Base/Network/NetSimulationHarnessTestAccess.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"

SW_TEST_FILE_BEGIN( TestNetSimulationBench )

using namespace sw;

namespace
{
    struct NetSimulationBenchGame final : public INetSimulationGame
    {
        static constexpr uint32 kBoxCount = 32; ///< 월드마다의 움직이는 강체 수

        unique_ptr<INetSimulationSession> createSession( NetSimulationWorld& world ) override
        {
            GameObjectManager& manager = world.getObjectManager();
            (void)test::PhysicsTestBodies::addBox( manager, "Ground", float3{ 0.0f, -0.5f, 0.0f }, float3{ 60.0f, 0.5f, 60.0f }, PhysicsBodyType::Static );
            for ( uint32 index = 0; index < kBoxCount; ++index )
            {
                StringBuilder<constant::buffer::kMax32> name;
                name.appendFormat( "Box%#", index );
                (void)test::PhysicsTestBodies::addBox( manager, name.toString().c_str(), float3{ static_cast<float32>( index ) * 1.5f - 24.0f, 3.0f, 0.0f }, float3{ 0.5f, 0.5f, 0.5f },
                                                       PhysicsBodyType::Dynamic );
            }
            return nullptr;
        }
    };

    struct NetSimulationBenchInternal
    {
        static constexpr uint32 kConnectTickLimit = 600;
        static constexpr uint32 kStepCount        = 600;

        static bool isEveryClientConnected( const NetSimulationHarness& harness, void* /*pContext*/ ) { return NetSimulationHarnessTestAccess::isEveryClientConnected( harness ); }

        /** @brief 클라이언트 월드 @p clientCount 개가 모두 붙은 뒤 600 스텝의 시간을 로그로 남깁니다. 모두 붙었고 끝까지 붙어 있으면 true 입니다. */
        static bool measureSteps( uint32 clientCount )
        {
            NetSimulationBenchGame game;
            NetSimulationHarness   harness;
            NetSimulationDesc      desc{};
            desc._hostSettings._maxConnections          = static_cast<int32>( clientCount );
            desc._hostSettings._maxConnectionsPerRemote = 0; // 상한 없음 — 클라이언트가 모두 한 주소에서 온다
            if ( harness.initialize( GameInstanceSubsystem::getSubsystem<SceneSubsystem>().getSceneEngineSubsystems(), desc, &game ) == false )
                return false;
            for ( uint32 index = 0; index < clientCount; ++index )
            {
                if ( harness.addClient( NetSimulationLinkConditions{} ).has_value() == false )
                    return false;
            }
            if ( NetSimulationHarnessTestAccess::stepUntil( harness, &isEveryClientConnected, nullptr, kConnectTickLimit ).has_value() == false )
                return false;

            const MonotonicNanoseconds start = ClockReference::realTime().now(); // 게임 층은 OS 시계 헤더(`Stopwatch`)를 보지 않는다 — 측정은 실제 시계를 이름으로 고른다
            harness.stepTicks( kStepCount );
            const int64 totalMicros = ( ClockReference::realTime().now() - start ).toMicroseconds();
            SW_LOG_INFO_ID( "NetSimulationBenchTest.StepCost", "%# client world(s): %# steps %# us (%# us per step)", clientCount, kStepCount, totalMicros, totalMicros / kStepCount );
            return harness.getClientCount() == static_cast<int32>( clientCount ) && NetSimulationHarnessTestAccess::isEveryClientConnected( harness );
        }
    };
} // namespace

/** @brief [NetSimulationBenchTest] 클라이언트 월드 1 · 4 · 16 개의 600 스텝 비용입니다(월드마다 움직이는 강체 32 개). */
SW_TEST_CASE( NetSimulationBenchTest, StepCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = NetSimulationBenchInternal;
    SW_EXPECT_TRUE( Internal::measureSteps( 1 ) );
    SW_EXPECT_TRUE( Internal::measureSteps( 4 ) );
    SW_EXPECT_TRUE( Internal::measureSteps( 16 ) );
}

SW_TEST_FILE_END()
