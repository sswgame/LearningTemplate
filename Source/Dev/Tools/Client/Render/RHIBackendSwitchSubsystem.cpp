#include "pch.h"

#include "Dev/Tools/Client/Render/RHIBackendSwitchSubsystem.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationStepParams.h"
#include "Dev/Engine/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Automation/IAutomationStepContext.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/EngineSubsystemHost.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/RHIBackend.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHI.h"
#include "Engine/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Presentation/IEngineRenderer.h"
#include "Engine/Renderer/RHISubsystem.h"
#include "Engine/Renderer/RenderThread.h"
#include "Engine/Renderer/RenderThreadSubsystem.h"

#include "sw/config/CookContract.gen.h"
#include "sw/config/TimeLimits.gen.h"

namespace sw
{
    namespace
    {
        struct RHIBackendSwitchSubsystemInternal
        {
            /** @brief `removeDeviceAfterDriverWaitForTest` 가 받는 가장 긴 대기(`Config/Dev/TimeLimits.json`)입니다. 행 감시를 시험할 만큼(시나리오 시한 + 유예) 길되 체인의 프로세스 시한은 넘지 않는다. */
            static constexpr Duration kMaxDeviceLossDriverWait = Duration::fromMilliseconds( TimeLimitConfig::kMaxDeviceLossDriverWaitMilliseconds );

            /** @brief gv_rhiBackend 의 변수 정보를 찾습니다. 없거나 엔진 서비스가 묶이지 않았으면(크래시 보고 프로세스) nullptr 입니다. */
            static GlobalVariableInfo* findBackendVariable()
            {
                if ( engine::isEveryEngineSubsystemBound() == false )
                    return nullptr;
                return engine::getSubsystem<GlobalVariableManager>().findVariable( "gv_rhiBackend" );
            }

#if SW_WITH_DYNAMIC_MODULES
            /** @brief `backend="other"`: 지금과 다른 백엔드(`RHIAvailability::findOtherBackend`. Windows 는 DirectX 12 가 아니면 DirectX 12, DirectX 12 면 DirectX 11, Linux 는 Vulkan ↔ OpenGL)입니다. 플랫폼마다 늘 있는 둘이라 어느 백엔드로 시작해도 건넌다. */
            static constexpr const utf8* kOtherBackend = "other";
            /** @brief `backend="start"`: 시나리오가 시작할 때의 백엔드입니다. `other` 로 건넌 뒤 돌아와 체인의 다음 시나리오가 같은 백엔드에서 돌게 한다. */
            static constexpr const utf8* kStartBackend = "start";
            /**
             * @brief 교체 한 번이 시나리오 벽시계 상한에 더하는 초입니다. 교체는 디바이스 · 렌더 단계 · 자원과 함께 게임 · 에디터 모듈과 씬을 다시 세운다.
             * @details Debug 에서 혼자 2~6 초, 다른 빌드가 CPU 를 쓰면 그 몇 배다(flowterrain 의 교체 넷이 혼자서 19 초, 부하에서 150 초 상한을 넘었다). 값은 `Config/Dev/TimeLimits.json`.
             */
            static constexpr Duration kSwapBackendWallSeconds = Duration::fromSeconds( TimeLimitConfig::kSwapBackendWallSeconds );

            /** @brief `backend` 하나만 받고, 백엔드 이름(명령줄 철자 · 열거자 이름, 대소문자 무시) 또는 `other` · `start` 여야 합니다. */
            [[nodiscard]] static expected<void> validateSwapBackend( const AutomationStep& step )
            {
                const expected<AutomationSwapBackendParams> read = step.readProperties<AutomationSwapBackendParams>();
                if ( read.has_value() == false )
                    return unexpected( read.error() );
                const AutomationSwapBackendParams& params    = *read;
                const bool                         bRelative = params._backend == kOtherBackend || params._backend == kStartBackend;
                if ( bRelative == false && RHIBackendInfoTable::findByCommandLineName( params._backend ) == nullptr )
                {
                    // 받는 이름 목록은 쿠킹 표에서 만든다(글자 리터럴을 이어 붙인다) — 손으로 적은 목록이 `wgpu` 를 빠뜨렸다.
    #define SW_SWAP_BACKEND_HINT_ROW( Backend, ShaderFolder, Argument, CommandLineName, ... ) CommandLineName "|"
                    return unexpected( Error{ ErrorKind::InvalidArgument, "needs backend=\"" SW_RHI_BACKEND_TABLE( SW_SWAP_BACKEND_HINT_ROW ) "other|start\"", params._backend } );
    #undef SW_SWAP_BACKEND_HINT_ROW
                }
                return {};
            }

            /** @brief 준비 함수가 시나리오가 시작할 때의 백엔드를 교체기에 적습니다(`RHIBackendSwitchSubsystem::recordStartBackend`). 교체기는 백엔드 교체 · 모듈 리로드에서 내려가지 않는 기동 단계다. */
            [[nodiscard]] static expected<void> prepareSwapBackend( IAutomationStepContext& /*runner*/, const AutomationStep& /*step*/ )
            {
                RHIBackendSwitchSubsystem* pSwitcher = engine::findSubsystem<RHIBackendSwitchSubsystem>();
                if ( pSwitcher == nullptr || pSwitcher->recordStartBackend() == false )
                    return unexpected( Error{ ErrorKind::Unsupported, "backend switching is not available in this process (no RHI)" } );
                return {};
            }

            /** @brief 교체를 요청합니다. 이미 그 백엔드이고 대기 중인 교체도 없으면 아무것도 하지 않습니다. 끝은 `RHI.SwapPending` 이 0 이 되는 것으로 봅니다. */
            static bool runSwapBackend( IAutomationStepContext& runner, const AutomationStep& step )
            {
                RHIBackendSwitchSubsystem* pSwitcher = engine::findSubsystem<RHIBackendSwitchSubsystem>();
                RHIBackend                 committed{};
                if ( pSwitcher == nullptr || pSwitcher->findCommittedBackend( committed ) == false )
                {
                    runner.recordFailure( step, "backend switching is not available in this process (no RHI)" );
                    return true;
                }
                const string& requested = *step.findAttribute( "backend" );
                RHIBackend    backend{};
                if ( requested == kOtherBackend )
                {
                    if ( RHIAvailability::findOtherBackend( committed, backend ) == false )
                    {
                        runner.recordFailure( step, "backend=\"other\" needs a second backend, and this build has only one" );
                        return true;
                    }
                }
                else if ( requested == kStartBackend )
                {
                    if ( pSwitcher->findStartBackend( backend ) == false )
                    {
                        runner.recordFailure( step, "backend=\"start\" needs the start backend, which the scenario preparation did not record" );
                        return true;
                    }
                }
                else
                {
                    backend = RHIBackendInfoTable::findByCommandLineName( requested )->_backend; // 검사에서 확인했다
                }
                if ( committed == backend && pSwitcher->isSwapPending() == false )
                {
                    SW_LOG_INFO_ID( "RHIBackendSwitchSubsystem.Already", "%# -> already on %#", step.describe().c_str(), RHI::getBackendTypeName( backend ) );
                    return true;
                }
                if ( pSwitcher->requestSwap( backend ) == false )
                {
                    runner.recordFailure( step, "gv_rhiBackend is not registered" );
                    return true;
                }
                SW_LOG_INFO_ID( "RHIBackendSwitchSubsystem.Requested", "%# -> requested %#", step.describe().c_str(), RHI::getBackendTypeName( backend ) );
                return true;
            }
#endif // SW_WITH_DYNAMIC_MODULES — 정적 모듈 구성에는 `SwapBackend` 단계가 없다(백엔드 하나)

            /**
             * @brief 개발 명령 `rhi.removeDevice [driverWaitMs]` 로 장치 제거(TDR)를 흉내 낸다. 제거 뒤 엔진이 멈추지 않고 Config 정책(`EngineConfig::_deviceLostPolicy`)이 정한 종료 코드로 끝나는지 보는 데 쓴다.
             * @details 대기를 주면 렌더 스레드가 다음 프레임의 펜스 대기 자리에서 그만큼 잠든 뒤 제거한다(`RHIBackendSwitchSubsystem::removeDeviceAfterDriverWaitForTest`) — 실제 TDR 이 첫 손실 결과를 돌려주기 전 드라이버 안에서 막히는 모양이다.
             */
            static DevCommandResult runRemoveDevice( const vector<string>& listArgument )
            {
                RHIBackendSwitchSubsystem* pSwitcher = engine::findSubsystem<RHIBackendSwitchSubsystem>();
                if ( listArgument.size() == 1 )
                {
                    int32 waitMilliseconds = 0;
                    if ( StringUtil::parseInt( listArgument[0], waitMilliseconds ) == false )
                        return DevCommandFailure::invalidArguments();
                    const bool bInRange = 1 <= waitMilliseconds && Duration::fromMilliseconds( waitMilliseconds ) <= kMaxDeviceLossDriverWait;
                    if ( bInRange == false )
                    {
                        StringBuilder<constant::buffer::kMax256> replyBuilder;
                        replyBuilder.appendFormat( "driver wait must be 1..%# ms", kMaxDeviceLossDriverWait.toMilliseconds() );
                        return DevCommandFailure::make( replyBuilder.view() );
                    }
                    if ( pSwitcher == nullptr || pSwitcher->removeDeviceAfterDriverWaitForTest( static_cast<uint32>( waitMilliseconds ) ) == false )
                        return DevCommandFailure::make( "no backend switcher or render thread in this run" );
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "next render frame waits %# ms where the fence wait is, then removes the device", waitMilliseconds );
                    return DevCommandReply::ok( string( replyBuilder.view() ) );
                }
                if ( pSwitcher == nullptr || pSwitcher->removeDeviceForTest() == false )
                    return DevCommandFailure::make( "this backend cannot remove its device on request (DirectX 12 only)" );
                return DevCommandReply::ok( "device removed" );
            }

            [[nodiscard]] static bool readCommittedBackend( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
            {
                const RHIBackendSwitchSubsystem* pSwitcher = engine::findSubsystem<RHIBackendSwitchSubsystem>();
                RHIBackend                       backend{};
                if ( pSwitcher == nullptr || pSwitcher->findCommittedBackend( backend ) == false )
                    return false;
                outValue.setEnum( backend );
                return true;
            }

            [[nodiscard]] static bool readSwapPending( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RHIBackendSwitchSubsystem* pSwitcher = engine::findSubsystem<RHIBackendSwitchSubsystem>();
                if ( pSwitcher == nullptr )
                    return false;
                outValue = pSwitcher->isSwapPending() ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readFailedSwapCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const IEngineRenderer* pEngineRenderer = engine::findSubsystem<IEngineRenderer>();
                if ( pEngineRenderer == nullptr )
                    return false;
                outValue = static_cast<float64>( pEngineRenderer->getFailedBackendChangeCount().get() );
                return true;
            }

            [[nodiscard]] static bool readDeviceRecreateCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const IEngineRenderer* pEngineRenderer = engine::findSubsystem<IEngineRenderer>();
                if ( pEngineRenderer == nullptr )
                    return false;
                outValue = static_cast<float64>( pEngineRenderer->getDeviceRecreateCount().get() );
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    RHIBackendSwitchSubsystem::RHIBackendSwitchSubsystem( RHISubsystem& rhiSubsystem, RenderThreadSubsystem& renderThreadSubsystem )
        : _rhiSubsystem{ rhiSubsystem }
        , _renderThreadSubsystem{ renderThreadSubsystem }
        , _backendVariableSubscription{}
        , _pendingDeviceLossWaitMilliseconds{ 0 }
        , _startBackend{}
        , _bStartBackendRecorded{ SW_FALSE }
        , _bBeginFrameHookBound{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SubsystemInitResult RHIBackendSwitchSubsystem::initializeSubsystem()
    {
        GlobalVariableInfo* const pBackendVariable = RHIBackendSwitchSubsystemInternal::findBackendVariable();
        if ( pBackendVariable == nullptr )
        {
            SW_LOG_ERROR_ID( "RHIBackendSwitchSubsystem.VariableMissing", "The backend switcher found no 'gv_rhiBackend' registration" );
            return SubsystemInitResult::Failed;
        }
        _backendVariableSubscription = pBackendVariable->registerOnValueChanged( SW_DELEGATE_METHOD( GlobalVariableChangedDelegate, &RHIBackendSwitchSubsystem::onBackendVariableChanged, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void RHIBackendSwitchSubsystem::shutdownSubsystem()
    {
        _backendVariableSubscription.reset();
        // 렌더 스레드 객체는 단계를 내려도 남는다(`RenderThreadSubsystem::findRenderThread`) — 이 객체를 가리키는 훅을 떼고 사라진다.
        RenderThread* const pRenderThread = _renderThreadSubsystem.findRenderThread();
        if ( _bBeginFrameHookBound == SW_TRUE && pRenderThread != nullptr )
            pRenderThread->setBeginFrameHook( {} );
        _bBeginFrameHookBound = SW_FALSE;
    }

    SubsystemHostMask RHIBackendSwitchSubsystem::getSubsystemHost() const
    {
        return EngineSubsystemHost::kClient;
    }

    span<const utf8* const> RHIBackendSwitchSubsystem::getSubsystemDependencies() const
    {
        // RHI · 렌더 스레드 서브시스템을 참조로 든다 — 먼저 서고 나중에 진다.
        static constexpr const utf8* kArrDependency[] = { RHISubsystem::kSubsystemName, RenderThreadSubsystem::kSubsystemName };
        return kArrDependency;
    }

    RHI* RHIBackendSwitchSubsystem::findRHI() const
    {
        return _rhiSubsystem.findRHI();
    }

    bool RHIBackendSwitchSubsystem::findCommittedBackend( RHIBackend& outBackend ) const
    {
        const RHI* pRHI = findRHI();
        if ( pRHI == nullptr )
            return false;
        outBackend = pRHI->getCommittedBackend();
        return true;
    }

    bool RHIBackendSwitchSubsystem::recordStartBackend()
    {
        RHIBackend committed{};
        if ( findCommittedBackend( committed ) == false )
            return false;
        _startBackend          = committed;
        _bStartBackendRecorded = SW_TRUE;
        return true;
    }

    bool RHIBackendSwitchSubsystem::findStartBackend( RHIBackend& outBackend ) const
    {
        if ( _bStartBackendRecorded == SW_FALSE )
            return false;
        outBackend = _startBackend;
        return true;
    }

    bool RHIBackendSwitchSubsystem::removeDeviceForTest()
    {
        RHI* pRHI = findRHI();
        return pRHI != nullptr && pRHI->hasDevice() && pRHI->getDevice().debugRemoveDevice();
    }

    bool RHIBackendSwitchSubsystem::isSwapPending() const
    {
        const RHI* pRHI = findRHI();
        return pRHI != nullptr && pRHI->hasPendingBackendChange();
    }

#if SW_WITH_DYNAMIC_MODULES
    bool RHIBackendSwitchSubsystem::requestSwap( RHIBackend backend )
    {
        GlobalVariableInfo* pBackendVariable = RHIBackendSwitchSubsystemInternal::findBackendVariable();
        if ( pBackendVariable == nullptr )
            return false;
        // 메뉴 · 콘솔이 쓰는 setValue<int32> 로 가야 변경 콜백(onBackendVariableChanged)이 받는다.
        pBackendVariable->setValue<int32>( static_cast<int32>( backend ) );
        return true;
    }
#endif

    void RHIBackendSwitchSubsystem::onBackendVariableChanged( GlobalVariableInfo* pInfo )
    {
        RHI* pRHI = findRHI();
        if ( pInfo == nullptr || pRHI == nullptr )
            return;

        const RHIBackend requestedBackend = static_cast<RHIBackend>( pInfo->getValue<int32>() );
#if SW_WITH_DYNAMIC_MODULES
        pRHI->schedulePendingBackendChange( requestedBackend );
#else
        // 정적 모듈 구성은 백엔드 하나를 Engine 에 링크했다 — 다른 백엔드로 갈 길이 없다. 값을 되돌리고 알린다(콜백 없이 써서 이 콜백이 다시 불리지 않는다).
        if ( requestedBackend != pRHI->getCommittedBackend() )
        {
            SW_LOG_ERROR_ID( "RHIBackendSwitchSubsystem.BackendSwapStaticModules", "gv_rhiBackend: this build links one RHI backend statically (SW_STATIC_MODULES) - it cannot switch to %#; restart a desktop Dev build to change backends",
                             RHI::getBackendTypeName( requestedBackend ) );
            (void)pInfo->setValueWithoutNotify<int32>( static_cast<int32>( pRHI->getCommittedBackend() ) );
        }
#endif
    }

    SW_DEV_COMMAND( rhiRemoveDevice, "rhi.removeDevice", "rhi.removeDevice [driverWaitMs]",
                    "Remove the GPU device as a TDR would (DirectX 12; Vulkan marks it lost) to check that the engine then answers by _deviceLostPolicy (Quit: exit code DeviceLost; Recreate: a new device) without hanging; with a wait, the render thread first blocks that long where the fence wait is",
                    &RHIBackendSwitchSubsystemInternal::runRemoveDevice );
#if SW_WITH_DYNAMIC_MODULES
    SW_AUTOMATION_STEP( swapBackend, "SwapBackend", &RHIBackendSwitchSubsystemInternal::runSwapBackend, &RHIBackendSwitchSubsystemInternal::validateSwapBackend, AutomationStepDesc{}.withPrepare( &RHIBackendSwitchSubsystemInternal::prepareSwapBackend ).withWallBudget( RHIBackendSwitchSubsystemInternal::kSwapBackendWallSeconds ), Simulation );
#endif
    // 설명의 백엔드 이름 목록은 쿠킹 표에서 만든다 — 손으로 적은 목록이 WebGPU 를 빠뜨렸다.
#define SW_RHI_BACKEND_WATCH_NAME_ROW( Backend, ShaderFolder, Argument, CommandLineName, ... ) " " #Backend
    SW_AUTOMATION_WATCH( rhiBackend, "RHI.Backend", "RHIBackend name of the backend the device runs on, one of:" SW_RHI_BACKEND_TABLE( SW_RHI_BACKEND_WATCH_NAME_ROW ),
                         &RHIBackendSwitchSubsystemInternal::readCommittedBackend, Render );
#undef SW_RHI_BACKEND_WATCH_NAME_ROW
    SW_AUTOMATION_WATCH( rhiSwapPending, "RHI.SwapPending", "1 from a backend swap request (SwapBackend, gv_rhiBackend) until the end-of-frame swap has run",
                         &RHIBackendSwitchSubsystemInternal::readSwapPending, Render );
    SW_AUTOMATION_WATCH( renderDeviceRecreateCount, "Render.DeviceRecreateCount", "Lost devices recreated with the scene rebound (EngineConfig _deviceLostPolicy = Recreate) since the process started",
                         &RHIBackendSwitchSubsystemInternal::readDeviceRecreateCount, Render );
    SW_AUTOMATION_WATCH( rhiSwapFailedCount, "RHI.SwapFailedCount", "Backend swaps that failed since the process started (each falls back to the previous backend)",
                         &RHIBackendSwitchSubsystemInternal::readFailedSwapCount, Render );

    bool RHIBackendSwitchSubsystem::removeDeviceAfterDriverWaitForTest( uint32 waitMilliseconds )
    {
        SW_ASSERT( 1u <= waitMilliseconds && Duration::fromMilliseconds( waitMilliseconds ) <= RHIBackendSwitchSubsystemInternal::kMaxDeviceLossDriverWait );
        RenderThread* const pRenderThread = _renderThreadSubsystem.findRenderThread();
        if ( pRenderThread == nullptr )
            return false;
        // 훅은 처음 요청 때 건다 — 렌더 스레드 단계와 기동 순서를 맞출 의존을 두지 않는다(클래스 설명). 렌더 스레드 객체는 백엔드 교체를 지나 그대로라 다시 걸 일이 없다.
        if ( _bBeginFrameHookBound == SW_FALSE )
        {
            pRenderThread->setBeginFrameHook( SW_DELEGATE_METHOD( BeginFrameHookDelegate, &RHIBackendSwitchSubsystem::onBeginFrameOnRenderThread, this ) );
            _bBeginFrameHookBound = SW_TRUE;
        }
        _pendingDeviceLossWaitMilliseconds.store( waitMilliseconds, std::memory_order_relaxed );
        return true;
    }

    void RHIBackendSwitchSubsystem::onBeginFrameOnRenderThread( IRHIDevice& device )
    {
        const uint32 waitMilliseconds = _pendingDeviceLossWaitMilliseconds.exchange( 0u, std::memory_order_relaxed );
        if ( waitMilliseconds == 0u )
            return;
        SW_LOG_WARNING_ID( "RHIBackendSwitchSubsystem.HoldingRenderThreadMs", "Holding the render thread %# ms before removing the device (rhi.removeDevice <ms>) - the driver wait a real TDR spends before the first device-lost result",
                           waitMilliseconds );
        SystemMonotonicClock::sleep( Duration::fromMilliseconds( waitMilliseconds ) );
        if ( device.debugRemoveDevice() == false )
            SW_LOG_ERROR_ID( "RHIBackendSwitchSubsystem.RemoveDeviceMsBackend", "rhi.removeDevice <ms>: this backend cannot remove its device; only the wait ran" );
    }

    // 렌더러가 있는 클라이언트만 — 창 · RHI 를 두지 않는 기동(헤드리스 작업 · 단위 테스트)은 교체할 장치가 없다.
    SW_ENGINE_SUBSYSTEM( RHIBackendSwitchSubsystem, Process, Startup, ( RHISubsystem, RenderThreadSubsystem ), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        if ( build._pStartupSetup->_bDedicatedServer )
            return;
        (void)scope.emplaceSubsystem<RHIBackendSwitchSubsystem>( scope.get<RHISubsystem>(), scope.get<RenderThreadSubsystem>() );
    } );
} // namespace sw
