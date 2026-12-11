/**
 * @file Engine/Renderer/EngineRenderer.h
 * @brief 엔진 루프의 렌더러 몫(프레임 패킷 제출 · 창 크기 · 백엔드 교체 · 캡처 종료)을 맡는 서브시스템입니다. `IEngineRenderer` 로 찾습니다.
 * @details 선언한 의존이 없습니다 — RHI 에 기대면 백엔드 교체(`shutdownDependents`)가 교체를 돌리는 자기를 내린다. 세 단계는 공장에서 빌리고 기동이 끝난 뒤에 읽습니다.
 *          전용 서버는 이 폴더를 짓지 않아 등록이 없고, 엔진 루프는 인터페이스가 없으면 건너뜁니다(docs/agents/CppStyle.md "Build configuration switches" 셋째 줄).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Graphics/RHI/RHIInitResult.h"
#include "Engine/Graphics/RHI/RHIWaitIdleReason.h"
#include "Engine/Graphics/View/DisplayOutputDesc.h"
#include "Engine/Presentation/IEngineRenderer.h"

#include "sw/config/ProcessExitCodes.gen.h"

namespace sw
{
    struct FrameViewports;
    enum class RHIBackend : uint32;
    enum class RHIDeviceLostPolicy : uint8;
    enum class WindowLifecycleEvent : uint8;

    class FontSubsystem;
    class FrameRenderer;
    class FrameRendererSubsystem;
    class IRHIDevice;
    class RenderPacketBuilder;
    class RenderThreadSubsystem;
    class RHISubsystem;
    class SceneSubsystem;
    class SubsystemCollection;
    class UISubsystem;

    /**
     * @class EngineRenderer
     * @brief `IEngineRenderer` 의 구현입니다. 수명은 `EngineRendererSubsystem` 이 맡는다(서브시스템과 창구를 함께 상속하지 않는다 — 린트 `cpp-style`).
     */
    class SW_API EngineRenderer final : public IEngineRenderer
    {
    public:
        /** @param startupScope 기동 범위입니다. 백엔드 교체가 그 컬렉션의 단계를 내리고 다시 세웁니다. 이 렌더러를 든 서브시스템의 주인이라 먼저 사라지지 않습니다. */
        EngineRenderer( SubsystemCollection& startupScope, RHISubsystem& rhiSubsystem, FrameRendererSubsystem& frameRendererSubsystem, RenderThreadSubsystem& renderThreadSubsystem );

        void                              onStartupFinished() override;
        void                              onShutdownBegin() override;
        [[nodiscard]] RHI*                findRHI() const override;
        [[nodiscard]] RHIInitResult       getRHIInitResult() const override;
        [[nodiscard]] const IRHIDevice*   findDevice() const override;
        [[nodiscard]] RenderThread*       findRenderThread() const override { return _pRenderThread; }
        void                              flushSubmittedPackets() override;
        void                              waitRenderThreadIdle( RHIWaitIdleReason reason ) override;
        void                              submitFrame( RealSeconds renderDeltaTime, const FrameViewports& views, const ViewCameraProviderDelegate& sceneViewCameraProvider, FrameDrawMode drawMode ) override;
        [[nodiscard]] bool                hasPendingBackendChange() const override;
        [[nodiscard]] BackendChangeResult applyPendingBackendChange() override;
        void                              discardViewTargets() override;
        void                              setScenarioCaptureEnabled( bool bEnabled ) override;
        void                              setPresentInterval( uint32 interval ) override;
        [[nodiscard]] uint32              countPendingCaptureJobs( const GameObjectManager* pManager ) const override;
        void                              overrideDeviceLostPolicy( RHIDeviceLostPolicy policy ) override;
        [[nodiscard]] const DevCounter&   getDeviceRecreateCount() const override { return _deviceRecreateCount; }
        [[nodiscard]] const DevCounter&   getFailedBackendChangeCount() const override { return _failedBackendChangeCount; }

        /** @brief 마지막으로 적용한 화면 출력입니다(능력에 맞춘 값 — 주 패킷이 싣는다). 아직 적용하지 않았으면 기본값(SDR)입니다. */
        const DisplayOutputDesc& getAppliedDisplayOutput() const { return _appliedDisplayOutput; }
        /** @brief 마지막 요청이 HDR 이었는데 백엔드 · 모니터가 받지 않아 SDR 로 떨어졌으면 true 입니다(감시 값 `Display.SDRFallback`). */
        bool isDisplayOutputFallenBackToSDR() const { return _displayRequest._colorSpace != RHIColorSpace::SRGBNonLinear && _appliedDisplayOutput._colorSpace == RHIColorSpace::SRGBNonLinear; }

        /**
         * @brief 장치 분실에 대한 답입니다. 잃지 않았으면 비고, 잃었으면 지금 할 일(`Quit` 또는 `Recreate`)입니다(`submitFrame` 이 프레임마다 묻는다).
         * @details 브레드크럼 보고는 손실을 처음 본 백엔드가 이미 했다(`GPUBreadcrumbs::reportDeviceLost`) — 여기서는 끝낼지 다시 만들지만 정한다.
         *          `Recreate` 정책도 다시 만들 수 없는 @p backend(`RHI::canRecreateAfterDeviceLost`)면 `Quit` 다. 다시 만드는 길은 개발 · 배포 공통이다(`GameModuleManager::applyPendingDeviceChange`).
         */
        [[nodiscard]] static optional<RHIDeviceLostPolicy> decideDeviceLostResponse( const IRHIDevice& device, RHIBackend backend, RHIDeviceLostPolicy policy );

        /**
         * @brief 게임 인스턴스가 끝나면(`Ended`) 렌더러 쪽 프로세스 수명 상태 가운데 앞 인스턴스의 것을 비웁니다(게임 인스턴스 수명의 짝 서브시스템이 넘긴다 — 언리얼 PIE 종료의 월드 정리 자리).
         * @details 감시 값이 읽는 누적 카운터(장치 다시 만들기 · 백엔드 교체 실패 · 렌더러의 누적 수)를 0 으로 돌린다. 새 인스턴스가 개발 지연 장치(`-gv_psoVariantDelayFrames`)를 켰으면
         *          머티리얼 변형 PSO 도 놓는다. 장치는 변형이 아직 없는 첫 실행을 흉내 내는데, 앞 인스턴스가 만든 변형이 남으면 대신 그리기가 일어나지 않는다.
         *          장치를 끈 실행(배포는 늘 끔)은 PSO 를 남긴다. 언리얼 PIE 도 PSO 캐시를 비우지 않는다.
         */
        void resetGameInstanceState( GameInstanceBoundary boundary );
        /** @brief 앞 인스턴스의 누적 카운터가 남았으면 그 이름입니다(단계 사이 누수 검사 `Subsystem::findGameInstanceState`). */
        [[nodiscard]] const utf8* findGameInstanceState() const;

    private:
        /**
         * @brief 디바이스 재생성 뒤 내렸던 단계(렌더러 · 렌더 스레드 · 라이브 셰이더 · 씬의 디바이스)를 다시 세웁니다. 모두 섰으면 true 입니다.
         * @param pOutTiming 주면 자원 다시 올리기 · 단계 다시 세우기에 든 시간을 한 줄로 받습니다(교체 로그).
         */
        [[nodiscard]] bool rebindSceneAfterDeviceRecreate( string* pOutTiming = nullptr );
        /**
         * @brief 주 창 크기가 바뀌었습니다 — 렌더 스레드를 쉬게 한 뒤 스왑체인 크기를 바꿉니다(창 스레드).
         * @details 창 · RHI · 렌더 스레드를 모두 가진 쪽의 일이다(언리얼 `FSceneViewport::ResizeFrame` · Godot RenderingServer 와 같은 자리). 호스트는 모른다.
         */
        void onMainWindowResize( uint32 width, uint32 height );
        /**
         * @brief 주 창의 수명 이벤트입니다 — 표면이 사라지기 전에 렌더 스레드가 받은 패킷을 끝내게 합니다(창 스레드).
         * @details 표면을 잃으면 렌더 스레드를 쉬게 한 뒤 스왑체인 · 표면을 놓고(`IRHIDevice::releaseSurface`), 돌아오면 새 표면으로 다시 짓는다(`restoreSurface`).
         *          앱 멈춤의 오디오 출력 닫기 · 입력 리셋은 앱 몫이다(`App::onAppLifecycle` → `AudioSubsystem::suspendOutput`).
         */
        void onMainWindowLifecycle( WindowLifecycleEvent event );
        /**
         * @brief 화면 출력 요청 @p gameRequest(패킷이 뜬 `-gv_displayOutput` · 사용자 설정)를 능력에 맞춰 적용하고 그 값을 돌려줍니다(게임 스레드, 패킷을 짓는 중).
         * @details 주 렌더러가 서지 않은 동안(`FrameRenderer::isReady` 가 거짓)은 SDR 로 적용한다. HDR 백버퍼에 내는 합성 · 인코딩이 렌더러에 있다.
         *          바뀐 요청만 스왑체인을 다시 만든다 — 렌더 스레드를 세운 뒤 `IRHIDevice::setBackBufferColorSpace`(창 크기 바뀜과 같은 길). 장치를 다시 만들면(백엔드 교체 · 분실) 새 장치는 SDR 이라 다시 적용한다.
         *          요청이 그대로여도 주 창의 모니터 세대(`GenericWindow::getMonitorGeneration` — 다른 모니터로 옮김 · OS 의 HDR 켜고 끔)가 바뀌면 능력을 다시 묻고 맞춘다.
         *          @p bForcedHDROutput(`-gv_forceHDROutput`, 배포는 늘 거짓)은 능력을 묻기 전에 장치에 넘긴다(`IRHIDevice::setForcedHDROutput`). 바뀌면 요청이 그대로여도 다시 맞춘다.
         */
        DisplayOutputDesc applyDisplayOutput( const DisplayOutputDesc& gameRequest, bool bForcedHDROutput );

    private:
        SubsystemCollection&    _startupScope;
        RHISubsystem&           _rhiSubsystem;
        FrameRendererSubsystem& _frameRendererSubsystem;
        RenderThreadSubsystem&  _renderThreadSubsystem;
        RHI*                    _pRHI;                         ///< `onStartupFinished` 가 잡는다(서지 않았으면 nullptr). 교체는 같은 RHI 객체의 디바이스만 바꾼다
        RenderThread*           _pRenderThread;                ///< 같다. 렌더 스레드 객체도 교체를 지나 그대로다
        FrameRenderer*          _pFrameRenderer;               ///< 프레임 패킷을 채울 때 빌려 쓴다
        RenderPacketBuilder*    _pPacketBuilder;               ///< 프레임 패킷을 채우는 GT 쪽 상태(씬 스냅샷 빌더 · 패킷 · 업로드 큐 · 추가 뷰 스케줄러)
        SceneSubsystem*         _pSceneManager;                ///< 활성 씬 · 미리보기 씬을 패킷에 싣는다
        UISubsystem*            _pUISystem;                    ///< 캔버스를 패킷에 싣는다
        FontSubsystem*          _pFontSubsystem;               ///< 캔버스가 글리프 캐시를 싣는다
        Subscription            _mainWindowResizeSubscription; ///< 주 창 크기 칸의 구독입니다(RHI 가 선 클라이언트만). `onShutdownBegin` 이 창보다 먼저 놓는다
        Subscription            _mainWindowLifecycleSubscription;
        RHIDeviceLostPolicy     _deviceLostPolicy;          ///< `onStartupFinished` 가 `EngineConfig::_deviceLostPolicy` 에서 읽는다
        RHIDeviceLostPolicy     _deviceLostPolicyOverride;  ///< `overrideDeviceLostPolicy` 가 덮은 값(`None` 이면 덮지 않았다 — 설정 값을 쓴다)
        DevCounter              _deviceRecreateCount;       ///< 잃은 장치를 다시 만들어 장면을 다시 묶은 횟수
        DevCounter              _failedBackendChangeCount;  ///< 요청한 백엔드로 장치를 세우지 못한 교체 횟수(`applyPendingBackendChange` 가 `Applied` 가 아니었다)
        uint8                   _bDeviceLostHandled    : 1; ///< 분실을 한 번 처리했다(로그 · 종료 요청을 프레임마다 되풀이하지 않는다)
        uint8                   _bDisplayOutputApplied : 1; ///< 지금 장치에 화면 출력 요청을 적용했다(장치를 다시 만들면 내린다)
        uint8                   _bForcedHDROutput      : 1; ///< 마지막으로 적용한 개발 강제 HDR 출력(`applyDisplayOutput`)
        uint32                  _displayMonitorGeneration;  ///< 마지막으로 적용한 때의 주 창 모니터 세대
        DisplayOutputDesc       _displayRequest;            ///< 마지막으로 적용한 요청(능력에 맞추기 전)
        DisplayOutputDesc       _appliedDisplayOutput;      ///< 마지막으로 적용한 값(능력에 맞춘 뒤)
    };

    /**
     * @class EngineRendererSubsystem
     * @brief `EngineRenderer` 를 멤버로 들고 기동 범위의 수명 짝을 맡는 서브시스템입니다. 기동이 그 멤버를 `IEngineRenderer` 로 건다(`SubsystemCollection::exposeMember`).
     */
    class SW_API EngineRendererSubsystem final : public Subsystem
    {
    public:
        static constexpr const utf8* kSubsystemName      = "EngineRenderer";
        static constexpr MemoryTag   kSubsystemMemoryTag = MemoryTag::RenderCPU;

        /** @brief 인자는 `EngineRenderer` 의 것입니다. */
        EngineRendererSubsystem( SubsystemCollection& startupScope, RHISubsystem& rhiSubsystem, FrameRendererSubsystem& frameRendererSubsystem, RenderThreadSubsystem& renderThreadSubsystem );

        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }
        SubsystemHostMask   getSubsystemHost() const override;
        /** @brief 받은 렌더 스레드 단계(그 아래 렌더러 · RHI)보다 늦게 서고 먼저 내린다 — 공장이 세 단계를 받아 든다(`EngineRegistrationList::findLifetimeMismatch`). */
        span<const utf8* const> getSubsystemDependencies() const override;

        /** @brief 공개할 엔진 렌더러입니다. */
        EngineRenderer& getEngineRenderer() { return _renderer; }

    private:
        EngineRenderer _renderer;
    };
} // namespace sw
