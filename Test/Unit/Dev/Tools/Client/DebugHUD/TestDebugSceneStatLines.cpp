/**
 * @file TestDebugSceneStatLines.cpp
 * @brief 디버그 HUD 의 씬 통계 값(`DebugSceneStatLines`) — 광원 · 방출기 · 네트워크 · 소리 · 물리 · 틱 비용 · 레벨별 드로우를 헤드리스로 확인합니다.
 */
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"
#include "Core/String/FormatString.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Client/DebugHUD/DebugSceneStatLines.h"

#include "Engine/Audio/AudioPublishedState.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Rendering/Renderer/Diagnostics/FrameDebugDrawEvent.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneBuilder.h"
#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/Rendering/Visual/Component/RectLightComponent.h"
#include "Engine/Rendering/Visual/Component/SpotLightComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Tick/TickBatchRegistrySubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/Scene.h"

#include "Foundation/Network/Message/NetStatsReport.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"

#include "Unit/Engine/Rendering/VFX/VFXTestCurve.h"
#include "Unit/Engine/World/Object/GameObject/SceneIterationTestAccess.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestDebugSceneStatLines )
using namespace sw;

namespace
{
    /** @struct DebugSceneStatLinesTestAccess @brief `DebugSceneStatLines` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DebugSceneStatLinesTestAccess
    {
        static constexpr const utf8* kCollectLevelDrawCosts = "collectLevelDrawCosts";

#if defined( SW_DO_CHECKS )
        static void collectLevelDrawCosts( const sw::vector<sw::SceneDrawRecord>& listDraw, const sw::vector<uint32>& listLevel, uint32 levelCount, sw::vector<sw::DebugLevelDrawCost>& outListCost ) { sw::test::ReflectedMethod<void( const sw::vector<sw::SceneDrawRecord>&, const sw::vector<uint32>&, uint32, sw::vector<sw::DebugLevelDrawCost>& )>::callStatic<sw::DebugSceneStatLines>( kCollectLevelDrawCosts, listDraw, listLevel, levelCount, outListCost ); }
#endif
    };

    /** @brief @p label 줄의 값입니다. 줄이 없으면 `(missing)` 입니다. */
    sw::string readValue( const sw::DebugHUDSectionWriter& writer, const sw::string_view label )
    {
        for ( uint32 index = 0; index < writer.getLineCount(); ++index )
        {
            if ( sw::string_view( writer.getLineAt( index )._label ) == label )
                return sw::string( writer.getLineAt( index )._value );
        }
        return sw::string( "(missing)" );
    }

#if defined( SW_DO_CHECKS )
    /** @brief 초기화를 마친 것으로 둔 불투명 머티리얼입니다. */
    sw::shared_ptr<sw::Material> makeReadyMaterial()
    {
        sw::shared_ptr<sw::Material> material = sw::Material::create();
        SW_EXPECT_TRUE( material->loadFromDetachedText( "<MaterialDef formatVersion=\"0\" name=\"StatWall\" shaderPath=\"engine/shaders/surface/forward_lit.hlsl\" surfaceModel=\"Lit\"/>" ) );
        material->setInitState( sw::AsyncLoadState::Ready );
        return material;
    }

    bool addCube( sw::GameObjectManager& manager, const utf8* pName, const sw::shared_ptr<sw::Mesh>& pMesh, sw::Material* pMaterial, bool bVisible )
    {
        sw::GameObject* const pObject = manager.createGameObject( sw::hashed_string( pName ) );
        if ( pObject == nullptr )
            return false;
        sw::MeshComponent* const pComponent = pObject->addComponent<sw::MeshComponent>();
        if ( pComponent == nullptr )
            return false;
        pComponent->setMesh( pMesh );
        pComponent->setMaterial( pMaterial );
        pComponent->setVisible( bVisible );
        return true;
    }
#endif
} // namespace

/** @brief [DebugSceneStatLinesTest] 광원 수 · 그림자를 내는 광원 수와 이름에 `Shadow` 가 든 패스의 드로우 합 */
SW_TEST_CASE( DebugSceneStatLinesTest, LightLines )
{
    sw::GameObjectManager manager;
    sw::GameObject* const pObject = manager.createGameObject( sw::hashed_string( "Lamp" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::PointLightComponent* const pPoint = pObject->addComponent<sw::PointLightComponent>();
    sw::SpotLightComponent* const  pSpot  = pObject->addComponent<sw::SpotLightComponent>();
    SW_REQUIRE_NOT_NULL( pPoint );
    SW_REQUIRE_NOT_NULL( pSpot );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<sw::RectLightComponent>() );
    pPoint->setCastShadows( true );
    pSpot->setCastShadows( false );
    manager.mergePendingAdds();

    sw::RenderFrameStats stats;
    stats._listPass = {
        sw::RenderFrameStats::PassStats{"ShadowAtlas",  4, 40},
        sw::RenderFrameStats::PassStats{  "CSMShadow",  6, 60},
        sw::RenderFrameStats::PassStats{    "GBuffer", 10, 90}
    };
    stats._shadowViewCount = 7;
    sw::DebugHUDSectionWriter writer{ sw::SceneIterationTestAccess::getKey() };
    sw::DebugSceneStatLines::writeLights( writer, manager, &stats );
    SW_EXPECT_EQUAL( sw::string( "7" ), readValue( writer, "shadow views" ) );
    SW_EXPECT_EQUAL( sw::string( "3" ), readValue( writer, "lights" ) );
    SW_EXPECT_EQUAL( sw::string( "1" ), readValue( writer, "shadow casting lights" ) );
    SW_EXPECT_EQUAL( sw::string( "2 (10 draws)" ), readValue( writer, "shadow passes" ) );
}

/** @brief [DebugSceneStatLinesTest] 재생 중인 효과 · 방출기 · CPU 입자 수 */
SW_TEST_CASE( DebugSceneStatLinesTest, ParticleLines )
{
    sw::GlobalVariableInfo* const pScale = sw::engine::EngineScopeUtil::getSubsystem<sw::GlobalVariableManager>().findVariable( "gv_effectsSpawnScale" );
    SW_REQUIRE_NOT_NULL( pScale );
    const sw::test::ScopedGlobalVariableValue full{ *pScale, "1" };

    sw::VFXEmitterDef emitter{};
    emitter._name         = "Spark";
    emitter._texturePath  = "game/rain.dds";
    emitter._maxParticles = 64;
    emitter._duration     = sw::Duration::fromSeconds( 10.0 );
    emitter._spawnRate    = 100.0f;
    emitter._lifetimeMin  = sw::Duration::fromSeconds( 5.0 );
    emitter._lifetimeMax  = sw::Duration::fromSeconds( 5.0 );
    sw::test::VFXTestCurve::setOverLife( emitter, sw::test::VFXTestCurve::make( 1.0f ) );
    sw::shared_ptr<sw::VFXEffectDef> pEffect = sw::make_shared<sw::VFXEffectDef>();
    pEffect->_listEmitter.push_back( emitter );            // GPU 가 되는 방출기
    emitter._collision._mode = sw::VFXCollisionMode::Kill; // 물리 선분 충돌은 CPU 전용
    pEffect->_listEmitter.push_back( emitter );

    sw::GameObjectManager manager;
    sw::GameObject* const pObject = manager.createGameObject( sw::hashed_string( "Effect" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::VFXComponent* const pComponent = pObject->addComponent<sw::VFXComponent>();
    SW_REQUIRE_NOT_NULL( pComponent );
    manager.mergePendingAdds();
    pComponent->setEffect( pEffect );
    manager.beginPlay();
    pComponent->play();
    manager.update( sw::GameSeconds{ 0.1f } );

    sw::DebugHUDSectionWriter writer{ sw::SceneIterationTestAccess::getKey() };
    sw::DebugSceneStatLines::writeParticles( writer, manager );
    SW_EXPECT_EQUAL( sw::string( "1 (1 playing)" ), readValue( writer, "effects" ) );
    SW_EXPECT_EQUAL( sw::string( "2" ), readValue( writer, "emitters" ) );
    SW_EXPECT_TRUE( pComponent->getCPUAliveParticleCount() > 0u );
    sw::fixed_string<sw::constant::buffer::kMax32> particleText;
    sw::formatstring( particleText, "%#", pComponent->getCPUAliveParticleCount() );
    SW_EXPECT_EQUAL( particleText.toString(), readValue( writer, "CPU particles" ) );
}

/** @brief [DebugSceneStatLinesTest] 네트워크 대역 · 복제 셈과 세션이 없을 때 */
SW_TEST_CASE( DebugSceneStatLinesTest, NetworkLines )
{
    sw::NetStatsReport report;
    report._connectionCount        = 2;
    report._sentBytesPerSecond     = 2048.0f;
    report._receivedBytesPerSecond = 512.0f;
    report._listReplicaEntry       = {
        sw::NetStatsReplicaEntry{"bullets", 3, 400}
    };
    sw::DebugHUDSectionWriter writer{ sw::SceneIterationTestAccess::getKey() };
    sw::DebugSceneStatLines::writeNetwork( writer, &report );
    SW_EXPECT_EQUAL( sw::string( "2 connections" ), readValue( writer, "network" ) );
    SW_EXPECT_EQUAL( sw::string( "2.0 KiB/s" ), readValue( writer, "sent" ) );
    SW_EXPECT_EQUAL( sw::string( "0.5 KiB/s" ), readValue( writer, "received" ) );
    SW_EXPECT_EQUAL( sw::string( "3 updates, 400 bytes" ), readValue( writer, "replicated bullets" ) );

    writer.reset();
    sw::DebugSceneStatLines::writeNetwork( writer, nullptr );
    SW_EXPECT_EQUAL( sw::string( "off" ), readValue( writer, "network" ) );
}

/** @brief [DebugSceneStatLinesTest] 보이스 · 이벤트 인스턴스 · 버린 이벤트와 오디오가 없을 때 */
SW_TEST_CASE( DebugSceneStatLinesTest, AudioLines )
{
    sw::AudioEngineStats stats{};
    stats._voiceCount        = 5;
    stats._realVoiceCount    = 3;
    stats._virtualVoiceCount = 2;
    stats._instanceCount     = 4;
    stats._droppedEventCount = 1;
    sw::DebugHUDSectionWriter writer{ sw::SceneIterationTestAccess::getKey() };
    sw::DebugSceneStatLines::writeAudio( writer, &stats );
    SW_EXPECT_EQUAL( sw::string( "5 (3 real, 2 virtual)" ), readValue( writer, "voices" ) );
    SW_EXPECT_EQUAL( sw::string( "4" ), readValue( writer, "instances" ) );
    SW_EXPECT_EQUAL( sw::string( "1" ), readValue( writer, "dropped" ) );

    writer.reset();
    sw::DebugSceneStatLines::writeAudio( writer, nullptr );
    SW_EXPECT_EQUAL( sw::string( "none" ), readValue( writer, "service" ) );
}

/** @brief [DebugSceneStatLinesTest] 직전 프레임의 생성 수와 일괄 틱 시간이 긴 타입부터 상한까지 */
SW_TEST_CASE( DebugSceneStatLinesTest, TickCostLines )
{
    sw::FrameProfilerSubsystem                profiler;
    const sw::vector<sw::DebugSceneStatLines::TypeCount> listType{
        sw::DebugSceneStatLines::TypeCount{sw::hashed_string( "FastType" ), 1, 1},
        sw::DebugSceneStatLines::TypeCount{sw::hashed_string( "SlowType" ), 5, 4}
    };
    sw::DebugHUDSectionWriter writer{ sw::SceneIterationTestAccess::getKey() };
    sw::DebugSceneStatLines::writeTickCost( writer, profiler, listType, 2 );
    SW_EXPECT_EQUAL( sw::string( "off (profile.trace on)" ), readValue( writer, "profiler" ) );

    profiler.enableForProcess();
    profiler.addCount( profiler.registerScope( sw::ProfileKey::kObjectsSpawned.c_str() ), 3 );
    profiler.addSample( profiler.registerScope( sw::TickBatchUtil::makeScopeName( "FastType" ).c_str() ), 500000 );
    profiler.addSample( profiler.registerScope( sw::TickBatchUtil::makeScopeName( "SlowType" ).c_str() ), 2000000 );
    profiler.endFrame();

    writer.reset();
    sw::DebugSceneStatLines::writeTickCost( writer, profiler, listType, 1 );
    SW_EXPECT_EQUAL( sw::string( "3" ), readValue( writer, "spawned last frame" ) );
    SW_EXPECT_EQUAL( sw::string( "0" ), readValue( writer, "destroyed last frame" ) );
    SW_EXPECT_EQUAL( sw::string( "2.000 ms (4)" ), readValue( writer, "tick SlowType" ) );
    SW_EXPECT_EQUAL( sw::string( "(missing)" ), readValue( writer, "tick FastType" ) ); // 상한 1

    writer.reset();
    writer.showAllLines();
    sw::DebugSceneStatLines::writeTickCost( writer, profiler, listType, 1 );
    SW_EXPECT_EQUAL( sw::string( "0.500 ms (1)" ), readValue( writer, "tick FastType" ) );
}

/** @brief [DebugSceneStatLinesTest] 강체 · 컴포넌트 수와 깨움 · 잠듦 감시 값 */
SW_TEST_CASE( DebugSceneStatLinesTest, PhysicsLines )
{
    sw::GameObjectManager manager;
    SW_REQUIRE_NOT_NULL( sw::test::PhysicsTestBodies::addBox( manager, "Floor", sw::float3{ 0.0f, -1.0f, 0.0f }, sw::float3{ 5.0f, 0.5f, 5.0f }, sw::PhysicsBodyType::Static ) );
    SW_REQUIRE_NOT_NULL( sw::test::PhysicsTestBodies::addBox( manager, "Crate", sw::float3{ 0.0f, 10.0f, 0.0f }, sw::float3{ 0.5f, 0.5f, 0.5f }, sw::PhysicsBodyType::Dynamic ) );
    manager.beginPlay();
    for ( uint32 frame = 0; frame < 4u; ++frame )
    {
        manager.update( sw::GameSeconds{ 1.0f / 60.0f } );
    }

    const sw::ScenePhysicsSubsystem& physics = manager.getSubsystem<sw::ScenePhysicsSubsystem>();
    sw::DebugHUDSectionWriter        writer{ sw::SceneIterationTestAccess::getKey() };
    sw::DebugSceneStatLines::writePhysics( writer, physics );
    SW_EXPECT_EQUAL( sw::string( "2" ), readValue( writer, "bodies 3D" ) );
    SW_EXPECT_EQUAL( sw::string( "2" ), readValue( writer, "components" ) );
    SW_EXPECT_EQUAL( sw::string( "0" ), readValue( writer, "contacts" ) );
    SW_EXPECT_TRUE( physics.getStepClock().getStepCount() > 0u );
    sw::fixed_string<sw::constant::buffer::kMax32> stepText;
    sw::formatstring( stepText, "%#", physics.getStepClock().getStepCount() );
    SW_EXPECT_EQUAL( stepText.toString(), readValue( writer, "steps" ) );

    const sw::AutomationWatchRegistration* const pAwake    = sw::AutomationWatchRegistry::find( "Physics.AwakeBodies" );
    const sw::AutomationWatchRegistration* const pSleeping = sw::AutomationWatchRegistry::find( "Physics.SleepingBodies" );
    SW_REQUIRE_NOT_NULL( pAwake );
    SW_REQUIRE_NOT_NULL( pSleeping );
    sw::AutomationWatchValue value{};
    SW_REQUIRE_TRUE( sw::AutomationWatchRegistry::read( *pAwake, sw::AutomationWatchQuery::make( &manager, {}, {} ), value ) );
    SW_EXPECT_NEAR( 1.0, value._number, 0.001 );
    SW_REQUIRE_TRUE( sw::AutomationWatchRegistry::read( *pSleeping, sw::AutomationWatchQuery::make( &manager, {}, {} ), value ) );
    SW_EXPECT_NEAR( 0.0, value._number, 0.001 );
}

#if defined( SW_DO_CHECKS )
/** @brief [DebugSceneStatLinesTest] 레벨마다 드로우는 서로 다른 배치 키의 수, 삼각형은 합 */
SW_TEST_CASE( DebugSceneStatLinesTest, LevelDrawCostGroupsByBatchKey )
{
    const sw::vector<sw::SceneDrawRecord> listDraw{
        sw::SceneDrawRecord{1, 7, 12},
        sw::SceneDrawRecord{2, 7, 12},
        sw::SceneDrawRecord{3, 9,  2},
        sw::SceneDrawRecord{4, 7, 12}
    };
    const sw::vector<uint32>           listLevel{ 0, 0, 0, 1 };
    sw::vector<sw::DebugLevelDrawCost> listCost;
    DebugSceneStatLinesTestAccess::collectLevelDrawCosts( listDraw, listLevel, 3, listCost );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listCost.size() );
    SW_EXPECT_EQUAL( 2u, listCost[0]._drawCount );
    SW_EXPECT_EQUAL( uint64{ 26 }, listCost[0]._triangleCount );
    SW_EXPECT_EQUAL( 1u, listCost[1]._drawCount );
    SW_EXPECT_EQUAL( 0u, listCost[2]._drawCount );
}

/** @brief [DebugSceneStatLinesTest] 같은 메시 · 머티리얼은 한 드로우로, 다른 머티리얼은 따로 세고 숨긴 메시는 뺀다 */
SW_TEST_CASE( DebugSceneStatLinesTest, LevelLinesCountRendererDraws )
{
    sw::Scene                    scene{ "DebugStats" };
    sw::GameObjectManager* const pManager = scene.getObjectManager();
    SW_REQUIRE_NOT_NULL( pManager );
    const sw::shared_ptr<sw::Mesh>     pCube  = sw::PrimitiveMeshBuilder::createBuiltinCube();
    const sw::shared_ptr<sw::Material> pFirst = makeReadyMaterial();
    const sw::shared_ptr<sw::Material> pOther = makeReadyMaterial();
    SW_REQUIRE_TRUE( addCube( *pManager, "A", pCube, pFirst.get(), true ) );
    SW_REQUIRE_TRUE( addCube( *pManager, "B", pCube, pFirst.get(), true ) );
    SW_REQUIRE_TRUE( addCube( *pManager, "C", pCube, pOther.get(), true ) );
    SW_REQUIRE_TRUE( addCube( *pManager, "Hidden", pCube, pFirst.get(), false ) );
    pManager->mergePendingAdds();

    sw::DebugHUDSectionWriter writer{ sw::SceneIterationTestAccess::getKey() };
    sw::DebugSceneStatLines::writeLevelCosts( writer, scene, {}, false );
    SW_EXPECT_EQUAL( sw::string( "2" ), readValue( writer, "persistent draws" ) );
    SW_EXPECT_EQUAL( sw::string( "36" ), readValue( writer, "persistent triangles" ) );
    SW_EXPECT_EQUAL( sw::string( "0" ), readValue( writer, "persistent validation errors" ) );
    SW_EXPECT_EQUAL( sw::string( "0" ), readValue( writer, "persistent texture KiB" ) ); // 텍스처 프로퍼티가 없는 머티리얼
}
#endif

SW_TEST_FILE_END()
