/**
 * @file TestRHIContractCheck.cpp
 * @brief RHI 계약 검사의 요청(`RHIContractCheck::request`)이 컴파일을 부른 스레드에서 끝내고 렌더 스레드에는 스테이지만 넘기는가입니다(GPU 없음. 검사 자체는 시나리오 `rendering/rhi_contract` 가 본다).
 */
#include "pch.h"

#include "Dev/Tools/Client/Render/RHIContractCheck.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHICompiledGraphicsStages.h"
#include "Engine/Rendering/Renderer/Diagnostics/RenderDebugRegistrySubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/ScopedFakeShaderBytecode.h"

SW_TEST_FILE_BEGIN( TestRHIContractCheck )

using namespace sw;

/**
 * @brief [RHIContractCheckTest] 요청은 컴파일된 스테이지를 싣고 한 번만 꺼내지며, 컴파일하지 못하면 요청이 없다
 * @details 변이: 컴파일 실패에도 요청하면 앞의 nullptr 단언이, 꺼낸 뒤 비우지 않으면 끝 단언이, 스테이지를 채우지 않고 넘기면 정점 단언이 진다.
 */
SW_TEST_CASE( RHIContractCheckTest, RequestCarriesCompiledStagesOnce )
{
    const test::ScopedFakeShaderBytecode shaders;
    test::FakeRHIDevice                  device;
    RenderDebugRegistrySubsystem         registry;
    {
        SW_EXPECT_LOG( "RHI.PipelineFrontUnbound" );
        SW_EXPECT_FALSE( RHIContractCheck::request( device, registry ) ); // 앞단을 묶기 전이라 컴파일하지 못한다
        SW_EXPECT_NULL( registry.getRHIContractCheckRequest().take().get() );
    }
    device.bindResourceFront( RHIBackend::Vulkan, device.getCapabilities() ); // 가짜 공급자는 SPIR-V 만 낸다

    SW_REQUIRE_TRUE( RHIContractCheck::request( device, registry ) );
    SW_REQUIRE_TRUE( RHIContractCheck::request( device, registry ) ); // 꺼내기 전의 두 번째 요청은 앞 것을 바꾼다
    const unique_ptr<RHICompiledGraphicsStages> stages = registry.getRHIContractCheckRequest().take();
    SW_REQUIRE_NOT_NULL( stages.get() );
    SW_EXPECT_TRUE( stages->_vertex.isPresent() );
    SW_EXPECT_TRUE( stages->_pixel.isPresent() );
    SW_EXPECT_NULL( registry.getRHIContractCheckRequest().take().get() );
}

SW_TEST_FILE_END()
