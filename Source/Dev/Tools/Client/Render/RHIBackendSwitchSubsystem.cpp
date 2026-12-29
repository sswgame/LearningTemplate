/**
 * @file RHIBackendSwitchSubsystem.cpp
 * @brief 실행 중 백엔드 교체 요청(`gv_rhiBackend` · 시나리오 단계 `SwapBackend`)과 장치 제거 시험(`rhi.removeDevice`)의 개발 창구입니다.
 * @details 실행 중 교체 · 디바이스 제거 테스트는 개발 기능이라 개발 도구에 두고 배포는 짓지 않는다(언리얼도 RHI 변경은 재시작). 교체기는 요청만 RHI 에 예약하고,
 *          적용(모듈 내리기 → 장치 → 모듈 세우기)은 배포도 쓰는 게임 호스트 루프 하나가 프레임 경계에서 한다(`GameHostLoop::applyPendingDeviceChange`). 그래서 App 의
 *          게임 호스트 루프를 몰라도 되고, 기동 단계 서브시스템으로 스스로 선다(렌더러가 있는 클라이언트만 — `RHIBackendSwitchSubsystem.cpp` 의 등록).
 */
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Delegate/Subscription.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Diagnostics/Automation/IAutomationStepContext.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"
#include "Engine/Rendering/Renderer/RHISubsystem.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/Rendering/Renderer/RenderThreadSubsystem.h"
#include "Engine/System/Config/RHIBackend.h"

#include "sw/config/CookContract.gen.h"
#include "sw/config/TimeLimits.gen.h"

namespace sw
{
    /** @brief `SwapBackend` 의 인자입니다(`RHIBackendInfoTable::findByCommandLineName` 의 이름 · `other` · `start`). */
    REFLECT()
    struct AutomationSwapBackendParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _backend{};
    };

    namespace
    {
        /**
         * @class RHIBackendSwitchSubsystem
         * @brief `gv_rhiBackend` 변경을 받아 백엔드 교체를 RHI 에 예약하고, 시나리오 · 개발 명령의 교체 · 장치 제거 창구를 듭니다.
         * @details 요청은 메뉴 · 콘솔(`gv_rhiBackend`)과 시나리오 단계 `SwapBackend` 가 같은 길로 합니다. 단계와 감시 값은 `engine::EngineScopeUtil::findSubsystem<RHIBackendSwitchSubsystem>()` 로 찾습니다.
         *          RHI · 렌더 스레드 단계를 참조로 들어(공장이 받는다) 그 둘에 기대므로 백엔드 교체(`shutdownDependents`)가 이것도 내렸다 세운다 — 변경 훅은 다시 세울 때 다시 건다.
         */
        class RHIBackendSwitchSubsystem final : public Subsystem
        {
        public:
            SW_SUBSYSTEM_NAME( "RHIBackendSwitchSubsystem", MemoryTag::EngineMisc );
            static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient; ///< 렌더러가 있는 클라이언트만(등록 줄이 읽는다)

            /** @param rhiSubsystem · renderThreadSubsystem 같은 기동 범위의 단계입니다(이것보다 먼저 만들어지고 나중에 사라진다). */
            RHIBackendSwitchSubsystem( RHISubsystem& rhiSubsystem, RenderThreadSubsystem& renderThreadSubsystem );
            ~RHIBackendSwitchSubsystem() override = default;

            RHIBackendSwitchSubsystem( const RHIBackendSwitchSubsystem& )            = delete;
            RHIBackendSwitchSubsystem& operator=( const RHIBackendSwitchSubsystem& ) = delete;

            /** @brief `gv_rhiBackend` 변경 훅을 겁니다. 변수가 없으면 기동을 멈춘다(교체 요청이 조용히 사라지지 않게). */
            SubsystemInitResult initializeSubsystem() override;
            /** @brief 변경 훅 · 렌더 스레드 훅을 뗍니다. */
            void              shutdownSubsystem() override;
            SubsystemHostMask getSubsystemHost() const override;

            // --- 자동화 창구(시나리오 단계 `SwapBackend` 와 감시 값 `RHI.*`) -------------------------------------------------
            /** @brief 지금 확정된(디바이스가 실제로 쓰는) 백엔드입니다. RHI 가 없으면 false 입니다. */
            [[nodiscard]] bool tryGetCommittedBackend( RHIBackend& outBackend ) const;
            /**
             * @brief 지금 확정된 백엔드를 "시나리오가 시작할 때의 백엔드" 로 적어 둡니다(`backend="start"` 가 돌아올 곳). RHI 가 없으면 false 이고 적지 않습니다.
             * @details 교체기는 백엔드 교체와 모듈 리로드를 지나 살아남는 기동 단계라 시나리오 단계가 맡길 자리로 알맞다. 시나리오 준비 단계가 시작마다 한 번 부른다.
             */
            [[nodiscard]] bool recordStartBackend();
            /** @brief `recordStartBackend` 로 적어 둔 백엔드입니다. 아직 적지 않았으면 false 입니다. */
            [[nodiscard]] bool tryGetStartBackend( RHIBackend& outBackend ) const;
            /** @brief 요청했지만 아직 적용하지 않은 교체가 있으면 true 입니다. */
            bool isSwapPending() const;
#if SW_WITH_DYNAMIC_MODULES
            /**
             * @brief 백엔드 교체를 요청합니다 — 메뉴 · 콘솔과 같은 길(`gv_rhiBackend` 의 `setValue<int32>` → 변경 콜백)이며, 적용은 이 프레임 끝의 게임 호스트 루프입니다.
             * @details 동적 모듈 구성에만 있다 — 정적 모듈 구성(`SW_STATIC_MODULES`)은 백엔드 하나를 Engine 에 링크해 교체할 곳이 없다. 그 구성에는 시나리오 단계 `SwapBackend` 도
             *          등록되지 않아, 그 단계를 쓴 시나리오는 불러올 때 "unknown step" 오류로 멈춘다(조용히 지지 않는다).
             * @return 요청했으면(이미 그 백엔드이면 요청 없이도) true 입니다. 변수를 찾지 못하면 false 입니다.
             */
            [[nodiscard]] bool requestSwap( RHIBackend backend );
#endif
            /** @brief 지금 디바이스를 제거된 상태로 만듭니다(개발 명령 `rhi.removeDevice`, `IRHIDevice::debugRemoveDevice`). 할 수 없는 백엔드면 false 입니다. */
            [[nodiscard]] bool removeDeviceForTest();
            /**
             * @brief 렌더 스레드가 다음 프레임의 펜스 대기 자리에서 @p waitMilliseconds 동안 잠든 뒤 디바이스를 제거하게 합니다(개발 명령 `rhi.removeDevice <ms>`).
             * @details 실제 TDR 은 GPU 가 멈춘 동안 펜스 대기가 드라이버 안에서 막힌 뒤에야 첫 손실 결과를 돌려준다. `debugRemoveDevice` 만으로는 그 대기가 없어
             *          "대기 뒤의 복귀 · 행" 을 재현하지 못했다. 요청은 이 객체가 들고, 렌더 스레드의 프레임 시작 훅(처음 요청 때 건다)이 소비한다.
             * @param waitMilliseconds 1 ms 부터 `Config/Dev/TimeLimits.json` 의 `_maxDeviceLossDriverWaitMilliseconds` 까지. 아직 소비하지 않은 요청이 있으면 새 값으로 바꾼다.
             * @return 렌더 스레드가 없으면 false 이고 요청을 걸지 않습니다.
             */
            [[nodiscard]] bool removeDeviceAfterDriverWaitForTest( uint32 waitMilliseconds );

        private:
            /** @brief 선 RHI 입니다(서지 않았으면 nullptr). */
            RHI* findRHI() const;
            /** @brief gv_rhiBackend 변경 이벤트 훅입니다. 동적 모듈 구성은 교체를 예약하고, 정적 모듈 구성은 오류를 남기고 값을 지금 백엔드로 되돌린다(콘솔 · 메뉴가 조용히 무시되지 않게). */
            void onBackendVariableChanged( GlobalVariableInfo* pInfo );
            /** @brief 렌더 스레드 프레임 시작 훅입니다(`RenderThread::setBeginFrameHook`). 걸린 대기가 있으면 잠든 뒤 디바이스를 제거한다. */
            void onBeginFrameOnRenderThread( IRHIDevice& device );

        private:
            RHISubsystem&          _rhiSubsystem;          // 소유하지 않는다
            RenderThreadSubsystem& _renderThreadSubsystem; // 소유하지 않는다
            /** @brief `gv_rhiBackend` 변경 훅의 구독입니다(`initializeSubsystem` 이 건다 — 변수가 먼저 사라져도 무효가 될 뿐이다). */
            Subscription _backendVariableSubscription;
            /// @brief `removeDeviceAfterDriverWaitForTest` 가 건 대기(0 = 요청 없음)입니다. 개발 명령이 쓰고 렌더 스레드가 비운다.
            atomic<uint32> _pendingDeviceLossWaitMilliseconds;
            /** @brief 시나리오가 시작할 때의 백엔드입니다(`recordStartBackend`). `_bStartBackendRecorded` 가 참일 때만 뜻이 있다. */
            RHIBackend _startBackend;

            /** @brief `recordStartBackend` 가 성공한 적이 있으면 참입니다. */
            uint8 _bStartBackendRecorded : 1;
            /** @brief 렌더 스레드에 프레임 시작 훅을 걸었으면 참입니다(`shutdownSubsystem` 이 뗀다). */
            uint8                  _bBeginFrameHookBound : 1;
            [[maybe_unused]] uint8 _reserved             : 6;
        };

        struct RHIBackendSwitchSubsystemInternal
        {
            /** @brief `removeDeviceAfterDriverWaitForTest` 가 받는 가장 긴 대기(`Config/Dev/TimeLimits.json`)입니다. 행 감시를 시험할 만큼(시나리오 시한 + 유예) 길되 체인의 프로세스 시한은 넘지 않는다. */
            static constexpr Duration kMaxDeviceLossDriverWait = Duration::fromMilliseconds( TimeLimitConfig::kMaxDeviceLossDriverWaitMilliseconds );

            /** @brief gv_rhiBackend 의 변수 정보를 찾습니다. 없거나 엔진 서비스가 묶이지 않았으면(크래시 보고 프로세스) nullptr 입니다. */
            static GlobalVariableInfo* findBackendVariable()
            {
                GlobalVariableManager* const pVariables = engine::EngineScopeUtil::findSubsystem<GlobalVariableManager>();
                return pVariables != nullptr ? pVariables->findVariableOf( gv_rhiBackend ) : nullptr;
            }

#if SW_WITH_DYNAMIC_MODULES
            /** @brief `backend="other"`: 지금과 다른 백엔드(`RHIAvailability::tryGetOtherBackend`. Windows 는 DirectX 12 가 아니면 DirectX 12, DirectX 12 면 DirectX 11, Linux 는 Vulkan ↔ OpenGL)입니다. 플랫폼마다 늘 있는 둘이라 어느 백엔드로 시작해도 건넌다. */
            static constexpr const utf8* kOtherBackend = "other";
            /** @brief `backend="start"`: 시나리오가 시작할 때의 백엔드입니다. `other` 로 건넌 뒤 돌아와 체인의 다음 시나리오가 같은 백엔드에서 돌게 한다. */
            static constexpr const utf8* kStartBackend = "start";
            /**
             * @brief 교체 한 번이 시나리오 벽시계 상한에 더하는 초입니다. 교체는 디바이스 · 렌더 단계 · 자원과 함께 게임 · 에디터 모듈과 씬을 다시 세운다.
             * @details Debug 에서 혼자 2~6 초, 다른 빌드가 CPU 를 쓰면 그 몇 배다(flow_terrain 의 교체 넷이 혼자서 19 초, 부하에서 150 초 상한을 넘었다). 값은 `Config/Dev/TimeLimits.json`.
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
                    return unexpected( Error{ Error::Type::InvalidArgument, "needs backend=\"" SW_RHI_BACKEND_TABLE( SW_SWAP_BACKEND_HINT_ROW ) "other|start\"", params._backend } );
    #undef SW_SWAP_BACKEND_HINT_ROW
                }
                return {};
            }

            /** @brief 준비 함수가 시나리오가 시작할 때의 백엔드를 교체기에 적습니다(`RHIBackendSwitchSubsystem::recordStartBackend`). 교체기는 백엔드 교체 · 모듈 리로드에서 내려가지 않는 기동 단계다. */
            [[nodiscard]] static expected<void> prepareSwapBackend( IAutomationStepContext& /*runner*/, const AutomationStep& /*step*/ )
            {
                RHIBackendSwitchSubsystem* pSwitcher = engine::EngineScopeUtil::findSubsystem<RHIBackendSwitchSubsystem>();
                if ( pSwitcher == nullptr || pSwitcher->recordStartBackend() == false )
                    return unexpected( Error{ Error::Type::Unsupported, "backend switching is not available in this process (no RHI)" } );
                return {};
            }

            /** @brief 교체를 요청합니다. 이미 그 백엔드이고 대기 중인 교체도 없으면 아무것도 하지 않습니다. 끝은 `RHI.SwapPending` 이 0 이 되는 것으로 봅니다. */
            static bool runSwapBackend( IAutomationStepContext& runner, const AutomationStep& step )
            {
                RHIBackendSwitchSubsystem* pSwitcher = engine::EngineScopeUtil::findSubsystem<RHIBackendSwitchSubsystem>();
                RHIBackend                 committed{};
                if ( pSwitcher == nullptr || pSwitcher->tryGetCommittedBackend( committed ) == false )
                {
                    runner.recordFailure( step, "backend switching is not available in this process (no RHI)" );
                    return true;
                }
                const AutomationSwapBackendParams params    = step.readValidatedProperties<AutomationSwapBackendParams>();
                const string&                     requested = params._backend;
                RHIBackend                        backend{};
                if ( requested == kOtherBackend )
                {
                    if ( RHIAvailability::tryGetOtherBackend( committed, backend ) == false )
                    {
                        runner.recordFailure( step, "backend=\"other\" needs a second backend, and this build has only one" );
                        return true;
                    }
                }
                else if ( requested == kStartBackend )
                {
                    if ( pSwitcher->tryGetStartBackend( backend ) == false )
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
                RHIBackendSwitchSubsystem* pSwitcher = engine::EngineScopeUtil::findSubsystem<RHIBackendSwitchSubsystem>();
                if ( listArgument.size() == 1 )
                {
                    int32       waitMilliseconds = 0;
                    const int32 maxMilliseconds  = static_cast<int32>( kMaxDeviceLossDriverWait.toMilliseconds() );
                    if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 1, maxMilliseconds, waitMilliseconds ) == false )
                        return DevCommandFailure::makeFormat( "driver wait must be 1..%# ms", kMaxDeviceLossDriverWait.toMilliseconds() );
                    if ( pSwitcher == nullptr || pSwitcher->removeDeviceAfterDriverWaitForTest( static_cast<uint32>( waitMilliseconds ) ) == false )
                        return DevCommandFailure::make( "no backend switcher or render thread in this run" );
                    return DevCommandReply::okFormat( "next render frame waits %# ms where the fence wait is, then removes the device", waitMilliseconds );
                }
                if ( pSwitcher == nullptr || pSwitcher->removeDeviceForTest() == false )
                    return DevCommandFailure::make( "this backend cannot remove its device on request (DirectX 12 only)" );
                return DevCommandReply::ok( "device removed" );
            }

            [[nodiscard]] static bool readCommittedBackend( const GameObjectManager* /*pManager*/, AutomationWatchValue& outValue )
            {
                const RHIBackendSwitchSubsystem* pSwitcher = engine::EngineScopeUtil::findSubsystem<RHIBackendSwitchSubsystem>();
                RHIBackend                       backend{};
                if ( pSwitcher == nullptr || pSwitcher->tryGetCommittedBackend( backend ) == false )
                    return false;
                outValue.setEnum( backend );
                return true;
            }

            [[nodiscard]] static bool readSwapPending( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const RHIBackendSwitchSubsystem* pSwitcher = engine::EngineScopeUtil::findSubsystem<RHIBackendSwitchSubsystem>();
                if ( pSwitcher == nullptr )
                    return false;
                outValue = pSwitcher->isSwapPending() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 렌더러의 개발 카운터 접근자 @p kGetter 가 낸 값을 감시 값으로 읽습니다. */
            template <auto kGetter>
            [[nodiscard]] static bool readRendererCounter( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const IEngineRenderer* pEngineRenderer = engine::EngineScopeUtil::findSubsystem<IEngineRenderer>();
                if ( pEngineRenderer == nullptr )
                    return false;
                outValue = static_cast<float64>( ( pEngineRenderer->*kGetter )().get() );
                return true;
            }
        };
    } // namespace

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
        _backendVariableSubscription = pBackendVariable->registerValueChanged( SW_DELEGATE_METHOD( GlobalVariableChangedDelegate, &RHIBackendSwitchSubsystem::onBackendVariableChanged, this ) );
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
        return kSubsystemHost;
    }

    RHI* RHIBackendSwitchSubsystem::findRHI() const
    {
        return _rhiSubsystem.findRHI();
    }

    bool RHIBackendSwitchSubsystem::tryGetCommittedBackend( RHIBackend& outBackend ) const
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
        if ( tryGetCommittedBackend( committed ) == false )
            return false;
        _startBackend          = committed;
        _bStartBackendRecorded = SW_TRUE;
        return true;
    }

    bool RHIBackendSwitchSubsystem::tryGetStartBackend( RHIBackend& outBackend ) const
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
    SW_AUTOMATION_STEP( swapBackend, "SwapBackend", &RHIBackendSwitchSubsystemInternal::runSwapBackend, AutomationStepSchema::of<AutomationSwapBackendParams>( &RHIBackendSwitchSubsystemInternal::validateSwapBackend ), AutomationStepDesc{}.withPrepare( &RHIBackendSwitchSubsystemInternal::prepareSwapBackend ).withWallBudget( RHIBackendSwitchSubsystemInternal::kSwapBackendWallSeconds ), Simulation );
#endif
    // 설명의 백엔드 이름 목록은 쿠킹 표에서 만든다 — 손으로 적은 목록이 WebGPU 를 빠뜨렸다.
#define SW_RHI_BACKEND_WATCH_NAME_ROW( Backend, ShaderFolder, Argument, CommandLineName, ... ) " " #Backend
    SW_AUTOMATION_WATCH( rhiBackend, "RHI.Backend", "RHIBackend name of the backend the device runs on, one of:" SW_RHI_BACKEND_TABLE( SW_RHI_BACKEND_WATCH_NAME_ROW ),
                         &RHIBackendSwitchSubsystemInternal::readCommittedBackend, Render );
#undef SW_RHI_BACKEND_WATCH_NAME_ROW
    SW_AUTOMATION_WATCH( rhiSwapPending, "RHI.SwapPending", "1 from a backend swap request (SwapBackend, gv_rhiBackend) until the end-of-frame swap has run",
                         &RHIBackendSwitchSubsystemInternal::readSwapPending, Render );
    SW_AUTOMATION_WATCH( renderDeviceRecreateCount, "Render.DeviceRecreateCount", "Lost devices recreated with the scene rebound (EngineConfig _deviceLostPolicy = Recreate) since the process started",
                         &RHIBackendSwitchSubsystemInternal::readRendererCounter<&IEngineRenderer::getDeviceRecreateCount>, Render );
    SW_AUTOMATION_WATCH( rhiSwapFailedCount, "RHI.SwapFailedCount", "Backend swaps that failed since the process started (each falls back to the previous backend)",
                         &RHIBackendSwitchSubsystemInternal::readRendererCounter<&IEngineRenderer::getFailedBackendChangeCount>, Render );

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

    // 렌더러가 있는 클라이언트만(`kSubsystemHost`) — 창 · RHI 를 두지 않는 기동(전용 서버 · 단위 테스트)은 교체할 장치가 없다.
    SW_ENGINE_SUBSYSTEM( RHIBackendSwitchSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        (void)scope.emplaceSubsystem<RHIBackendSwitchSubsystem>( scope.get<RHISubsystem>(), scope.get<RenderThreadSubsystem>() );
    } );
} // namespace sw

#include "RHIBackendSwitchSubsystem.cpp.gen.inl"
