/**
 * @file TestEngineRenderer.cpp
 * @brief GPU 없이 보는 `EngineRenderer` 의 장치 분실 답 — 잃은 장치는 Config 정책대로 끝내거나(종료 코드 DeviceLost) 다시 만든다(감사 R-2).
 * @details 실제 백엔드의 손실(개발 명령 `rhi.removeDevice`)은 가짜 디바이스의 `debugRemoveDevice` 로 대신한다 — 둘 다 `RHITransferSerials::markLost` 하나를 세운다.
 */
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Renderer/EngineRenderer.h"
#include "Engine/System/Config/RHIBackend.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEngineRenderer )

using namespace sw;

namespace
{
    /** @struct EngineRendererTestAccess @brief `EngineRenderer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EngineRendererTestAccess
    {
        static constexpr const utf8* kDecideDeviceLostResponse = "decideDeviceLostResponse";

        static optional<RHIDeviceLostPolicy> decideDeviceLostResponse( const IRHIDevice& device, RHIBackend backend, RHIDeviceLostPolicy policy ) { return test::ReflectedMethod<optional<RHIDeviceLostPolicy>( const IRHIDevice&, RHIBackend, RHIDeviceLostPolicy )>::callStatic<EngineRenderer>( kDecideDeviceLostResponse, device, backend, policy ); }
    };
} // namespace

/**
 * @brief [EngineRendererTest] 잃지 않은 장치는 답이 없고, `rhi.removeDevice` 뒤의 장치는 `Quit` 정책이면 끝낸다(종료 코드 `DeviceLost`)
 * @details `EngineRenderer` 는 이 답을 프레임마다 묻고(`submitFrame`) `Quit` 면 그 프레임에 `QuitRequestSubsystem( DeviceLost )` 를 건다 — 분실 뒤 다음 게임 스레드 프레임 안에 정해진 코드로 끝나는 근거다.
 */
SW_TEST_CASE( EngineRendererTest, LostDeviceQuitsWithDeviceLostCode )
{
    test::FakeRHIDevice device;
    SW_EXPECT_FALSE( device.isDeviceLost() );
    SW_EXPECT_FALSE_MSG( EngineRendererTestAccess::decideDeviceLostResponse( device, RHIBackend::DirectX12, RHIDeviceLostPolicy::Quit ).has_value(), "a live device must not end the loop" );

    SW_EXPECT_TRUE( device.debugRemoveDevice() );
    SW_EXPECT_TRUE_MSG( device.isDeviceLost(), "IRHIDevice::isDeviceLost must read the backend's transfer-serial loss mark" );
    const optional<RHIDeviceLostPolicy> response = EngineRendererTestAccess::decideDeviceLostResponse( device, RHIBackend::DirectX12, RHIDeviceLostPolicy::Quit );
    SW_EXPECT_TRUE_MSG( response.has_value() && *response == RHIDeviceLostPolicy::Quit, "the Quit policy must quit (ProcessExitCode::DeviceLost)" );
}

/**
 * @brief [EngineRendererTest] `Recreate` 정책은 다시 만들 수 있는 백엔드(DX11 · DX12 · Vulkan)에서만 다시 만들고, OpenGL · WebGPU 는 끝낸다(감사 R-2)
 * @details 다시 만드는 길은 개발 · 배포 공통이라(`GameHostLoop::applyPendingDeviceChange`) 판정은 백엔드만 본다.
 */
SW_TEST_CASE( EngineRendererTest, RecreatePolicyQuitsOnBackendsThatCannotRecreate )
{
    test::FakeRHIDevice device;
    SW_REQUIRE_TRUE( device.debugRemoveDevice() );
    const RHIBackend arrRecreatable[] = { RHIBackend::DirectX11, RHIBackend::DirectX12, RHIBackend::Vulkan };
    for ( const RHIBackend backend : arrRecreatable )
    {
        const optional<RHIDeviceLostPolicy> response = EngineRendererTestAccess::decideDeviceLostResponse( device, backend, RHIDeviceLostPolicy::Recreate );
        SW_EXPECT_TRUE_MSG( response.has_value() && *response == RHIDeviceLostPolicy::Recreate, RHI::getBackendTypeName( backend ) );
    }
    const RHIBackend arrQuitOnly[] = { RHIBackend::OpenGL, RHIBackend::WebGPU };
    for ( const RHIBackend backend : arrQuitOnly )
    {
        SW_EXPECT_FALSE_MSG( RHI::canRecreateAfterDeviceLost( backend ), RHI::getBackendTypeName( backend ) );
        const optional<RHIDeviceLostPolicy> response = EngineRendererTestAccess::decideDeviceLostResponse( device, backend, RHIDeviceLostPolicy::Recreate );
        SW_EXPECT_TRUE_MSG( response.has_value() && *response == RHIDeviceLostPolicy::Quit, RHI::getBackendTypeName( backend ) );
    }
}

SW_TEST_FILE_END()
