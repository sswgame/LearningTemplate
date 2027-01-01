/**
 * @file TestRHIDevice.cpp
 * @brief GPU 없이 보는 `IRHIDevice` 계약 — 백엔드 표 조회, 종료 단계 순서, 미룬 핸들 해제, 네이티브 핸들 조회, 선택 능력, Vulkan 요구 판입니다.
 * @details 디바이스가 필요한 자리는 가짜 디바이스(`FakeRHIDevice.h`)로 대신한다. 실제 백엔드를 세우는 확인(업로드 · 읽기 · 그리기)은 시나리오가 한다.
 */
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/thread.h"
#include "Core/Delegate/Delegate.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Backend/AsyncLogBackend.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/TimePointFwd.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIPipelineCacheFile.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHICompiledGraphicsStages.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHIDeviceDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHISwapChainDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIRenderResource.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanPhysicalDeviceCapabilities.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanPhysicalDeviceRank.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIRequiredVersion.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestRunner.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Core/Log/Backend/AsyncLogBackendTestAccess.h"
#include "Unit/Core/Log/FormattedLogCapture.h"
#include "Unit/Core/Log/ScopedGlobalLogBackend.h"
#include "Unit/Engine/Base/Subsystem/HeldWorkers.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/RHI/IRHIDeviceTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <iterator>
#include <type_traits>

SW_TEST_FILE_BEGIN( TestRHIDevice )

using namespace sw;

namespace
{
    /** @struct VulkanPhysicalDeviceCapabilitiesTestAccess @brief `VulkanPhysicalDeviceCapabilities` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VulkanPhysicalDeviceCapabilitiesTestAccess
    {
        static constexpr const utf8* kIsConstantBufferAlignmentAccepted = "isConstantBufferAlignmentAccepted";

        static bool isConstantBufferAlignmentAccepted( const VulkanPhysicalDeviceCapabilities& self ) { return test::ReflectedMethod<bool()>::call( self, kIsConstantBufferAlignmentAccepted ); }
    };

    /** @struct RHIPipelineCacheFileTestAccess @brief `RHIPipelineCacheFile` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RHIPipelineCacheFileTestAccess
    {
        static constexpr const utf8* kIsPeriodicSaveDue = "isPeriodicSaveDue";

        static constexpr bool isPeriodicSaveDue( MonotonicNanoseconds now, MonotonicNanoseconds lastSave, Duration interval, uint64 cacheBytes, uint64 lastSavedBytes ) { return test::ReflectedMethod<bool( MonotonicNanoseconds, MonotonicNanoseconds, Duration, uint64, uint64 )>::callStatic<RHIPipelineCacheFile>( kIsPeriodicSaveDue, now, lastSave, interval, cacheBytes, lastSavedBytes ); }
    };

    /** @brief `releaseRHI` 를 받으면 디바이스의 종료 단계 목록에 적는 테스트 자원입니다. */
    class ShutdownStepRecordingResource final : public RHIRenderResource
    {
    public:
        explicit ShutdownStepRecordingResource( test::FakeRHIDevice* pDevice )
            : _pDevice{ pDevice }
        {
        }

        void releaseRHI( IRHIDevice* pDevice ) override
        {
            if ( pDevice == _pDevice )
                _pDevice->_listShutdownStep.push_back( "releaseRHI" );
        }
        void clearRHI( IRHIDevice* ) override {}

    private:
        test::FakeRHIDevice* _pDevice;
    };

    /** @brief 여유 커맨드 리스트를 수로만 드는 장치입니다. 만든 스레드와, 네이티브 장치를 부술 때 남아 있던 수를 적는다. */
    class SpareListRHIDevice final : public test::FakeRHIDevice
    {
    public:
        atomic<uint32> _spareCount{ 0 };           ///< 풀에 든 여유 리스트 수
        atomic<uint32> _createCallCount{ 0 };      ///< `createSpareCommandListsInternal` 이 불린 횟수
        mutable uint32 _recordedListCount{ 0 };    ///< 장치가 받은 동시 기록 리스트 수
        uint32         _spareCountAtShutdown{ 0 }; ///< 종료 4 단계가 본 여유 리스트 수

        void shutdownInternal() override
        {
            _spareCountAtShutdown = _spareCount.load();
            test::FakeRHIDevice::shutdownInternal();
        }

    protected:
        uint32 countMissingSpareCommandListsInternal( uint32 recordedListCount ) const override
        {
            _recordedListCount = recordedListCount;
            const uint32 spare = _spareCount.load();
            return spare < recordedListCount ? recordedListCount - spare : 0u;
        }
        void createSpareCommandListsInternal( uint32 listCount ) override
        {
            _createCallCount.fetch_add( 1 );
            _spareCount.fetch_add( listCount );
        }
    };

    /** @brief 가짜 장치의 백엔드에 닿은 해제 수입니다(텍스처 뷰 · 텍스처 파괴 · 버퍼 파괴). 미룬 핸들은 내려가기 전까지 들지 않는다 — 장치 안의 줄을 읽지 않고 이 바깥 동작으로 본다. */
    size_t countNativeReleases( const test::FakeRHIDevice& device )
    {
        return device._listReleaseStep.size() + device._listDestroyedBuffer.size();
    }

    /** @brief 하한을 딱 넘는 가짜 물리 장치 값입니다(데스크톱 GPU 처럼 ARM 드라이버가 아니고 지연 할당 메모리가 없다). */
    VulkanPhysicalDeviceCapabilities makeFloorCapabilities()
    {
        using Capabilities = VulkanPhysicalDeviceCapabilities;
        Capabilities capabilities;
        capabilities._maxComputeWorkGroupInvocations             = RHICapabilities::kMinComputeWorkGroupInvocations;
        capabilities._maxComputeWorkGroupSizeX                   = RHICapabilities::kMinComputeWorkGroupInvocations;
        capabilities._maxPerStageDescriptorStorageBuffers        = Capabilities::kMinPerStageStorageBuffers;
        capabilities._maxSetUniformBuffersDynamic                = Capabilities::kMinSetUniformBuffersDynamic;
        capabilities._maxSetUpdateAfterBindUniformBuffersDynamic = Capabilities::kMinSetUniformBuffersDynamic;
        capabilities._minUniformBufferOffsetAlignment            = constant::render::kConstantBufferAlignment; // 명세 상한 256
        capabilities._maxPushConstantsSize                       = Capabilities::kPushConstantBytes;
        capabilities._maxColorAttachments                        = kMaxColorAttachments;
        capabilities._maxPerStageUpdateAfterBindSampledImages    = shaderslot::bindless::kVkTextureCount;
        capabilities._maxSetUpdateAfterBindSampledImages         = shaderslot::bindless::kVkTextureCount;
        capabilities._maxPerStageUpdateAfterBindStorageImages    = shaderslot::bindless::kVkStorageImageCount;
        capabilities._maxSetUpdateAfterBindStorageImages         = shaderslot::bindless::kVkStorageImageCount;
        capabilities._limits                                     = RHIDeviceLimits{}; // 기본값이 하한이다
        capabilities._subgroupSupportedStages                    = Capabilities::kShaderStageCompute;
        capabilities._subgroupSupportedOperations                = Capabilities::kSubgroupBasic | Capabilities::kSubgroupBallot;
        capabilities._driverID                                   = 1; // VK_DRIVER_ID_AMD_PROPRIETARY
        capabilities._bMultiDrawIndirect                         = SW_TRUE;
        return capabilities;
    }
} // namespace

/**
 * @brief [RHIRenderResourceTest] 장치가 리소스에 통보하는 동안 다른 스레드가 그 리소스를 파괴하면 단언한다
 * @details 통보는 잠금 밖이라(통보가 다른 리소스를 파괴할 수 있다) 다른 스레드의 파괴를 막지 못한다 — 예전엔 아무도 알리지 않아 해제 후 사용으로 끝났다.
 *          통보받는 쪽은 `this` 를 다시 읽지 않는다(파괴된 뒤라). 래치는 바깥 원자값이다.
 */
SW_TEST_CASE( RHIRenderResourceTest, DestroyWhileNotifiedFromAnotherThreadAsserts )
{
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );

    struct NotifyLatch
    {
        atomic<uint32> _stage{ 0 }; ///< 0 통보 전, 1 통보 안, 2 파괴 끝
    };
    class LatchedResource final : public RHIRenderResource
    {
    public:
        explicit LatchedResource( NotifyLatch* pLatch )
            : _pLatch{ pLatch }
        {
        }
        void releaseRHI( IRHIDevice* ) override
        {
            NotifyLatch* const pLatch = _pLatch; // 아래 기다림 동안 이 객체가 파괴된다 — 래치 주소만 쥔다
            pLatch->_stage.store( 1 );
            while ( pLatch->_stage.load() != 2 )
            {
                ThreadUtil::yield();
            }
        }
        void clearRHI( IRHIDevice* ) override {}

    private:
        NotifyLatch* _pLatch;
    };

    NotifyLatch               latch;
    LatchedResource* const    pResource = make_unique<LatchedResource>( &latch ).release(); // 다른 스레드가 Memory::destroy 로 지운다
    test::ScopedAssertCapture assertCapture;
    thread                    destroyThread( ThreadTestAccess::getKey(), "TestWorker", [&latch, pResource]()
    {
        while ( latch._stage.load() != 1 )
        {
            ThreadUtil::yield();
        }
        Memory::destroy( pResource );
        latch._stage.store( 2 );
    } );
    test::FakeRHIDevice       device;
    RHIRenderResource::releaseAllForDevice( &device );
    destroyThread.join();
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
}

/**
 * @brief [RHIRenderResourceTest] 준비(`prepareRHI`)는 레지스트리 잠금 밖에서 돈다. 준비 안에서 다른 리소스를 만들고 놓아도 멈추지 않는다
 * @details 병렬 실행의 합류 대기는 남의 태스크(리소스를 만들거나 놓는 로드 완료)를 이 스레드에서 대신 돈다. 잠금을 쥔 채 준비를 돌리면 그 태스크가 같은 잠금을 잡아
 *          교착한다. 여기서는 준비가 직접 리소스를 만들고 놓아 같은 경로를 흉내 낸다.
 */
SW_TEST_CASE( RHIRenderResourceTest, PrepareRunsOutsideTheRegistryLock )
{
    class NestedResource final : public RHIRenderResource
    {
    public:
        void releaseRHI( IRHIDevice* ) override {}
        void clearRHI( IRHIDevice* ) override {}
    };
    class OuterResource final : public RHIRenderResource
    {
    public:
        explicit OuterResource( uint32* pPrepareCount )
            : _pPrepareCount{ pPrepareCount }
        {
        }
        void releaseRHI( IRHIDevice* ) override {}
        void clearRHI( IRHIDevice* ) override {}
        void prepareRHI() override
        {
            NestedResource nested; // 생성 · 소멸이 레지스트리 잠금을 잡는다
            ++*_pPrepareCount;
        }

    private:
        uint32* _pPrepareCount;
    };

    uint32              prepareCount = 0;
    OuterResource       resource{ &prepareCount };
    test::FakeRHIDevice device;
    (void)RHIRenderResource::initAllForDevice( &device ); // 이 테스트는 준비 횟수만 본다
    SW_EXPECT_EQUAL( 1u, prepareCount );
}

/**
 * @brief [RHIRenderResourceTest] 새 디바이스에 다시 못 만든 리소스는 `initAllForDevice` 의 실패 수로 돌아온다(백엔드 교체가 그 수로 멈춘다)
 * @details 레지스트리는 전역이라 다른 리소스가 있을 수 있어 실패 리소스가 없을 때의 수와 견준다. 변이: `initRHI` 결과를 버리면 두 수가 같아 진다.
 */
SW_TEST_CASE( RHIRenderResourceTest, InitFailureIsCountedForTheCaller )
{
    class FailingResource final : public RHIRenderResource
    {
    public:
        void               releaseRHI( IRHIDevice* ) override {}
        void               clearRHI( IRHIDevice* ) override {}
        [[nodiscard]] bool initRHI( IRHIDevice* ) override { return false; }
    };

    test::FakeRHIDevice device;
    const uint32        baseline = RHIRenderResource::initAllForDevice( &device );
    FailingResource     failing;
    SW_EXPECT_EQUAL( baseline + 1u, RHIRenderResource::initAllForDevice( &device ) );
}

/**
 * @brief [RHIDeviceTest] 백엔드가 버퍼를 새 크기로 못 바꾸면 기록한 백버퍼 크기도 옛 값으로 남는다(렌더러가 버퍼와 다른 크기로 그리지 않는다)
 * @details 변이: `resizeInternal` 결과를 버리고 새 크기를 남기면 둘째 단언이 진다.
 */
SW_TEST_CASE( RHIDeviceTest, FailedResizeKeepsThePreviousExtent )
{
    test::FakeRHIDevice device;
    device.resize( RHILogicalExtent{ 64, 32 } );
    SW_REQUIRE_EQUAL( 64u, device.getBackBufferExtent()._width );
    device._bResizeSucceeds = SW_FALSE;
    device.resize( RHILogicalExtent{ 128, 96 } );
    SW_EXPECT_EQUAL( 64u, device.getBackBufferExtent()._width );
    SW_EXPECT_EQUAL( 32u, device.getBackBufferExtent()._height );
}

/**
 * @brief [RHIDeviceTest] 백엔드 이름 · 정적 능력 조회는 모두 기술자 표 한 줄을 읽고, 표에 없는 값은 "Unknown" 이고 만들 수 없다
 */
SW_TEST_CASE( RHIDeviceTest, BackendTypeNameQuery )
{
    SW_EXPECT_EQUAL( string( "DirectX11" ), string( RHI::getBackendTypeName( RHIBackend::DirectX11 ) ) );
    SW_EXPECT_EQUAL( string( "DirectX12" ), string( RHI::getBackendTypeName( RHIBackend::DirectX12 ) ) );
    SW_EXPECT_EQUAL( string( "Vulkan" ), string( RHI::getBackendTypeName( RHIBackend::Vulkan ) ) );
    SW_EXPECT_EQUAL( string( "OpenGL" ), string( RHI::getBackendTypeName( RHIBackend::OpenGL ) ) );

    for ( const RHIBackendInfo& info : RHIBackendInfoTable::kArrInfo )
    {
        SW_EXPECT_EQUAL( string( info._pName ), string( RHI::getBackendTypeName( info._backend ) ) );
        SW_EXPECT_TRUE( RHIAvailability::getStaticCapabilities( info._backend )._bGPUCulling == info._capabilities._bGPUCulling );
    }
    const RHIBackend outOfRange = static_cast<RHIBackend>( SW_COUNT_OF( RHIBackendInfoTable::kArrInfo ) );
    SW_EXPECT_EQUAL( string( "Unknown" ), string( RHI::getBackendTypeName( outOfRange ) ) );
    SW_EXPECT_FALSE( RHIAvailability::isAvailable( outOfRange ) );
}

/**
 * @brief [RHIDeviceTest] 능력 기본값은 아무것도 허용하지 않고, 백엔드 표가 컴퓨트 · 셰이더 기능 · 렌더 스레드를 직접 켠다(WebGPU 만 렌더 스레드가 없고, 창 스왑체인을 다른 스레드에서 짓는 것은 DX12 · Vulkan 뿐이다)
 * @details 표를 안 채운 새 백엔드가 능력을 "있다" 로 읽지 않게 한다. 변이: 기본을 참으로 되돌리면 첫 단언이, 표에서 켜기를 빼면 반복 안 단언이 진다.
 */
SW_TEST_CASE( RHIDeviceTest, DefaultCapabilitiesGrantNothing )
{
    const RHICapabilities none{};
    SW_EXPECT_TRUE( none._bCompute == SW_FALSE && none._bDedicatedRenderThread == SW_FALSE && none._deviceFeatures == 0 );
    for ( const RHIBackendInfo& info : RHIBackendInfoTable::kArrInfo )
    {
        SW_EXPECT_TRUE_MSG( info._capabilities._bCompute != SW_FALSE, info._pName );
        SW_EXPECT_TRUE_MSG( info._capabilities._deviceFeatures == ~RHIDeviceFeatureMask{ 0 }, info._pName );
        SW_EXPECT_TRUE_MSG( ( info._capabilities._bDedicatedRenderThread != SW_FALSE ) == ( info._backend != RHIBackend::WebGPU ), info._pName );
        const bool bBuildsSwapChainOnWorker = info._backend == RHIBackend::DirectX12 || info._backend == RHIBackend::Vulkan;
        SW_EXPECT_TRUE_MSG( ( info._capabilities._bThreadSafeSwapChainCreation != SW_FALSE ) == bBuildsSwapChainOnWorker, info._pName );
    }
}

/**
 * @brief [RHIDeviceTest] bindless 는 네 백엔드가 모두 광고하고, 네이티브 bindless 는 DX12 · Vulkan 만 광고한다
 */
SW_TEST_CASE( RHIDeviceTest, CapabilityMatrixNativeVsEmulated )
{
    const RHICapabilities dx12 = RHIAvailability::getStaticCapabilities( RHIBackend::DirectX12 );
    SW_EXPECT_TRUE( dx12._bBindless != SW_FALSE );
    SW_EXPECT_TRUE( dx12._bNativeBindless != SW_FALSE );

    const RHICapabilities dx11 = RHIAvailability::getStaticCapabilities( RHIBackend::DirectX11 );
    SW_EXPECT_TRUE( dx11._bBindless != SW_FALSE );
    SW_EXPECT_TRUE( dx11._bNativeBindless == SW_FALSE );

    const RHICapabilities gl = RHIAvailability::getStaticCapabilities( RHIBackend::OpenGL );
    SW_EXPECT_TRUE( gl._bBindless != SW_FALSE );
    SW_EXPECT_TRUE( gl._bNativeBindless == SW_FALSE );

    const RHICapabilities vk = RHIAvailability::getStaticCapabilities( RHIBackend::Vulkan );
    SW_EXPECT_TRUE( vk._bBindless != SW_FALSE );
    SW_EXPECT_TRUE( vk._bNativeBindless != SW_FALSE );
}

/**
 * @brief [RHIDeviceTest] 타임스탬프 · 컨텍스트 스레드 바인딩을 덮지 않은 디바이스는 기본값으로 답한다 — 슬롯 0 · 읽기 실패 · 배타 스레드 없음 · 붙이기 성공
 * @details 실제 백엔드의 답은 백엔드를 세우는 시나리오가 본다.
 */
SW_TEST_CASE( RHIDeviceTest, DeviceWithoutOptionalCapabilitiesAnswersDefaults )
{
    test::FakeRHIDevice device;
    IRHIDevice&         base = device;
    int64               gpuNanos{ 1 };
    SW_EXPECT_TRUE_MSG( base.readGPUClockNanos( gpuNanos ) == false && gpuNanos == 0, "a device without timestamps cannot read the GPU clock" );
    SW_EXPECT_TRUE_MSG( base.isComputeQueueTimestampComparable() == false, "a device without timestamps has no comparable compute queue clock" );
    SW_EXPECT_TRUE_MSG( base.needsExclusiveContextThread() == false, "a device without a thread-bound context needs no exclusive context thread" );
    SW_EXPECT_TRUE_MSG( base.bindGraphicsContext(), "binding is a no-op that succeeds on a device without a thread-bound context" );
    device.setTimestampEnabled( true );
    SW_EXPECT_EQUAL( 0u, device.getTimestampSlotCount() );
}

/**
 * @brief [RHIDeviceShutdownTest] `IRHIDevice::shutdown` 이 종료 단계를 정한 순서로 한 번씩 부른다
 * @details 자원 통보(디바이스가 살아 있을 때) → GPU 대기 · 해제 큐 비우기 → 프레임 스트림 · 커맨드 리스트 떼기 → 백엔드 자원 · 디바이스.
 *          백엔드는 이 순서를 다시 적지 않고 훅만 채운다 — 순서가 바뀌면 해제 큐에 넘긴 자원이 GPU 대기 없이 사라지거나,
 *          리스트가 내려간 디바이스에 반납하려 든다.
 */
SW_TEST_CASE( RHIDeviceShutdownTest, StepsRunInContractOrder )
{
    test::FakeRHIDevice           device;
    ShutdownStepRecordingResource resource( &device );

    device.shutdown();

    const utf8* const arrExpected[] = { "releaseRHI", "waitIdleInternal", "detachCommandRecordingInternal", "shutdownInternal" };
    SW_REQUIRE_EQUAL( SW_COUNT_OF( arrExpected ), device._listShutdownStep.size() );
    for ( size_t index = 0; index < SW_COUNT_OF( arrExpected ); ++index )
    {
        SW_EXPECT_EQUAL( string( arrExpected[index] ), string( device._listShutdownStep[index] ) );
    }
}

/**
 * @brief [RHIDeviceShutdownTest] 종료는 단계가 끝날 때마다 한 줄을 남긴다 — 도중에 강제로 끝난 프로세스의 마지막 줄이 멈춘 자리를 말한다
 * @details GPU 대기와 해제 큐 비우기는 따로 남고, 다른 이유의 대기와 끝난 장치의 두 번째 종료(백엔드 소멸자)는 남기지 않는다.
 *          변이: 두 단계를 한 줄로 합치거나 `_bShutDown` 검사를 빼면 줄 수가 달라 진다.
 */
SW_TEST_CASE( RHIDeviceShutdownTest, EachPhaseIsLoggedWhenItEnds )
{
    AsyncLogBackend                       logger;
    unique_ptr<test::FormattedLogCapture> output   = make_unique<test::FormattedLogCapture>();
    test::FormattedLogCapture* const      pCapture = output.get();
    SW_REQUIRE_TRUE( AsyncLogBackendTestAccess::addOutput( logger, std::move( output ) ) );
    logger.initialize();
    {
        const test::ScopedGlobalLogBackend globalBackendSwap{ logger };
        test::FakeRHIDevice                device;
        device.waitIdle( RHIWaitIdleReason::Tool );
        device.waitIdle( RHIWaitIdleReason::Shutdown );
        device.shutdown();
        device.shutdown();
    }
    logger.shutdown();

    vector<string> listPhaseLine;
    for ( const string& line : pCapture->_listFormatted )
    {
        if ( StringUtil::contains( line, "Shutdown.PhaseEnded" ) )
            listPhaseLine.push_back( line );
    }
    const utf8* const arrExpected[] = { "renderThread", "gpuIdle", "releases", "resourceOwners", "gpuIdle", "releases", "commandRecording", "nativeDevice" };
    SW_REQUIRE_EQUAL( SW_COUNT_OF( arrExpected ), listPhaseLine.size() );
    for ( size_t index = 0; index < SW_COUNT_OF( arrExpected ); ++index )
    {
        SW_EXPECT_TRUE_MSG( StringUtil::contains( listPhaseLine[index], arrExpected[index] ), listPhaseLine[index].c_str() );
    }
}

/**
 * @brief [RHIDeviceShutdownTest] 종료 4 단계가 넣은 해제가 남으면 단언한다 — 그 해제는 네이티브 디바이스가 사라진 뒤에 불린다
 * @details 2 단계(GPU 대기)는 장치가 큐를 비운다. 그 뒤에 넣은 것은 해제 큐의 소멸자가 죽은 디바이스로 부른다.
 *          `SW_LOG_ASSERT` 는 모든 구성에서 오류 로그를 남기고, 멈추는 단언(수)은 Debug 에만 있다.
 */
SW_TEST_CASE( RHIDeviceShutdownTest, PendingReleasesAfterShutdownAssert )
{
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    test::FakeRHIDevice device;
    device._releaseCountInShutdown = 2;
    {
        test::ScopedAssertCapture assertCapture;
        device.shutdown();
        if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 1u, assertCapture.getCount() ); // 4 단계 뒤
    }

    // 비운 채로 끝나면 단언이 없다.
    device.completeGPUFrames();
    device._releaseCountInShutdown = 0;
    {
        test::ScopedAssertCapture assertCapture;
        device.shutdown();
        SW_EXPECT_EQUAL( 0u, assertCapture.getCount() );
    }
}

/**
 * @brief [RHIDeviceShutdownTest] 끝난 종료 뒤에 넣은 해제는 다음 종료(백엔드 소멸자)가 먼저 단언한다 — 그 해제를 부를 네이티브 디바이스가 없다
 */
SW_TEST_CASE( RHIDeviceShutdownTest, ReleasesQueuedAfterShutdownAssert )
{
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    test::FakeRHIDevice device;
    device.shutdown();
    device.enqueueGPURelease( SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, []() {} ) ); // 종료 뒤에 누군가 해제를 넣었다
    {
        test::ScopedAssertCapture assertCapture;
        device.shutdown();
        if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 1u, assertCapture.getCount() ); // 종료 뒤에 쌓인 것(GPU 대기가 비운다)
        else
            SW_EXPECT_EQUAL( 0u, assertCapture.getCount() );
    }
}

/**
 * @brief [RHIDeferredHandleTest] 렌더 스레드가 프레임을 들고 있는 동안 다른 스레드가 내리는 핸들은 미뤄지고, 프레임이 끝난 뒤 · `waitIdle` 이 내린다
 * @details 게임 스레드가 GPU 머티리얼(인스턴스)의 마지막 소유를 놓는 순간 렌더 스레드가 병렬 기록 중이면 bindless 표를 바꾸면 안 된다 — 핫 리로드로 뷰를
 *          걷은 게임들이 Debug 단언으로 죽었다. 렌더 스레드 자신 · 쉬는 렌더 스레드에서는 바로 내린다.
 */
SW_TEST_CASE( RHIDeferredHandleTest, ReleasesWaitForTheRenderThreadFrame )
{
    test::FakeRHIDevice device;

    // 렌더 스레드가 든 프레임이 없으면 바로 내린다.
    device.releaseBindlessIndex( RHITextureSRVIndex{ 7 } );
    SW_EXPECT_EQUAL( size_t( 1 ), countNativeReleases( device ) );

    // 프레임을 넘긴 뒤 다른 스레드(렌더 스레드가 아니다)가 내리면 미룬다 — 백엔드에 닿은 해제가 늘지 않는다.
    device.notifyRenderFrameQueued();
    device.releaseBindlessIndex( RHITextureSRVIndex{ 8 } );
    device.releaseHandle( device.makeBuffer() ); // 장치가 낸 산 핸들이어야 한다(아니면 두 번 해제로 단언한다)
    device.releaseHandle( RHIBufferHandle{} );   // 빈 핸들은 무시
    SW_EXPECT_EQUAL( size_t( 1 ), countNativeReleases( device ) );

    // 프레임이 끝나도 렌더 스레드가 비우기 전까지는 남는다 — 비우면 미룬 둘이 내려간다.
    device.notifyRenderFrameRetired();
    SW_EXPECT_EQUAL( size_t( 1 ), countNativeReleases( device ) );
    IRHIDeviceTestAccess::flushDeferredHandleReleases( device );
    SW_EXPECT_EQUAL( size_t( 3 ), countNativeReleases( device ) );

    // 남는 프레임 통보는 셈을 음수로 만들지 않는다 — 그 뒤 해제는 바로 내려간다.
    device.notifyRenderFrameRetired();
    device.releaseHandle( RHITextureHandle{ 10 } );
    SW_EXPECT_EQUAL( size_t( 4 ), countNativeReleases( device ) );

    // waitIdle 은 렌더 스레드를 비운 뒤 미룬 것을 내린다.
    device.notifyRenderFrameQueued();
    device.releaseBindlessIndex( RHITextureSRVIndex{ 11 } );
    SW_EXPECT_EQUAL( size_t( 4 ), countNativeReleases( device ) );
    device.waitIdle( RHIWaitIdleReason::Tool );
    SW_EXPECT_EQUAL( size_t( 5 ), countNativeReleases( device ) );
    device.notifyRenderFrameRetired(); // 위에서 넘긴 프레임을 끝낸다
}

/**
 * @brief [RHIDeferredHandleTest] 렌더 스레드 비우기(`flushRenderThread`)는 GPU 를 기다리지도, 미룬 핸들을 내리지도 않는다 — 옛 자원은 패킷 · GPU 뒤로 계속 미뤄진다
 * @details 씬 활성화 · 에셋 핫 리로드 · 캡처가 쓰는 길이다. 비우기가 핸들을 내리면 게임 스레드가 짓고 있는 패킷의 옛 인덱스가 다른 텍스처로 다시 쓰인다.
 */
SW_TEST_CASE( RHIDeferredHandleTest, DrainRenderThreadWaitsForGPUIdle )
{
    test::FakeRHIDevice device;
    device.notifyRenderFrameQueued();
    device.releaseBindlessIndex( RHITextureSRVIndex{ 13 } );

    device.flushRenderThread();
    SW_EXPECT_EQUAL( size_t( 0 ), countNativeReleases( device ) ); // 미룬 채다
    SW_EXPECT_EQUAL( uint64( 0 ), IRHIDeviceTestAccess::getGPUIdleWaitCount( device ) );
    SW_EXPECT_TRUE( device._listShutdownStep.empty() ); // `waitIdleInternal` 이 불리지 않았다

    device.waitIdle( RHIWaitIdleReason::Tool );
    SW_EXPECT_EQUAL( uint64( 1 ), IRHIDeviceTestAccess::getGPUIdleWaitCount( device ) );
    SW_EXPECT_EQUAL( size_t( 1 ), countNativeReleases( device ) );
    device.notifyRenderFrameRetired();
}

/**
 * @brief [RHIDeferredHandleTest] 렌더 스레드가 프레임 사이에서 부른 `waitIdle`(창 스왑체인 크기 변경 · 파괴)은 링에 남은 패킷이 읽을 핸들을 내리지 않는다 — 그 프레임의 끝이 내린다
 * @details 변이: 부른 스레드를 보지 않고 모두 내리면 첫 단언이 진다. 렌더 스레드가 그 패킷을 그리며 죽은 슬롯을 읽는다.
 */
SW_TEST_CASE( RHIDeferredHandleTest, WaitIdleOnTheRenderThreadKeepsHandlesOfQueuedPackets )
{
    test::FakeRHIDevice device;
    device.setRenderThreadFlush( []( void* ) {}, nullptr, ThreadUtil::getCurrentThreadID() ); // 이 스레드가 렌더 스레드다
    {
        thread gameThread{ ThreadTestAccess::getKey(), "TestWorker", [&device]
        { device.releaseBindlessIndex( RHITextureSRVIndex{ 15 } ); } };
        gameThread.join();
    }
    device.notifyRenderFrameQueued(); // 그 번호를 읽는 패킷이 링에 있다
    device.waitIdle( RHIWaitIdleReason::WindowSwapChain );
    SW_EXPECT_EQUAL( size_t( 0 ), countNativeReleases( device ) );
    SW_EXPECT_EQUAL( uint64( 1 ), IRHIDeviceTestAccess::getGPUIdleWaitCount( device ) ); // GPU 는 기다린다
    device.notifyRenderFrameRetired();
    SW_EXPECT_EQUAL( size_t( 1 ), countNativeReleases( device ) );
    device.setRenderThreadFlush( nullptr, nullptr, thread::id{} );
}

/**
 * @brief [RHIDeferredHandleTest] 창 스왑체인 만들기는 GPU 를 기다리지 않는다 — 놓는 버퍼가 없어 렌더 스레드만 비운다
 * @details 에디터가 패널을 새 창으로 띄운 프레임이 GPU 의 앞 프레임까지 기다려 멈췄다. 가짜 장치는 창이 없어 만들기에 실패하지만 대기는 그 앞에서 정해진다.
 */
SW_TEST_CASE( RHIDeferredHandleTest, CreatingWindowSwapChainDoesNotWaitForGPU )
{
    test::FakeRHIDevice device;
    device.notifyRenderFrameQueued();
    device.releaseBindlessIndex( RHITextureSRVIndex{ 13 } );

    SW_EXPECT_LOG( "RHI.SwapChainCreateFailed" );
    SW_EXPECT_TRUE( device.createSwapChain( RHISwapChainDesc{} ) == nullptr );
    SW_EXPECT_EQUAL( uint64( 0 ), IRHIDeviceTestAccess::getGPUIdleWaitCount( device ) );
    SW_EXPECT_EQUAL( size_t( 0 ), countNativeReleases( device ) ); // 미룬 핸들도 그대로 미룬 채다
    device.notifyRenderFrameRetired();
}

/**
 * @brief [RHIDeferredHandleTest] 스왑체인 짓기 · 넘겨받기는 렌더 스레드를 비우지 않는다 — 에디터가 다른 스레드에서 짓는 동안 두 스레드가 계속 돈다. 바로 만드는 길은 비운다
 */
SW_TEST_CASE( RHIDeferredHandleTest, BuildingAndAttachingASwapChainDoesNotDrainTheRenderThread )
{
    test::FakeRHIDevice device;
    device._bThreadSafeSwapChainCreation = SW_TRUE;
    device._bSwapChainCreatable          = SW_TRUE;
    uint32 flushCount{ 0 };
    device.setRenderThreadFlush( []( void* pCount )
    { ++*static_cast<uint32*>( pCount ); }, &flushCount, thread::id{} );

    RHISwapChainDesc desc{};
    desc._extent                     = RHILogicalExtent{ 320, 200 };
    unique_ptr<IRHISwapChain> pBuilt = device.buildSwapChain( device.makeWindowSwapChainDesc( desc ) );
    SW_EXPECT_TRUE( device._listOwnedSwapChain.empty() ); // 넘기기 전에는 장치의 목록에 없다
    IRHISwapChain* const pAttached = device.attachSwapChain( std::move( pBuilt ) );
    SW_REQUIRE_NOT_NULL( pAttached );
    SW_EXPECT_TRUE( pAttached->getLogicalExtent() == desc._extent );
    SW_EXPECT_EQUAL( 0u, flushCount );
    SW_EXPECT_TRUE( device.attachSwapChain( nullptr ) == nullptr ); // 짓지 못한 것은 넘겨받지 않는다
    SW_EXPECT_EQUAL( size_t( 1 ), device._listOwnedSwapChain.size() );

    IRHISwapChain* const pCreated = device.createSwapChain( desc );
    SW_EXPECT_TRUE( pCreated != nullptr );
    SW_EXPECT_EQUAL( 1u, flushCount );
    device.destroySwapChain( pCreated );
    device.destroySwapChain( pAttached );
    SW_EXPECT_TRUE( device._listOwnedSwapChain.empty() );
    device.setRenderThreadFlush( nullptr, nullptr, thread::id{} );
}

/**
 * @brief [RHIDeferredHandleTest] 다른 창은 메인 창의 UI 포맷 · VSync 를 따르고 늘 SDR 이다 — 짓는 스레드가 장치 상태를 읽지 않게 서술에 담는다
 */
SW_TEST_CASE( RHIDeferredHandleTest, WindowSwapChainDescriptionFollowsTheMainWindow )
{
    test::FakeRHIDevice device;
    device._sdrBackBufferFormatForTest = RHIFormat::B8G8R8A8_UNORM;
    device.setVSync( true );
    RHISwapChainDesc desc{};
    desc._colorSpace              = RHIColorSpace::HDR10ST2084;
    const RHISwapChainDesc window = device.makeWindowSwapChainDesc( desc );
    SW_EXPECT_TRUE( window._sdrFormat == RHIFormat::B8G8R8A8_UNORM );
    SW_EXPECT_TRUE( window._colorSpace == RHIColorSpace::SRGBNonLinear );
    SW_EXPECT_TRUE( window._bVSync );
}

/**
 * @brief [RHIDeferredHandleTest] 해제는 그때 든 프레임이 아니라 다음에 넘길 프레임이 끝나야 내린다 — 렌더 스레드가 쉬고 있어도 미룬다
 * @details 게임 스레드가 지었지만 아직 넘기지 않은 패킷도 옛 인덱스를 값으로 들고 있다(배치의 머티리얼 텍스처 SRV). 로드 중 텍스처를 진짜로 바꾼 머티리얼이
 *          그 텍스처를 놓자 바로 내려, 다음 패킷의 그림자 · 불투명 패스가 죽은 슬롯을 읽었다.
 */
SW_TEST_CASE( RHIDeferredHandleTest, ReleasesWaitForThePacketBeingBuilt )
{
    test::FakeRHIDevice device;

    // 프레임 A 가 든 동안 해제한다 — 게임 스레드는 다음 패킷 B 를 짓는 중이다. A 가 끝나도 B 가 남았다.
    device.notifyRenderFrameQueued();
    device.releaseBindlessIndex( RHITextureSRVIndex{ 12 } );
    device.notifyRenderFrameRetired();
    SW_EXPECT_EQUAL( size_t( 0 ), countNativeReleases( device ) );
    device.notifyRenderFrameQueued();
    device.notifyRenderFrameRetired();
    SW_EXPECT_EQUAL( size_t( 1 ), countNativeReleases( device ) );

    // 렌더 스레드가 떠 있으면 든 프레임이 없어도 미룬다(짓는 중인 패킷이 있다). 다음 프레임이 끝나면 내린다.
    device.setRenderThreadFlush( []( void* ) {}, nullptr, thread::id{} );
    device.releaseHandle( RHITextureHandle{ 13 } );
    SW_EXPECT_EQUAL( size_t( 1 ), countNativeReleases( device ) );
    device.notifyRenderFrameQueued();
    device.notifyRenderFrameRetired();
    SW_EXPECT_EQUAL( size_t( 2 ), countNativeReleases( device ) );

    // 렌더 스레드를 풀면 남은 것을 모두 내린다.
    device.releaseHandle( RHITextureHandle{ 14 } );
    device.setRenderThreadFlush( nullptr, nullptr, thread::id{} );
    SW_EXPECT_EQUAL( size_t( 3 ), countNativeReleases( device ) );
}

/**
 * @brief [RHINativeHandlesTest] `IRHIDevice::queryNativeHandles` 가 다른 판의 `RHINativeHandles` 를 거절하고, 맞는 판에는 백엔드 훅이 채운 값을 준다
 * @details 에디터(EditorModule)는 RHI 백엔드의 구체 클래스를 모르고 이 POD 하나로 네이티브 핸들을 받는다. 따로 지은 모듈이 다른 판의 구조체를
 *          보내면 Engine 이 한 칸도 쓰지 않고 거절해야 한다 — 쓰면 다른 레이아웃 위에 핸들을 적어 조용히 깨진다. 판 번호와 크기를 각각 어긋나게 한다.
 */
SW_TEST_CASE( RHINativeHandlesTest, QueryRejectsAnotherLayoutAndFillsTheMatchingOne )
{
    test::FakeRHIDevice device;
    int32               nativeDeviceStandIn{ 0 };
    device._pNativeDevice = &nativeDeviceStandIn;

    SW_EXPECT_LOG( "RHI.NativeHandlesLayoutMismatch" );
    SW_EXPECT_LOG( "RHI.NativeQueryWrongBackend" );

    RHINativeHandles handles{};
    SW_EXPECT_TRUE( device.queryNativeHandles( RHIBackend::DirectX12, handles ) );
    SW_EXPECT_TRUE( handles._pDevice == &nativeDeviceStandIn );
    SW_EXPECT_TRUE( handles._backend == device.getBackendType() );
    SW_EXPECT_EQUAL( 1u, device._nativeHandleQueryCount );

    RHINativeHandles otherVersion{};
    otherVersion._version = kRHINativeHandlesVersion + 1u;
    RHINativeHandles otherSize{};
    otherSize._byteSize = static_cast<uint32>( sizeof( RHINativeHandles ) ) - static_cast<uint32>( sizeof( void* ) );
    SW_EXPECT_FALSE( device.queryNativeHandles( RHIBackend::DirectX12, otherVersion ) );
    SW_EXPECT_FALSE( device.queryNativeHandles( RHIBackend::DirectX12, otherSize ) );
    SW_EXPECT_TRUE( otherVersion._pDevice == nullptr );
    SW_EXPECT_TRUE( otherSize._pDevice == nullptr );
    SW_EXPECT_EQUAL( 1u, device._nativeHandleQueryCount );

    // 핸들은 백엔드마다 뜻이 다른 `void*` 다 — 호출처가 캐스트할 백엔드가 아니면 판이 맞아도 한 칸도 쓰지 않고, 텍스처 포인터도 주지 않는다.
    // 컨텍스트 콜백도 같은 종류 확인을 거친다.
    RHINativeHandles              otherBackend{};
    uint32                        contextVisitCount{ 0 };
    const RHINativeContextVisitor countVisit = SW_DELEGATE_LAMBDA( RHINativeContextVisitor, [&contextVisitCount]( void* /*pContext*/ )
    { ++contextVisitCount; } );
    SW_EXPECT_FALSE( device.queryNativeHandles( RHIBackend::Vulkan, otherBackend ) );
    SW_EXPECT_TRUE( device.tryGetNativeTexturePointer( RHIBackend::DirectX11, RHITextureHandle{ 1 } ) == nullptr );
    SW_EXPECT_FALSE( device.withNativeContext( RHIBackend::OpenGL, countVisit ) );
    SW_EXPECT_TRUE( otherBackend._pDevice == nullptr );
    SW_EXPECT_EQUAL( 0u, contextVisitCount );
    SW_EXPECT_TRUE( device.withNativeContext( RHIBackend::DirectX12, countVisit ) );
    SW_EXPECT_EQUAL( 1u, contextVisitCount );
    SW_EXPECT_EQUAL( 1u, device._nativeHandleQueryCount );

    // 디바이스가 없는 백엔드는 판이 맞아도 false 다.
    device._pNativeDevice = nullptr;
    RHINativeHandles noDevice{};
    SW_EXPECT_FALSE( device.queryNativeHandles( RHIBackend::DirectX12, noDevice ) );
}

/**
 * @brief [VulkanAPIVersionTest] 물리 디바이스 선택이 요구 판(셰이더 쿠킹 타깃) 미만의 디바이스를 거른다
 * @details 셰이더는 vulkan1.2 타깃(SPIR-V 1.5)으로 쿠킹한다. 1.1 디바이스는 SPIR-V 1.3 까지만 받으므로 그 디바이스를 고르면 셰이더 모듈 전부가 무효다.
 *          맨 위 변형 비트는 판 비교에 넣지 않는다. 요구 판이 1.2 인 것도 본다 — Android 기기 다수와 dzn 이 1.2 라 올리면 그 기기를 잃는다
 *          (올리려면 이 줄과 RHIConstants.h 의 까닭을 함께 고친다).
 */
SW_TEST_CASE( VulkanAPIVersionTest, DeviceBelowTheShaderTargetIsRejected )
{
    using constant::render::kVulkanRequiredMajor;
    using constant::render::kVulkanRequiredMinor;
    SW_REQUIRE_TRUE( kVulkanRequiredMinor > 0u );

    const uint32 belowWithPatch = VulkanRHIRequiredVersion::makeAPIVersion( kVulkanRequiredMajor, kVulkanRequiredMinor - 1u ) | 0xFFFu;
    SW_EXPECT_FALSE( VulkanRHIRequiredVersion::isAPIVersionSupported( belowWithPatch ) );
    SW_EXPECT_FALSE( VulkanRHIRequiredVersion::isAPIVersionSupported( belowWithPatch | ( 1u << 29u ) ) );
    SW_EXPECT_TRUE( VulkanRHIRequiredVersion::isAPIVersionSupported( VulkanRHIRequiredVersion::makeAPIVersion( kVulkanRequiredMajor, kVulkanRequiredMinor ) ) );
    SW_EXPECT_TRUE( VulkanRHIRequiredVersion::isAPIVersionSupported( VulkanRHIRequiredVersion::makeAPIVersion( kVulkanRequiredMajor, kVulkanRequiredMinor + 1u ) ) );
    SW_EXPECT_EQUAL( 2u, kVulkanRequiredMinor );
}

/**
 * @brief [RHIPipelineCacheFileTest] 파이프라인 캐시 파일이 장치 · 드라이버마다 따로다
 * @details 파일이 하나면 하드웨어 → software → 하드웨어 실행이 하드웨어 캐시를 덮어(드라이버가 다른 장치의 데이터를 버린다) 매번 처음부터 컴파일한다.
 */
SW_TEST_CASE( RHIPipelineCacheFileTest, FileIsPerDeviceAndDriver )
{
    const string hardware = RHIPipelineCacheFile::makeRelativePath( "vk_pipeline_cache", 0x10DEu, 0x2684u, 0x8A3C0000u );
    SW_EXPECT_TRUE( hardware == "ShaderCacheSubsystem/vk_pipeline_cache_000010de_00002684_000000008a3c0000.bin" );
    SW_EXPECT_FALSE( hardware == RHIPipelineCacheFile::makeRelativePath( "vk_pipeline_cache", 0x10005u, 0u, 1u ) );              // software(lavapipe)
    SW_EXPECT_FALSE( hardware == RHIPipelineCacheFile::makeRelativePath( "vk_pipeline_cache", 0x10DEu, 0x2684u, 0x8A3C0001u ) ); // 드라이버 갱신
}

/**
 * @brief [RHIPipelineCacheFileTest] 파이프라인 캐시는 주기가 지나고 크기가 바뀌었을 때 저장한다
 * @details 예전엔 종료 때만 저장해 실행 중에 죽으면 그 실행의 컴파일이 모두 사라졌다. 크기가 그대로면 새 파이프라인이 없으므로 디스크를 건드리지 않는다.
 */
SW_TEST_CASE( RHIPipelineCacheFileTest, PeriodicSaveNeedsIntervalAndGrowth )
{
    constexpr Duration             kInterval = Duration::fromNanoseconds( 1000 );
    constexpr MonotonicNanoseconds kZero{};
    SW_EXPECT_TRUE( RHIPipelineCacheFileTestAccess::isPeriodicSaveDue( MonotonicNanoseconds{ 1000 }, kZero, kInterval, 200u, 100u ) );
    SW_EXPECT_FALSE( RHIPipelineCacheFileTestAccess::isPeriodicSaveDue( MonotonicNanoseconds{ 999 }, kZero, kInterval, 200u, 100u ) );         // 주기 전
    SW_EXPECT_FALSE( RHIPipelineCacheFileTestAccess::isPeriodicSaveDue( MonotonicNanoseconds{ 5000 }, kZero, kInterval, 100u, 100u ) );        // 새 파이프라인 없음
    SW_EXPECT_FALSE( RHIPipelineCacheFileTestAccess::isPeriodicSaveDue( MonotonicNanoseconds{ 5000 }, kZero, Duration::zero(), 200u, 100u ) ); // 주기 없음(설정 누락은 초기화가 막는다)
}

/**
 * @brief [RHIPipelineCacheFileTest] 저장하지 않고 닫아도 워커에 맡긴 주기 저장을 기다리고, 닫은 뒤에는 캐시를 읽지 않는다
 * @details D3D12 는 장치를 잃으면 저장을 건너뛰면서 기다림까지 건너뛰어, 워커가 읽는 파이프라인 라이브러리를 지울 수 있었다.
 */
SW_TEST_CASE( RHIPipelineCacheFileTest, CloseWithoutSavingJoinsThePendingSave )
{
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::isEveryEngineSubsystemBound() ); // 아니면 주기 저장을 맡기지 않아, 기다림이 없어도 통과한다
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getWorkerCount() > 0 );
    atomic<uint32>                    finishedCount{ 0 };
    RHIPipelineCacheSerializeDelegate serialize = SW_DELEGATE_LAMBDA( RHIPipelineCacheSerializeDelegate, [&finishedCount]( vector<uint8>& outBytes )
    {
        outBytes.resize( 1024u * 1024u ); // 닫는 쪽이 기다리지 않으면 아래 수를 먼저 읽을 만큼의 일이다
        ++finishedCount;
        return false; // 디스크에 쓰지 않는다
    } );
    vector<uint8>                     listSaved;
    RHIPipelineCacheFile              file;
    file.open( test::TestRunner::makeScratchPath( "pipeline_cache_close.bin" ), Duration::fromNanoseconds( 1 ), std::move( serialize ), listSaved );
    while ( file.isIntervalPassed() == false )
    {
        // 1 ns 주기다 — 시계가 한 칸 나아갈 때까지다
    }
    file.saveIfDue( 1u );
    file.closeWithoutSaving();
    SW_EXPECT_EQUAL( 1u, finishedCount.load() ); // 맡긴 저장 하나가 끝났고, 닫으며 새로 쓰지 않았다

    file.saveAndClose(); // 이미 닫았다 — 캐시를 다시 읽지 않는다
    SW_EXPECT_EQUAL( 1u, finishedCount.load() );
}

/**
 * @brief [RHIPipelineCacheFileTest] `saveNow` 는 주기를 기다리지 않고 쓰고, 캐시를 연 채로 둡니다
 * @details 배경으로 간 앱(Android)은 종료 저장 없이 죽는다. 돌아온 앱이 만든 파이프라인도 다음 저장이 써야 한다.
 */
SW_TEST_CASE( RHIPipelineCacheFileTest, SaveNowWritesAndStaysOpen )
{
    uint32                            serializeCount = 0;
    RHIPipelineCacheSerializeDelegate serialize      = SW_DELEGATE_LAMBDA( RHIPipelineCacheSerializeDelegate, [&serializeCount]( vector<uint8>& outBytes )
    {
        outBytes.assign( 16u, static_cast<uint8>( ++serializeCount ) );
        return true;
    } );
    const AbsolutePath   path = test::TestRunner::makeScratchPath( "pipeline_cache_save_now.bin" );
    vector<uint8>        listSaved;
    RHIPipelineCacheFile file;
    file.open( path, Duration::fromNanoseconds( 1 ), std::move( serialize ), listSaved ); // 주기는 `saveNow` 와 무관하다
    file.saveNow();
    file.saveNow();
    SW_EXPECT_EQUAL( 2u, serializeCount );
    vector<uint8> listWritten;
    SW_REQUIRE_TRUE( FileUtil::readFile( path, listWritten ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 16 }, listWritten.size() );
    SW_EXPECT_EQUAL( uint8{ 2 }, listWritten[0] );
    file.closeWithoutSaving();
}

/**
 * @brief [RHIProgramBinaryTableTest] 프로그램 키는 드라이버(세 글) · 스테이지 자리 · 진입점 · 바이트코드 가운데 하나만 달라도 다르다
 * @details 같은 키가 다른 셰이더 · 드라이버의 바이너리를 꺼내면 옛 셰이더가 조용히 돈다.
 */
SW_TEST_CASE( RHIProgramBinaryTableTest, KeyFollowsDriverStagesAndBytecode )
{
    const uint64 driver = RHIProgramBinaryTable::computeDriverHash( "NVIDIA", "RTX 3070", "4.6.0 NVIDIA 560.00" );
    SW_EXPECT_FALSE( driver == RHIProgramBinaryTable::computeDriverHash( "NVIDIA", "RTX 3070", "4.6.0 NVIDIA 561.00" ) );
    SW_EXPECT_FALSE( driver == RHIProgramBinaryTable::computeDriverHash( "NVIDIA", "RTX 4070", "4.6.0 NVIDIA 560.00" ) );

    RHICompiledShaderStage vertex;
    vertex._bytecode   = { 1u, 2u, 3u, 4u };
    vertex._entryPoint = "VSMain";
    const RHICompiledShaderStage empty{};
    const uint64                 key = RHIProgramBinaryTable::computeProgramKey( driver, { &vertex, &empty } );
    SW_EXPECT_EQUAL( key, RHIProgramBinaryTable::computeProgramKey( driver, { &vertex, &empty } ) );
    SW_EXPECT_FALSE( key == RHIProgramBinaryTable::computeProgramKey( driver + 1u, { &vertex, &empty } ) );
    SW_EXPECT_FALSE( key == RHIProgramBinaryTable::computeProgramKey( driver, { &empty, &vertex } ) );

    RHICompiledShaderStage changed = vertex;
    changed._bytecode[3]           = 5u;
    SW_EXPECT_FALSE( key == RHIProgramBinaryTable::computeProgramKey( driver, { &changed, &empty } ) );
    changed             = vertex;
    changed._entryPoint = "VSShadow";
    SW_EXPECT_FALSE( key == RHIProgramBinaryTable::computeProgramKey( driver, { &changed, &empty } ) );
}

/**
 * @brief [RHIProgramBinaryTableTest] 저장한 표는 같은 드라이버에서 그대로 읽히고, 손상 · 잘림 · 다른 판은 거절, 다른 드라이버는 빈 표다
 */
SW_TEST_CASE( RHIProgramBinaryTableTest, FileRoundTripAndRejection )
{
    RHIProgramBinaryTable table;
    table.store( 7u, 0x87u, vector<uint8>{ 1u, 2u, 3u } );
    table.store( 9u, 0x88u, vector<uint8>{ 4u } );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( table.serialize( 100u, bytes ) );

    RHIProgramBinaryTable loaded;
    SW_REQUIRE_TRUE( loaded.load( bytes, 100u ).has_value() );
    uint32        binaryFormat{ 0 };
    vector<uint8> binary;
    SW_REQUIRE_TRUE( loaded.tryGet( 7u, binaryFormat, binary ) );
    SW_EXPECT_EQUAL( 0x87u, binaryFormat );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( binary.size() ) );
    SW_EXPECT_EQUAL( 4u, static_cast<uint32>( loaded.getByteCount() ) );
    vector<uint8> again;
    SW_REQUIRE_TRUE( loaded.serialize( 100u, again ) );
    SW_EXPECT_TRUE( again == bytes ); // 같은 내용은 같은 바이트다 — 다시 쓰지 않는 판정이 이것에 기댄다

    SW_EXPECT_TRUE( loaded.load( bytes, 101u ).has_value() ); // 다른 드라이버
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( loaded.getByteCount() ) );

    vector<uint8> damaged = bytes;
    damaged.back()        = static_cast<uint8>( damaged.back() ^ 0xFFu );
    SW_EXPECT_FALSE( loaded.load( damaged, 100u ).has_value() );
    vector<uint8> truncated = bytes;
    truncated.pop_back();
    SW_EXPECT_FALSE( loaded.load( truncated, 100u ).has_value() );
    vector<uint8> newerVersion = bytes;
    ++newerVersion[sizeof( uint32 )]; // 머리의 판 칸
    SW_EXPECT_FALSE( loaded.load( newerVersion, 100u ).has_value() );
    SW_EXPECT_FALSE( loaded.load( vector<uint8>{ 1u, 2u }, 100u ).has_value() );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( loaded.getByteCount() ) );
    SW_EXPECT_TRUE( loaded.load( vector<uint8>{}, 100u ).has_value() ); // 파일이 아직 없다
}

/**
 * @brief [RHIProgramBinaryTableTest] 거절한 항목은 지우고 새 바이너리로 바꾸며, 상한을 넘으면 통째로 비운다
 */
SW_TEST_CASE( RHIProgramBinaryTableTest, ReplacesRemovesAndStaysWithinTheLimit )
{
    RHIProgramBinaryTable table{ 8u };
    table.store( 1u, 1u, vector<uint8>( 4u, uint8{ 1 } ) );
    table.store( 1u, 2u, vector<uint8>( 6u, uint8{ 2 } ) );
    SW_EXPECT_EQUAL( 6u, static_cast<uint32>( table.getByteCount() ) );
    table.remove( 1u );
    uint32        binaryFormat{ 0 };
    vector<uint8> binary;
    SW_EXPECT_FALSE( table.tryGet( 1u, binaryFormat, binary ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( table.getByteCount() ) );

    table.store( 2u, 1u, vector<uint8>( 5u, uint8{ 1 } ) );
    table.store( 3u, 1u, vector<uint8>( 5u, uint8{ 1 } ) ); // 10 > 8 — 앞 항목을 비운다
    SW_EXPECT_FALSE( table.tryGet( 2u, binaryFormat, binary ) );
    SW_EXPECT_TRUE( table.tryGet( 3u, binaryFormat, binary ) );
    table.store( 4u, 1u, vector<uint8>( 9u, uint8{ 1 } ) ); // 상한보다 큰 한 장은 넣지 않는다
    SW_EXPECT_FALSE( table.tryGet( 4u, binaryFormat, binary ) );
    SW_EXPECT_TRUE( table.tryGet( 3u, binaryFormat, binary ) );
}

/** @brief [RHIAvailabilityTest] 플랫폼 순서의 앞 두 백엔드가 실행 중 교체(`SwapBackend backend="other"`)가 오가는 짝이다. Windows 는 DX12 · DX11, Linux 는 Vulkan · OpenGL 이다 */
SW_TEST_CASE( RHIAvailabilityTest, BackendOrderFitsThePlatform )
{
    const auto listOrder = sw::RHIAvailability::getPlatformBackendOrder();
#if defined( SW_PLATFORM_WINDOWS )
    SW_REQUIRE_TRUE( listOrder.size() >= 2 );
    SW_EXPECT_TRUE( listOrder[0] == sw::RHIBackend::DirectX12 );
    SW_EXPECT_TRUE( listOrder[1] == sw::RHIBackend::DirectX11 );
#elif defined( SW_PLATFORM_LINUX )
    SW_REQUIRE_TRUE( listOrder.size() >= 2 );
    SW_EXPECT_TRUE( listOrder[0] == sw::RHIBackend::Vulkan );
    SW_EXPECT_TRUE( listOrder[1] == sw::RHIBackend::OpenGL );
#elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
    // 백엔드가 하나뿐인 플랫폼(Android Vulkan · 웹 WebGPU)은 건너갈 곳이 없다.
    SW_EXPECT_EQUAL( size_t{ 1 }, static_cast<size_t>( listOrder.size() ) );
#else
    #error "Unsupported platform"
#endif
}

/**
 * @brief [RHIDeviceTest] UI 대상 포맷은 SDR 백버퍼 포맷이다 — BGRA8 백버퍼에서 HDR10 으로 바꿔도 BGRA8 이고(백버퍼는 R10G10B10A2), SDR 로 돌아와도 같다.
 *        결함이면 에디터 UI · Canvas PSO 가 HDR 백버퍼 포맷이나 RGBA8 로 만들어져 UI RT 와 렌더 타깃 포맷이 어긋난다
 */
SW_TEST_CASE( RHIDeviceTest, UITargetFormatStaysSDRUnderHDR )
{
    test::FakeRHIDevice device;
    device._sdrBackBufferFormatForTest = RHIFormat::B8G8R8A8_UNORM;
    device._displayOutputSupport       = static_cast<uint8>( RHICapabilities::makeColorSpaceBit( RHIColorSpace::SRGBNonLinear ) | RHICapabilities::makeColorSpaceBit( RHIColorSpace::HDR10ST2084 ) );
    SW_EXPECT_TRUE( device.getUITargetFormat() == RHIFormat::B8G8R8A8_UNORM );

    SW_REQUIRE_TRUE( device.setBackBufferColorSpace( RHIColorSpace::HDR10ST2084, RHIDisplayMetadata{} ) );
    SW_EXPECT_TRUE( device.getBackBufferFormat() == RHIFormat::R10G10B10A2_UNORM );
    SW_EXPECT_TRUE( device.getUITargetFormat() == RHIFormat::B8G8R8A8_UNORM );

    SW_REQUIRE_TRUE( device.setBackBufferColorSpace( RHIColorSpace::SRGBNonLinear, RHIDisplayMetadata{} ) );
    SW_EXPECT_TRUE( device.getUITargetFormat() == RHIFormat::B8G8R8A8_UNORM );
}

// 핸들 형식: 종류가 다른 핸들 · 정수와 핸들 사이에 암묵 변환이 없다 — 텍스처 핸들을 버퍼 자리에 넘기거나 개수를 핸들 자리에 넘기면 컴파일이 멈춘다.
// 값은 `uint64` 와 같은 크기 · 복사 비용이다(성능 하락 없음).
static_assert( std::is_convertible_v<RHITextureHandle, RHIBufferHandle> == false, "a texture handle must not pass as a buffer handle" );
static_assert( std::is_convertible_v<RHIBufferHandle, RHITextureHandle> == false, "a buffer handle must not pass as a texture handle" );
static_assert( std::is_convertible_v<RHITransientHeapHandle, RHITextureHandle> == false, "a heap handle must not pass as a texture handle" );
static_assert( std::is_convertible_v<uint64, RHIBufferHandle> == false, "an integer must not become a handle implicitly" );
static_assert( std::is_convertible_v<RHIBufferHandle, uint64> == false, "a handle must not become an integer implicitly" );
static_assert( sizeof( RHIBufferHandle ) == sizeof( uint64 ) && std::is_trivially_copyable_v<RHIBufferHandle>, "a handle is a 64-bit value type" );

/**
 * @brief [RHIReleaseHandleTest] 같은 핸들을 두 번 놓으면 검사 구성에서 단언한다 — 두 번째 해제는 백엔드가 "산 핸들이 아니었다" 고 답한다
 * @details 변이: 장치가 백엔드의 답을 보지 않으면(예전 `void destroyBuffer`) 단언 수가 0 이라 진다.
 */
SW_TEST_CASE( RHIReleaseHandleTest, SecondReleaseOfTheSameHandleAsserts )
{
    test::FakeRHIDevice   device;
    const RHIBufferHandle buffer = device.makeBuffer();
    {
        test::ScopedAssertCapture assertCapture;
        device.releaseHandle( buffer ); // 든 프레임이 없다 — 바로 백엔드에 닿는다
        SW_EXPECT_EQUAL( 0u, assertCapture.getCount() );
        device.releaseHandle( buffer );
        if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
    }
    SW_EXPECT_TRUE( device._listDestroyedBuffer == ( vector<RHIBufferHandle>{ buffer, buffer } ) );
}

/**
 * @brief [RHIReleaseHandleTest] 렌더 스레드 밖의 해제는 그때 넘긴 프레임 다음 프레임의 끝(프레임 펜스) 뒤에만 백엔드에 닿는다 — 그 전에는 핸들이 산다
 * @details 변이: 미루지 않고 바로 놓으면 첫 단언이, 넘긴 프레임만 기다리면 둘째 단언이 진다.
 */
SW_TEST_CASE( RHIReleaseHandleTest, DeferredReleaseWaitsForTheFrameFence )
{
    test::FakeRHIDevice       device;
    const RHIBufferHandle     buffer = device.makeBuffer();
    test::ScopedAssertCapture assertCapture;

    device.notifyRenderFrameQueued(); // 프레임 1 이 GPU 로 갔다 — 게임 스레드는 패킷 2 를 짓는 중이다
    device.releaseHandle( buffer );
    SW_EXPECT_TRUE( device._listDestroyedBuffer.empty() );
    device.notifyRenderFrameRetired(); // 프레임 1 끝 — 패킷 2 가 아직 그 핸들을 들 수 있다
    SW_EXPECT_TRUE( device._listDestroyedBuffer.empty() );
    device.notifyRenderFrameQueued();
    device.notifyRenderFrameRetired(); // 프레임 2 끝 — 이제 놓는다
    SW_EXPECT_TRUE( device._listDestroyedBuffer == vector<RHIBufferHandle>{ buffer } );
    SW_EXPECT_EQUAL( 0u, assertCapture.getCount() );
}

/**
 * @brief [VulkanPhysicalDeviceRankTest] 선호 종류가 먼저이고 CPU 구현은 늘 마지막이다 — 외장 GPU 가 없어도 내장 GPU 가 lavapipe 보다 앞선다
 * @details 예전에는 선호 종류만 앞으로 옮기고 나머지는 열거 순서라, lavapipe 가 먼저 열거되는 내장 GPU 머신이 소프트웨어로 그렸다.
 */
SW_TEST_CASE( VulkanPhysicalDeviceRankTest, CPUIsAlwaysLast )
{
    using Rank = VulkanPhysicalDeviceRank;
    for ( const bool bPreferMinimumPower : { false, true } )
    {
        for ( const uint32 type : { Rank::kOther, Rank::kIntegratedGPU, Rank::kDiscreteGPU, Rank::kVirtualGPU } )
        {
            SW_EXPECT_TRUE( Rank::compute( type, bPreferMinimumPower ) < Rank::compute( Rank::kCPU, bPreferMinimumPower ) );
        }
    }
    SW_EXPECT_TRUE( Rank::compute( Rank::kDiscreteGPU, false ) < Rank::compute( Rank::kIntegratedGPU, false ) );
    SW_EXPECT_TRUE( Rank::compute( Rank::kIntegratedGPU, true ) < Rank::compute( Rank::kDiscreteGPU, true ) );
    SW_EXPECT_TRUE( Rank::compute( Rank::kIntegratedGPU, false ) < Rank::compute( Rank::kVirtualGPU, false ) );
}

/**
 * @brief [VulkanPhysicalDeviceCapabilitiesTest] 하한을 딱 넘는 장치는 받고, 항목 하나라도 모자라면 그 항목 이름으로 거절한다
 * @details 변이: 그룹 크기 · 저장 버퍼 · groupshared 중 하나를 판정에서 빼면 그 줄이 진다. 서브그룹이 모자란 장치는 받고 웨이브 능력만 끈다
 *          (컬링이 `SW_NO_WAVE_OPS` 변형을 쓴다) — BALLOT · 컴퓨트 단계 비트를 판정에서 빼면 아래 hasWaveOperations 줄이 진다.
 */
SW_TEST_CASE( VulkanPhysicalDeviceCapabilitiesTest, RejectsDeviceBelowFloor )
{
    using Capabilities = VulkanPhysicalDeviceCapabilities;
    SW_EXPECT_TRUE( makeFloorCapabilities().findMissingRequirement() == nullptr );

    Capabilities capabilities                    = makeFloorCapabilities();
    capabilities._maxComputeWorkGroupInvocations = 128; // 명세 최솟값
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );

    capabilities                           = makeFloorCapabilities();
    capabilities._maxComputeWorkGroupSizeX = 128;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );

    capabilities                                      = makeFloorCapabilities();
    capabilities._maxPerStageDescriptorStorageBuffers = Capabilities::kMinPerStageStorageBuffers - 1;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );

    // 상수 칸은 동적 UBO 다. 세트당 동적 UBO 수가 b 칸 수보다 적거나, 엔진 정렬(256)이 장치 정렬의 배수가 아니면 동적 오프셋을 걸 수 없다.
    capabilities                              = makeFloorCapabilities();
    capabilities._maxSetUniformBuffersDynamic = Capabilities::kMinSetUniformBuffersDynamic - 1;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities                                             = makeFloorCapabilities();
    capabilities._maxSetUpdateAfterBindUniformBuffersDynamic = Capabilities::kMinSetUniformBuffersDynamic - 1;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );

    capabilities                                  = makeFloorCapabilities();
    capabilities._minUniformBufferOffsetAlignment = 16; // 데스크톱 GPU 흔한 값 — 256 을 나눈다
    SW_EXPECT_TRUE( VulkanPhysicalDeviceCapabilitiesTestAccess::isConstantBufferAlignmentAccepted( capabilities ) );
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() == nullptr );
    capabilities._minUniformBufferOffsetAlignment = 512;
    SW_EXPECT_FALSE( VulkanPhysicalDeviceCapabilitiesTestAccess::isConstantBufferAlignmentAccepted( capabilities ) );
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities._minUniformBufferOffsetAlignment = 96; // 256 을 나누지 않는다
    SW_EXPECT_FALSE( VulkanPhysicalDeviceCapabilitiesTestAccess::isConstantBufferAlignmentAccepted( capabilities ) );
    capabilities._minUniformBufferOffsetAlignment = 0; // 질의하지 않은 값
    SW_EXPECT_FALSE( VulkanPhysicalDeviceCapabilitiesTestAccess::isConstantBufferAlignmentAccepted( capabilities ) );

    capabilities                                      = makeFloorCapabilities();
    capabilities._limits._maxComputeSharedMemoryBytes = RHIDeviceLimits::kMinComputeSharedMemoryBytes - 4; // 쿠커가 허락한 groupshared 를 다 받지 못한다
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );

    // 한도 표로 모은 항목들(푸시 상수 · MRT · 텍스처 세트 · 상수 · 구조 버퍼 · 텍스처 크기)도 하나씩 모자라면 거절한다.
    capabilities                       = makeFloorCapabilities();
    capabilities._maxPushConstantsSize = Capabilities::kPushConstantBytes - 4;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities                      = makeFloorCapabilities();
    capabilities._maxColorAttachments = 4; // 명세 최솟값
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities                                     = makeFloorCapabilities();
    capabilities._maxSetUpdateAfterBindStorageImages = shaderslot::bindless::kVkStorageImageCount - 1;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities                                 = makeFloorCapabilities();
    capabilities._limits._maxConstantBufferBytes = RHIDeviceLimits::kMinConstantBufferBytes - 256;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities                                = makeFloorCapabilities();
    capabilities._limits._maxStorageBufferBytes = RHIDeviceLimits::kMinStorageBufferBytes - 4;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities                                = makeFloorCapabilities();
    capabilities._limits._maxTextureDimension2D = RHIDeviceLimits::kMinTextureDimension2D / 2;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );

    SW_EXPECT_TRUE( makeFloorCapabilities().hasWaveOperations() );

    capabilities                              = makeFloorCapabilities();
    capabilities._subgroupSupportedOperations = Capabilities::kSubgroupBasic; // 명세가 보장하는 것만
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() == nullptr );
    SW_EXPECT_FALSE( capabilities.hasWaveOperations() );

    capabilities                          = makeFloorCapabilities();
    capabilities._subgroupSupportedStages = 0x00000010; // VK_SHADER_STAGE_FRAGMENT_BIT 만
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() == nullptr );
    SW_EXPECT_FALSE( capabilities.hasWaveOperations() );
}

/**
 * @brief [VulkanPhysicalDeviceCapabilitiesTest] Mali Job Manager(ARM 드라이버 · multiDrawIndirect 없음)만 간접 그리기가 느리고, 타일러는 모바일이거나 지연 할당 메모리가 있을 때다
 * @details 변이: ARM 드라이버를 모두 느리게 보면 CSF 세대(멀티 드로우 있음) 줄이, 지연 할당을 보지 않으면 데스크톱 타일러 줄이 진다.
 */
SW_TEST_CASE( VulkanPhysicalDeviceCapabilitiesTest, ClassifiesMobileGPUTraits )
{
    using Capabilities        = VulkanPhysicalDeviceCapabilities;
    Capabilities capabilities = makeFloorCapabilities();
    SW_EXPECT_TRUE( capabilities.isFastIndirectDraw() );
    SW_EXPECT_FALSE( capabilities.isTileBasedRenderer( false ) );
    SW_EXPECT_TRUE( capabilities.isTileBasedRenderer( true ) );

    capabilities._driverID = Capabilities::kARMProprietaryDriverID;
    SW_EXPECT_TRUE( capabilities.isFastIndirectDraw() ); // CSF 세대
    capabilities._bMultiDrawIndirect = SW_FALSE;
    SW_EXPECT_FALSE( capabilities.isFastIndirectDraw() ); // Job Manager 세대

    capabilities._driverID = 1;
    SW_EXPECT_TRUE( capabilities.isFastIndirectDraw() ); // 다른 드라이버는 멀티 드로우가 없어도 간접 그리기가 느리지 않다

    capabilities._bLazilyAllocatedMemory = SW_TRUE;
    SW_EXPECT_TRUE( capabilities.isTileBasedRenderer( false ) );
}

/**
 * @brief [VulkanPhysicalDeviceCapabilitiesTest] 복사 큐는 TRANSFER 만 있는 패밀리에서 고른다. 그래픽스 · 컴퓨트를 함께 내는 패밀리는 고르지 않고, 없으면 `kNoQueueFamily` 다
 * @details 데스크톱 NVIDIA · AMD 는 전송 전용 패밀리가 있고, 대부분의 모바일 GPU 는 없다. 변이: TRANSFER 비트만 보면 그래픽스 패밀리(0)를 고른다.
 */
SW_TEST_CASE( VulkanPhysicalDeviceCapabilitiesTest, PicksTransferOnlyQueueFamily )
{
    using Capabilities         = VulkanPhysicalDeviceCapabilities;
    constexpr uint32 kGraphics = Capabilities::kQueueGraphics | Capabilities::kQueueCompute | Capabilities::kQueueTransfer;
    constexpr uint32 kCompute  = Capabilities::kQueueCompute | Capabilities::kQueueTransfer;
    constexpr uint32 kSparse   = 0x00000008; // VK_QUEUE_SPARSE_BINDING_BIT — 전송 전용 패밀리가 함께 낼 수 있다

    const uint32 arrDesktop[] = { kGraphics, kCompute, Capabilities::kQueueTransfer | kSparse };
    SW_EXPECT_EQUAL( 2u, Capabilities::findTransferOnlyQueueFamily( arrDesktop, static_cast<uint32>( SW_COUNT_OF( arrDesktop ) ) ) );

    const uint32 arrMobile[] = { kGraphics, kCompute };
    SW_EXPECT_EQUAL( Capabilities::kNoQueueFamily, Capabilities::findTransferOnlyQueueFamily( arrMobile, static_cast<uint32>( SW_COUNT_OF( arrMobile ) ) ) );
    SW_EXPECT_EQUAL( Capabilities::kNoQueueFamily, Capabilities::findTransferOnlyQueueFamily( nullptr, 0 ) );
}

/**
 * @brief [RHIDeviceFrameNumberTest] 장치 프레임 번호는 프레임을 열 때만 하나씩 오른다 — GPU 대기는 올리지 않는다
 * @details 핸들 재사용 키(`RHIFrameFenceRing::getReuseKey`)와 다르다. 프레임에 한 번인 일(PSO 생성 예산)이 이 번호로 가른다. 변이: 대기에서도 올리면 한 프레임에 예산을 두 번 연다.
 */
SW_TEST_CASE( RHIDeviceFrameNumberTest, CountsOpenedFramesOnly )
{
    test::FakeRHIDevice device;
    const uint64        first = device.getFrameNumber();
    device.beginFrame();
    SW_EXPECT_EQUAL( first + 1, device.getFrameNumber() );
    device.waitIdle( RHIWaitIdleReason::WindowSwapChain );
    device.endFrame();
    SW_EXPECT_EQUAL( first + 1, device.getFrameNumber() );
    device.beginFrame();
    device.endFrame();
    SW_EXPECT_EQUAL( first + 2, device.getFrameNumber() );
}

/**
 * @brief [RHISpareCommandListTest] 모자란 여유 커맨드 리스트는 프레임을 연 스레드가 아니라 배경 워커가 만들고, 종료는 그 태스크를 먼저 끝낸다
 * @details 풀이 비면 렌더 스레드가 제출 도중에 하나씩 만들어 씬 전환 직후 두세 프레임이 5~15 ms 끊겼다. 변이: `beginFrame` 이 그 자리에서 만들면 워커를 붙든 동안 수가 오르고,
 *          앞 태스크를 보지 않으면 두 번 만들고, `shutdown` 이 기다리지 않으면 장치를 부술 때 수가 모자란다.
 */
SW_TEST_CASE( RHISpareCommandListTest, WorkerRefillsAndShutdownJoins )
{
    SpareListRHIDevice device;
    const uint32       spareCount = ( 1u + engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getWorkerCount() ) * constant::render::kMaxFrameCountInFlight;
    {
        test::HeldWorkers heldWorkers;
        for ( uint32 frame = 0; frame < constant::render::kMaxFrameCountInFlight; ++frame )
        {
            device.beginFrame();
            device.endFrame();
        }
        SW_EXPECT_EQUAL( spareCount, device._recordedListCount );
        SW_EXPECT_EQUAL( 0u, device._createCallCount.load() ); // 워커가 없으면 만들지 않는다 — 프레임도 기다리지 않는다
        heldWorkers.release();
        device.shutdown();
    }
    SW_EXPECT_EQUAL( spareCount, device._spareCountAtShutdown );
    SW_EXPECT_EQUAL( 1u, device._createCallCount.load() );
}

SW_TEST_FILE_END()
