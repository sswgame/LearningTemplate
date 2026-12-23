// FrameResourceRegistryTest: 머티리얼 버퍼 등록만 바뀌면 리소스 번호는 늘고 머티리얼을 뺀 번호는 그대로다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/FrameResourceRegistry.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFrameResourceRegistry )

using namespace sw;

/**
 * @brief [FrameResourceRegistryTest] 배치마다 바뀌는 머티리얼 버퍼는 머티리얼 번호 칸이 없는 PassCB 를 다시 채우게 하지 않는다
 * @details 변이: 머티리얼 등록이 `getNonMaterialVersion` 도 올리면 PassCB 를 다시 채우고, `getVersion` 을 올리지 않으면 새 버퍼를 걸지 않는다.
 */
SW_TEST_CASE( FrameResourceRegistryTest, MaterialBufferKeepsTheNonMaterialVersion )
{
    FrameResourceRegistry registry;
    const uint32          version     = registry.getVersion();
    const uint32          nonMaterial = registry.getNonMaterialVersion();

    registry.registerBuffer( EngineStructuredBuffer::Materials, RHIBufferHandle{}, RHIBufferSRVIndex{ 1 } );
    SW_EXPECT_TRUE( registry.getVersion() != version );
    SW_EXPECT_EQUAL( nonMaterial, registry.getNonMaterialVersion() );

    registry.registerBuffer( EngineStructuredBuffer::Lights, RHIBufferHandle{}, RHIBufferSRVIndex{ 2 } );
    SW_EXPECT_TRUE( registry.getNonMaterialVersion() != nonMaterial );
}

SW_TEST_FILE_END()
