// VFXSimulationSpaceTest — 방출기가 렌더 스레드에 싣는 요청(생성 행렬 · 힘장 · 재생 토큰)과 컴포넌트의 재생 · 이펙트 품질 · 그리기 값. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/VFX/GPUParticle.h"
#include "Engine/Rendering/VFX/SceneVFXProviderSubsystem.h"
#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/Rendering/VFX/VFXGPUEmitter.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/VFX/VFXTestCurve.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestVFXSimulationSpace )

using namespace sw;

namespace
{
    /** @struct VFXComponentTestAccess @brief `VFXComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VFXComponentTestAccess
    {
        static constexpr const utf8* kSetRenderFlags = "setRenderFlags";

        static void setRenderFlags( VFXComponent& self, const PrimitiveRenderFlags& renderFlags ) { test::ReflectedMethod<void( const PrimitiveRenderFlags& )>::call( self, kSetRenderFlags, renderFlags ); }
    };

    struct VFXSimulationSpaceTestUtil
    {
        static constexpr float32 kStep = 0.1f;

        /** @brief 움직이지 않는 입자를 상자에서 내는 방출기입니다. */
        static VFXEmitterDef makeEmitter( VFXSimulationSpace space )
        {
            VFXEmitterDef emitter;
            emitter._name               = "Rain";
            emitter._texturePath        = "game/rain.dds";
            emitter._maxParticles       = 256;
            emitter._duration           = Duration::fromSeconds( 10.0 );
            emitter._spawnRate          = 100.0f;
            emitter._lifetimeMin        = Duration::fromSeconds( 5.0 );
            emitter._lifetimeMax        = Duration::fromSeconds( 5.0 );
            emitter._shape._halfExtents = float3{ 2.0f, 0.5f, 3.0f };
            emitter._space              = space;
            test::VFXTestCurve::setOverLife( emitter, test::VFXTestCurve::make( 1.0f ) );
            return emitter;
        }

        /** @brief 받은 입자 그리기의 패스 · 레이어 값만 모읍니다. */
        class RenderFlagsSink final : public ISceneParticleSink
        {
        public:
            vector<PrimitiveRenderFlags> _listRenderFlags;

            void addGPUParticles( const VFXGPUEmitterRequest& request, const ISceneParticleSink::BatchDesc& desc ) override
            {
                (void)request;
                _listRenderFlags.push_back( desc._renderFlags );
            }
            void addGPUMeshEmitter( const VFXGPUEmitterRequest& request, const MeshInstanceBatch& batch, const float4x4& world, float32 meshRadius ) override
            {
                (void)request;
                (void)batch;
                (void)world;
                (void)meshRadius;
            }
        };
    };
    using Util = VFXSimulationSpaceTestUtil;
} // namespace

/** @brief [VFXSimulationSpaceTest] 요청은 새 입자를 시뮬레이션 공간으로 옮기는 행렬을 싣는다 — 월드 공간 입자가 태어난 자리에 남는 것은 컴퓨트가 이 행렬을 생성에만 쓰기 때문이다 */
SW_TEST_CASE( VFXSimulationSpaceTest, RequestCarriesTheEmitterTransform )
{
    float4x4 emitterToSimulation{};
    emitterToSimulation._41 = 4.0f;
    VFXGPUEmitter gpuEmitter{ make_shared<const VFXEmitterDef>( Util::makeEmitter( VFXSimulationSpace::World ) ), 7u, 1.0f };
    gpuEmitter.setEmitterTransform( emitterToSimulation );
    VFXGPUEmitterRequest request;
    gpuEmitter.updateRequest( request );
    SW_EXPECT_EQUAL( 0, Memory::compare( &emitterToSimulation, &request._emitterToSimulation, sizeof( float4x4 ) ) );
}

/** @brief [VFXSimulationSpaceTest] 지난 요청을 제자리에서 고쳐도 단계 수 · 힘장 · 재생 토큰이 모두 이번 값이다 */
SW_TEST_CASE( VFXSimulationSpaceTest, GPURequestIsUpdatedInPlace )
{
    VFXGPUEmitter        gpuEmitter{ make_shared<const VFXEmitterDef>( Util::makeEmitter( VFXSimulationSpace::World ) ), 7u, 1.0f };
    VFXGPUEmitterRequest request;
    VFXForceEnvironment  environment;
    environment._listForce.resize( 2 );
    environment._windVelocity = float3{ 3.0f, 0.0f, 0.0f };
    gpuEmitter.setForceEnvironment( environment );
    gpuEmitter.updateRequest( request );
    const shared_ptr<const VFXGPURunToken> pFirstRun = request._pRunToken;
    SW_EXPECT_TRUE( request._pDef.get() == &gpuEmitter.getDef() );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), request._environment._listForce.size() );
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), request._stepCount );

    gpuEmitter.setForceEnvironment( VFXForceEnvironment{} );
    gpuEmitter.update( Util::kStep );
    gpuEmitter.updateRequest( request );
    SW_EXPECT_TRUE( request._pRunToken == pFirstRun );
    SW_EXPECT_TRUE( request._environment._listForce.empty() );
    SW_EXPECT_EQUAL( 0.0f, request._environment._windVelocity._x );
    SW_EXPECT_TRUE( request._stepCount > 0 );
    SW_EXPECT_EQUAL( gpuEmitter.getStepCount(), request._stepCount );

    gpuEmitter.restart();
    gpuEmitter.updateRequest( request );
    SW_EXPECT_FALSE( request._pRunToken == pFirstRun );
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), request._stepCount );
}

/**
 * @brief [VFXSimulationSpaceTest] 이펙트 품질(생성 배율)을 바꾸면 다음 재생부터 따른다 — 효과를 다시 읽지 않는 풀의 효과가 옛 품질에 남지 않는다
 * @details 변이: `play` 가 배율을 견주지 않으면 배율 0 에서도 입자가 나와 진다.
 */
SW_TEST_CASE( VFXSimulationSpaceTest, ReplayFollowsTheEffectsQuality )
{
    GlobalVariableInfo* const pScale = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_effectsSpawnScale" );
    SW_REQUIRE_NOT_NULL( pScale );
    shared_ptr<VFXEffectDef> pEffect = make_shared<VFXEffectDef>();
    pEffect->_listEmitter.push_back( Util::makeEmitter( VFXSimulationSpace::Local ) );

    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "Effect" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    VFXComponent* const pComponent = pObject->addComponent<VFXComponent>();
    SW_REQUIRE_NOT_NULL( pComponent );
    manager.mergePendingAdds();
    const test::ScopedGlobalVariableValue full{ *pScale, "1" };
    pComponent->setEffect( pEffect );
    manager.beginPlay();
    pComponent->play();
    manager.update( GameSeconds{ 0.1f } ); // 한 프레임이 도는 걸음 한도(8) 안
    SW_EXPECT_TRUE( pComponent->getSpawnedParticleCount() > 0u );

    const test::ScopedGlobalVariableValue off{ *pScale, "0" };
    pComponent->play();
    manager.update( GameSeconds{ 0.1f } ); // 한 프레임이 도는 걸음 한도(8) 안
    SW_EXPECT_EQUAL( uint64{ 0 }, pComponent->getSpawnedParticleCount() );
}

/**
 * @brief [VFXSimulationSpaceTest] 이펙트 품질이 바뀌어 다시 지은 재생에서도 끈 방출기는 꺼진 채다 — 켜진 방출기만 새 배율로 낸다
 * @details 변이: `play` 가 방출기째 다시 만들면 끈 방출기가 다시 켜져 진다.
 */
SW_TEST_CASE( VFXSimulationSpaceTest, ReplayAtNewQualityKeepsDisabledEmitters )
{
    GlobalVariableInfo* const pScale = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_effectsSpawnScale" );
    SW_REQUIRE_NOT_NULL( pScale );
    shared_ptr<VFXEffectDef> pEffect = make_shared<VFXEffectDef>();
    pEffect->_listEmitter.push_back( Util::makeEmitter( VFXSimulationSpace::Local ) );
    pEffect->_listEmitter.push_back( Util::makeEmitter( VFXSimulationSpace::Local ) );

    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "Effect" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    VFXComponent* const pComponent = pObject->addComponent<VFXComponent>();
    SW_REQUIRE_NOT_NULL( pComponent );
    manager.mergePendingAdds();
    const test::ScopedGlobalVariableValue full{ *pScale, "1" };
    pComponent->setEffect( pEffect );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pComponent->setEmitterEnabled( 0, false ) );

    const test::ScopedGlobalVariableValue half{ *pScale, "0.5" };
    pComponent->play();
    manager.update( GameSeconds{ 0.1f } ); // 한 프레임이 도는 걸음 한도(8) 안
    SW_EXPECT_FALSE( pComponent->isEmitterEnabled( 0 ) );
    SW_EXPECT_TRUE( pComponent->isEmitterEnabled( 1 ) );
    SW_EXPECT_NULL( pComponent->findEmitterGPURequest( 0 ) );
    const VFXGPUEmitterRequest* const pRequest = pComponent->findEmitterGPURequest( 1 );
    SW_REQUIRE_NOT_NULL( pRequest );
    SW_EXPECT_NEAR( 0.5f, pRequest->_spawnScale, 1.0e-6f );
}

/**
 * @brief [VFXSimulationSpaceTest] 되풀이하는 효과는 다시 재생하지 않아도 이펙트 품질을 따른다 — 비처럼 끝나지 않는 효과가 씬이 끝날 때까지 옛 품질에 남지 않는다
 * @details 변이: `onTick` 이 배율을 견주지 않으면 배율 0 에서도 입자가 나와 진다.
 */
SW_TEST_CASE( VFXSimulationSpaceTest, LoopingEffectFollowsTheEffectsQuality )
{
    GlobalVariableInfo* const pScale = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_effectsSpawnScale" );
    SW_REQUIRE_NOT_NULL( pScale );
    shared_ptr<VFXEffectDef> pEffect = make_shared<VFXEffectDef>();
    pEffect->_listEmitter.push_back( Util::makeEmitter( VFXSimulationSpace::Local ) );
    pEffect->_listEmitter.back()._loopMode = LoopMode::Loop;

    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "Effect" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    VFXComponent* const pComponent = pObject->addComponent<VFXComponent>();
    SW_REQUIRE_NOT_NULL( pComponent );
    manager.mergePendingAdds();
    const test::ScopedGlobalVariableValue full{ *pScale, "1" };
    pComponent->setEffect( pEffect );
    manager.beginPlay();
    pComponent->play();
    manager.update( GameSeconds{ 0.1f } ); // 한 프레임이 도는 걸음 한도(8) 안
    SW_EXPECT_TRUE( pComponent->getSpawnedParticleCount() > 0u );

    const test::ScopedGlobalVariableValue off{ *pScale, "0" };
    manager.update( GameSeconds{ 0.1f } );
    SW_EXPECT_EQUAL( uint64{ 0 }, pComponent->getSpawnedParticleCount() );
}

/**
 * @brief [VFXSimulationSpaceTest] 빌보드 방출기의 입자 그리기는 컴포넌트의 패스 · 레이어 값을 싣는다 — 입자 패스가 뷰 컬링 슬롯으로 거르는 값이다
 * @details 변이: 수집이 값을 싣지 않으면 기본값(모든 패스 · 레이어 0)으로 남아 캡처를 끈 효과가 CCTV 에, 레이어 3 의 효과가 레이어 0 카메라에 그려진다.
 */
SW_TEST_CASE( VFXSimulationSpaceTest, BillboardBatchCarriesComponentRenderFlags )
{
    GlobalVariableInfo* const pScale = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_effectsSpawnScale" );
    SW_REQUIRE_NOT_NULL( pScale );
    const test::ScopedGlobalVariableValue full{ *pScale, "1" };
    shared_ptr<VFXEffectDef>              pEffect = make_shared<VFXEffectDef>();
    pEffect->_listEmitter.push_back( Util::makeEmitter( VFXSimulationSpace::Local ) );

    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "Effect" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    VFXComponent* const pComponent = pObject->addComponent<VFXComponent>();
    SW_REQUIRE_NOT_NULL( pComponent );
    manager.mergePendingAdds();
    PrimitiveRenderFlags hidden{};
    hidden._bRenderInCapture = false;
    hidden._renderLayerMask  = 1u << 3;
    VFXComponentTestAccess::setRenderFlags( *pComponent, hidden );
    pComponent->setEffect( pEffect );
    manager.beginPlay();
    pComponent->play();
    manager.update( GameSeconds{ 0.1f } );

    Util::RenderFlagsSink           sink;
    const SceneVFXProviderSubsystem provider{ manager };
    provider.contributeParticles( sink );
    SW_REQUIRE_EQUAL( size_t{ 1 }, sink._listRenderFlags.size() );
    SW_EXPECT_TRUE( sink._listRenderFlags[0] == hidden );
}

SW_TEST_FILE_END()
