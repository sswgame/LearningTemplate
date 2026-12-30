/**
 * @file TestEngineRenderer.cpp
 * @brief GPU 없이 보는 `EngineRenderer` 의 장치 복구(분실의 답 · 장치 교체의 차례)와 화면 출력 적용입니다. 잃은 장치는 Config 정책대로 끝내거나(종료 코드 DeviceLost) 다시 만든다(감사 R-2).
 * @details 실제 백엔드의 손실(개발 명령 `rhi.removeDevice`)은 가짜 디바이스의 `debugRemoveDevice` 로 대신한다 — 둘 다 `RHITransferSerials::markLost` 하나를 세운다.
 *          장치 교체는 단계의 몸통(`DeviceRecovery::Steps`)을 순서 기록으로 채워 차례만 본다.
 */
#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Renderer/EngineRenderer.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/RHIBackend.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestEngineRenderer )

using namespace sw;

namespace
{
    using DeviceRecovery = EngineRenderer::DeviceRecovery;

    /** @brief 장치 교체의 단계를 부른 차례대로 적습니다. 어느 백엔드가 서는지 · 다시 묶기가 성공하는지는 케이스가 정한다. */
    struct DeviceReplaceRecorder
    {
        static constexpr const utf8* kRelease = "release";
        static constexpr const utf8* kRebind  = "rebind";

        vector<string>     _listEvent;
        vector<RHIBackend> _listFailingBackend;      ///< 장치를 세우지 못하는 백엔드
        bool               _bRebindSucceeds{ true }; ///< 다시 묶기의 답

        /** @brief 이 기록을 채우는 단계입니다. 기록은 단계보다 오래 산다. */
        DeviceRecovery::Steps makeSteps()
        {
            DeviceRecovery::Steps steps;
            steps._releaseDependents = SW_DELEGATE_LAMBDA( Delegate<void()>, [this]()
            { _listEvent.push_back( kRelease ); } );
            steps._recreateDevice    = SW_DELEGATE_LAMBDA( Delegate<bool( RHIBackend )>, [this]( RHIBackend backend )
            {
                _listEvent.push_back( RHI::getBackendTypeName( backend ) );
                return VectorUtil::contains( _listFailingBackend, backend ) == false;
            } );
            steps._rebindDependents  = SW_DELEGATE_LAMBDA( Delegate<bool()>, [this]()
            {
                _listEvent.push_back( kRebind );
                return _bRebindSucceeds;
            } );
            return steps;
        }
    };

    /** @brief HDR10 을 받는 모니터의 가짜 장치로 둡니다. */
    void enableHDR10( test::FakeRHIDevice& device )
    {
        device._displayOutputSupport = static_cast<uint8>( RHICapabilities::makeColorSpaceBit( RHIColorSpace::SRGBNonLinear ) | RHICapabilities::makeColorSpaceBit( RHIColorSpace::HDR10ST2084 ) );
    }

    /** @brief HDR10 화면 출력 요청입니다. */
    DisplayOutputDesc makeHDR10Request()
    {
        DisplayOutputDesc request;
        request._colorSpace = RHIColorSpace::HDR10ST2084;
        return request;
    }
} // namespace

/**
 * @brief [EngineRendererTest] 잃지 않은 장치는 답이 없고, `rhi.removeDevice` 뒤의 장치는 `Quit` 정책이면 끝낸다(종료 코드 `DeviceLost`)
 * @details `EngineRenderer` 는 이 답을 프레임마다 묻고(`submitFrame`) `Quit` 면 그 프레임에 `QuitRequestSubsystem( DeviceLost )` 를 건다 — 분실 뒤 다음 게임 스레드 프레임 안에 정해진 코드로 끝나는 근거다.
 */
SW_TEST_CASE( EngineRendererTest, LostDeviceQuitsWithDeviceLostCode )
{
    test::FakeRHIDevice device;
    SW_EXPECT_FALSE( device.isDeviceLost() );
    SW_EXPECT_FALSE_MSG( DeviceRecovery::decideResponse( device, RHIBackend::DirectX12, RHIDeviceLostPolicy::Quit ).has_value(), "a live device must not end the loop" );

    SW_EXPECT_TRUE( device.debugRemoveDevice() );
    SW_EXPECT_TRUE_MSG( device.isDeviceLost(), "IRHIDevice::isDeviceLost must read the backend's transfer-serial loss mark" );
    const optional<RHIDeviceLostPolicy> response = DeviceRecovery::decideResponse( device, RHIBackend::DirectX12,RHIDeviceLostPolicy::Quit );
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
        const optional<RHIDeviceLostPolicy> response = DeviceRecovery::decideResponse( device, backend,RHIDeviceLostPolicy::Recreate );
        SW_EXPECT_TRUE_MSG( response.has_value() && *response == RHIDeviceLostPolicy::Recreate, RHI::getBackendTypeName( backend ) );
    }
    const RHIBackend arrQuitOnly[] = { RHIBackend::OpenGL, RHIBackend::WebGPU };
    for ( const RHIBackend backend : arrQuitOnly )
    {
        SW_EXPECT_FALSE_MSG( RHI::canRecreateAfterDeviceLost( backend ), RHI::getBackendTypeName( backend ) );
        const optional<RHIDeviceLostPolicy> response = DeviceRecovery::decideResponse( device, backend,RHIDeviceLostPolicy::Recreate );
        SW_EXPECT_TRUE_MSG( response.has_value() && *response == RHIDeviceLostPolicy::Quit, RHI::getBackendTypeName( backend ) );
    }
}

/** @brief [EngineRendererTest] 백엔드 교체는 장치에 매인 것을 옛 장치가 살아 있을 때 놓고, 새 장치가 선 뒤에 다시 묶는다 — 어기면 자원이 사라진 장치를 가리킨다 */
SW_TEST_CASE( EngineRendererTest, ReplaceDeviceReleasesBeforeAndRebindsAfterTheNewDevice )
{
    DeviceRecovery        recovery;
    DeviceReplaceRecorder recorder;
    SW_EXPECT_TRUE( recovery.replaceDevice( RHIBackend::Vulkan, RHIBackend::DirectX12, false, recorder.makeSteps() ) == BackendChangeResult::Applied );
    const vector<string> listExpected{ DeviceReplaceRecorder::kRelease, RHI::getBackendTypeName( RHIBackend::Vulkan ), DeviceReplaceRecorder::kRebind };
    SW_EXPECT_TRUE_MSG( recorder._listEvent == listExpected, "release -> requested device -> rebind" );
    SW_EXPECT_EQUAL( 0u, recovery.getFailedBackendChangeCount().get() );
    SW_EXPECT_EQUAL( 0u, recovery.getDeviceRecreateCount().get() );
}

/** @brief [EngineRendererTest] 요청한 백엔드가 서지 않으면 앞 백엔드로 장치를 세운 뒤 다시 묶고, 실패를 한 번 센다 */
SW_TEST_CASE( EngineRendererTest, ReplaceDeviceRestoresThePreviousBackendBeforeRebinding )
{
    SW_EXPECT_LOG( "Engine.RecreateDeviceFailedRestoringPrevious" );
    DeviceRecovery        recovery;
    DeviceReplaceRecorder recorder;
    recorder._listFailingBackend = { RHIBackend::Vulkan };
    SW_EXPECT_TRUE( recovery.replaceDevice( RHIBackend::Vulkan, RHIBackend::DirectX12, false, recorder.makeSteps() ) == BackendChangeResult::Restored );
    const vector<string> listExpected{ DeviceReplaceRecorder::kRelease, RHI::getBackendTypeName( RHIBackend::Vulkan ), RHI::getBackendTypeName( RHIBackend::DirectX12 ), DeviceReplaceRecorder::kRebind };
    SW_EXPECT_TRUE_MSG( recorder._listEvent == listExpected, "release -> requested device -> previous device -> rebind" );
    SW_EXPECT_EQUAL( 1u, recovery.getFailedBackendChangeCount().get() );
}

/** @brief [EngineRendererTest] 두 백엔드가 모두 서지 않으면 다시 묶지 않고 `Failed` 다 — 묶을 장치가 없다 */
SW_TEST_CASE( EngineRendererTest, ReplaceDeviceDoesNotRebindWithoutADevice )
{
    SW_EXPECT_LOG( "Engine.RecreateDeviceFailedRestoringPrevious" );
    SW_EXPECT_LOG( "Engine.FailedRestorePreviousRHI" );
    DeviceRecovery        recovery;
    DeviceReplaceRecorder recorder;
    recorder._listFailingBackend = { RHIBackend::Vulkan, RHIBackend::DirectX12 };
    SW_EXPECT_TRUE( recovery.replaceDevice( RHIBackend::Vulkan, RHIBackend::DirectX12, false, recorder.makeSteps() ) == BackendChangeResult::Failed );
    const vector<string> listExpected{ DeviceReplaceRecorder::kRelease, RHI::getBackendTypeName( RHIBackend::Vulkan ), RHI::getBackendTypeName( RHIBackend::DirectX12 ) };
    SW_EXPECT_TRUE_MSG( recorder._listEvent == listExpected, "nothing is rebound without a device" );
    SW_EXPECT_EQUAL( 1u, recovery.getFailedBackendChangeCount().get() );
}

/** @brief [EngineRendererTest] 장치는 섰지만 다시 묶지 못하면 `Failed` 다 — 요청한 장치든 되돌린 장치든 실패는 한 번만 센다 */
SW_TEST_CASE( EngineRendererTest, ReplaceDeviceFailsWhenRebindingFails )
{
    SW_EXPECT_LOG( "Engine.RecreateDeviceFailedRestoringPrevious" );
    DeviceRecovery        recovery;
    DeviceReplaceRecorder recorder;
    recorder._bRebindSucceeds = false;
    SW_EXPECT_TRUE( recovery.replaceDevice( RHIBackend::Vulkan, RHIBackend::DirectX12, false, recorder.makeSteps() ) == BackendChangeResult::Failed );
    SW_EXPECT_EQUAL( 1u, recovery.getFailedBackendChangeCount().get() );

    recorder._listFailingBackend = { RHIBackend::Vulkan };
    SW_EXPECT_TRUE( recovery.replaceDevice( RHIBackend::Vulkan, RHIBackend::DirectX12, false, recorder.makeSteps() ) == BackendChangeResult::Failed );
    SW_EXPECT_EQUAL( 2u, recovery.getFailedBackendChangeCount().get() );
}

/** @brief [EngineRendererTest] 잃은 장치의 다시 만들기는 같은 백엔드로 같은 차례를 밟고 따로 센다. 경계의 비우기는 두 횟수를 모두 0 으로 돌린다 */
SW_TEST_CASE( EngineRendererTest, RecreatingTheLostDeviceRunsTheSameSequence )
{
    DeviceRecovery        recovery;
    DeviceReplaceRecorder recorder;
    SW_EXPECT_TRUE( recovery.replaceDevice( RHIBackend::Vulkan, RHIBackend::Vulkan, true, recorder.makeSteps() ) == BackendChangeResult::Applied );
    const vector<string> listExpected{ DeviceReplaceRecorder::kRelease, RHI::getBackendTypeName( RHIBackend::Vulkan ), DeviceReplaceRecorder::kRebind };
    SW_EXPECT_TRUE( recorder._listEvent == listExpected );
    SW_EXPECT_EQUAL( 1u, recovery.getDeviceRecreateCount().get() );
    SW_EXPECT_EQUAL( 0u, recovery.getFailedBackendChangeCount().get() );
    recovery.resetCounters();
    SW_EXPECT_EQUAL( 0u, recovery.getDeviceRecreateCount().get() );
}

/** @brief [EngineRendererTest] 같은 화면 출력 요청은 장치를 다시 건드리지 않고, 장치를 새로 세운 뒤(`reset`)에는 같은 요청도 다시 적용한다 — 새 장치는 SDR 스왑체인으로 선다 */
SW_TEST_CASE( EngineRendererTest, DisplayOutputReappliesTheSameRequestOnANewDevice )
{
    test::FakeRHIDevice device;
    enableHDR10( device );
    RenderThread                  renderThread;
    EngineRenderer::DisplayOutput output;
    const DisplayOutputDesc       request = makeHDR10Request();
    SW_EXPECT_TRUE( output.apply( request, true, device, renderThread )._colorSpace == RHIColorSpace::HDR10ST2084 );
    SW_EXPECT_TRUE( device._colorSpace == RHIColorSpace::HDR10ST2084 );

    device._colorSpace = RHIColorSpace::SRGBNonLinear; // 새 장치의 스왑체인
    SW_EXPECT_TRUE( output.apply( request, true, device, renderThread )._colorSpace == RHIColorSpace::HDR10ST2084 );
    SW_EXPECT_TRUE_MSG( device._colorSpace == RHIColorSpace::SRGBNonLinear, "the same request must not touch the swap chain" );

    output.reset();
    SW_EXPECT_TRUE( output.apply( request, true, device, renderThread )._colorSpace == RHIColorSpace::HDR10ST2084 );
    SW_EXPECT_TRUE_MSG( device._colorSpace == RHIColorSpace::HDR10ST2084, "a new device must get the output again" );
}

/** @brief [EngineRendererTest] 렌더러가 서지 않은 동안은 SDR 로 내고(떨어진 것으로 치지 않는다), 받지 않는 모니터의 HDR 요청은 SDR 로 떨어졌다고 알린다 */
SW_TEST_CASE( EngineRendererTest, DisplayOutputFallsBackToSDR )
{
    test::FakeRHIDevice device;
    enableHDR10( device );
    RenderThread                  renderThread;
    EngineRenderer::DisplayOutput output;
    const DisplayOutputDesc       request = makeHDR10Request();
    SW_EXPECT_TRUE( output.apply( request, false, device, renderThread )._colorSpace == RHIColorSpace::SRGBNonLinear );
    SW_EXPECT_FALSE( output.isFallenBackToSDR() );
    SW_EXPECT_TRUE( output.apply( request, true, device, renderThread )._colorSpace == RHIColorSpace::HDR10ST2084 );

    test::FakeRHIDevice           sdrDevice;
    EngineRenderer::DisplayOutput sdrOutput;
    SW_EXPECT_TRUE( sdrOutput.apply( request, true, sdrDevice, renderThread )._colorSpace == RHIColorSpace::SRGBNonLinear );
    SW_EXPECT_TRUE( sdrOutput.isFallenBackToSDR() );
}

SW_TEST_FILE_END()
