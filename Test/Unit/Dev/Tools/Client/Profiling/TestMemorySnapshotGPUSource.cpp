// MemorySnapshotGPUSourceTest — 메모리 스냅숏의 GPU 원천은 지금 그리는 장치의 추적기를 싣고, 장치가 없으면 싣지 않는다(nogpu).
#include "pch.h"

#include "Dev/Tools/Profiling/Memory/MemorySnapshotSources.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMemorySnapshotGPUSource )

using namespace sw;

/** @brief [MemorySnapshotGPUSourceTest] 등록된 원천을 채우면 GPU 추적기는 장치가 있을 때만 그 장치의 것이고 이름도 함께 온다 */
SW_TEST_CASE( MemorySnapshotGPUSourceTest, FollowsTheRenderDevice )
{
    MemorySnapshotSources sources;
    MemorySnapshotSourceRegistration::fillAll( sources );
    const IEngineRenderer* const pEngineRenderer = engine::EngineScopeUtil::findSubsystem<IEngineRenderer>();
    const IRHIDevice* const      pDevice         = pEngineRenderer != nullptr ? pEngineRenderer->findDevice() : nullptr;
    SW_EXPECT_TRUE( ( sources._pGPUTracker != nullptr ) == ( pDevice != nullptr ) );
    SW_EXPECT_TRUE( sources._gpuBackendName.empty() == ( pDevice == nullptr ) );
}

SW_TEST_FILE_END()
