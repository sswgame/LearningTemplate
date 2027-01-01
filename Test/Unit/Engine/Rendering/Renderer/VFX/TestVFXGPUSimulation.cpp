#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"
#include "Engine/Rendering/Renderer/VFX/VFXGPUSimulation.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestVFXGPUSimulation )

using namespace sw;

/**
 * @brief [VFXGPUSimulationTest] 깊이를 읽는 방법은 충돌을 켠 방출기만 센다 — 장면 깊이를 읽는 방출기가 없으면 렌더러가 지난 깊이를 옮기지 않는다
 * @details 방법의 기본값이 `SceneDepth` 라 충돌을 끈 방출기까지 세면 모든 GPU 입자가 전체 화면 깊이 복사를 켠다.
 */
SW_TEST_CASE( VFXGPUSimulationTest, CollisionMethodCountsOnlyCollidingEmitters )
{
    const shared_ptr<VFXEmitterDef> pDef = sw::make_shared<VFXEmitterDef>();
    vector<GPUParticleBatch>        listBatch( 1 );
    vector<GPUVFXMeshEmitter>       listMeshEmitter;
    listBatch[0]._request._pDef = pDef;

    SW_EXPECT_FALSE( VFXGPUSimulation::usesCollisionMethod( listBatch, listMeshEmitter, VFXCollisionMethod::SceneDepth ) );

    pDef->_collision._mode = VFXCollisionMode::Bounce;
    SW_EXPECT_TRUE( VFXGPUSimulation::usesCollisionMethod( listBatch, listMeshEmitter, VFXCollisionMethod::SceneDepth ) );
    SW_EXPECT_FALSE( VFXGPUSimulation::usesCollisionMethod( listBatch, listMeshEmitter, VFXCollisionMethod::RainOcclusion ) );

    // 메시 방출기도 읽는 쪽이다.
    listMeshEmitter.resize( 1 );
    listMeshEmitter[0]._request._pDef = pDef;
    listBatch.clear();
    SW_EXPECT_TRUE( VFXGPUSimulation::usesCollisionMethod( listBatch, listMeshEmitter, VFXCollisionMethod::SceneDepth ) );
}

SW_TEST_FILE_END()
