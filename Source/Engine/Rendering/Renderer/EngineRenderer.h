/**
 * @file EngineRenderer.h
 * @brief 엔진 루프의 렌더러 몫(프레임 패킷 제출 · 창 크기 · 백엔드 교체 · 캡처 종료)을 맡는 서브시스템입니다. `IEngineRenderer` 로 찾습니다.
 * @details 선언한 의존이 없습니다 — RHI 에 기대면 백엔드 교체(`shutdownDependents`)가 교체를 돌리는 자기를 내린다. 세 단계는 공장에서 빌리고 기동이 끝난 뒤에 읽습니다.
 *          전용 서버는 이 폴더를 짓지 않아 등록이 없고, 엔진 루프는 인터페이스가 없으면 건너뜁니다(docs/agents/CppStyle.md "Build configuration switches" 셋째 줄).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineScopeUtil.h"
#include "Engine/Rendering/Graphics/RHI/RHIInitResult.h"
#include "Engine/Rendering/Graphics/RHI/RHIWaitIdleReason.h"
#include "Engine/Rendering/Graphics/View/DisplayOutputDesc.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"

namespace sw
{
    struct FrameViewports;
    enum class RHIBackend : uint32;
    enum class RHIDeviceLostPolicy : uint8;
    enum class WindowLifecycleEvent : uint8;

    class FontSubsystem;
    class FrameRendererSubsystem;
    class IRHIDevice;
    class RenderThread;
    class RHISubsystem;
    class SceneSubsystem;
    class SubsystemCollection;
    class UISubsystem;

    /**
     * @class EngineRenderer
     * @brief `IEngineRenderer` 의 구현입니다. 수명은 `EngineRendererSubsystem` 이 맡는다(서브시스템과 창구를 함께 상속하지 않는다 — 린트 `cpp-style`).
     * @details 화면 출력과 장치 복구는 상태와 규칙을 함께 가진 안쪽 클래스(`DisplayOutput` · `DeviceRecovery`)가 맡고, 이 클래스는 프레임 제출 · 창 통보 · 장치에 매인 단계의 내리기와 다시 묶기를 맡는다.
     */
    class SW_API EngineRenderer final : public IEngineRenderer
    {
    public:
        /**
         * @class DisplayOutput
         * @brief 화면 출력(SDR · HDR10 · scRGB) 요청을 장치 · 모니터의 능력에 맞춰 적용하고 마지막 값을 듭니다. 게임 스레드에서만 부른다.
         */
        class SW_API DisplayOutput
        {
        public:
            DisplayOutput();

            /**
             * @brief 화면 출력 요청 @p gameRequest(패킷이 뜬 `-gv_displayOutput` · 사용자 설정)를 능력에 맞춰 적용하고 그 값을 돌려줍니다(패킷을 짓는 중).
             * @param bRendererReady 주 렌더러가 섰는지입니다. 서지 않은 동안(`FrameRenderer::isReady` 가 거짓)은 SDR 로 적용한다 — HDR 백버퍼에 내는 합성 · 인코딩이 렌더러에 있다.
             * @details 바뀐 요청만 스왑체인을 다시 만든다 — 렌더 스레드를 세운 뒤 `IRHIDevice::setBackBufferColorSpace`(창 크기 바뀜과 같은 길).
             *          요청이 그대로여도 주 창의 모니터 세대(`GenericWindow::getMonitorGeneration` — 다른 모니터로 옮김 · OS 의 HDR 켜고 끔)가 바뀌면 능력을 다시 묻고 맞춘다.
             *          개발 강제 HDR 출력(`RenderDiagnosticsPolicy::_bForcedHDROutput`, 배포는 늘 거짓)이 바뀌면 요청이 그대로여도 다시 맞춘다(스왑체인이 같은 정책 값을 직접 읽는다).
             */
            [[nodiscard]] DisplayOutputDesc apply( const DisplayOutputDesc& gameRequest, bool bRendererReady, IRHIDevice& device, RenderThread& renderThread );
            /** @brief 장치를 새로 세웠습니다(백엔드 교체 · 분실). 새 장치는 SDR 스왑체인으로 서므로 다음 `apply` 가 같은 요청도 다시 적용한다. */
            void reset() { _bApplied = SW_FALSE; }
            /** @brief 마지막 요청이 HDR 이었는데 백엔드 · 모니터가 받지 않아 SDR 로 떨어졌으면 true 입니다(감시 값 `Display.SDRFallback`). */
            [[nodiscard]] bool isFallenBackToSDR() const { return _request._colorSpace != RHIColorSpace::SRGBNonLinear && _applied._colorSpace == RHIColorSpace::SRGBNonLinear; }

        private:
            DisplayOutputDesc _request;              ///< 마지막으로 적용한 요청(능력에 맞추기 전)
            DisplayOutputDesc _applied;              ///< 마지막으로 적용한 값(능력에 맞춘 뒤)
            uint32            _monitorGeneration;    ///< 마지막으로 적용한 때의 주 창 모니터 세대
            uint8             _bApplied         : 1; ///< 지금 장치에 요청을 적용했다
            uint8             _bForcedHDROutput : 1; ///< 마지막으로 적용한 개발 강제 HDR 출력
        };

        /**
         * @class DeviceRecovery
         * @brief 장치 분실의 답(정책)과 장치 교체의 차례 · 결과 · 횟수를 듭니다. 단계의 몸통은 주인이 `Steps` 로 넘긴다. 게임 스레드에서만 부른다.
         */
        class SW_API DeviceRecovery
        {
        public:
            /** @brief 장치를 바꾸는 단계의 몸통입니다. `replaceDevice` 가 차례를 정해 부른다. */
            struct Steps
            {
                Delegate<void()>             _releaseDependents; ///< 옛 장치가 살아 있는 동안 장치에 매인 것을 놓는다
                Delegate<bool( RHIBackend )> _recreateDevice;    ///< 옛 장치를 거두고 그 백엔드로 새 장치를 세운다. 섰으면 true
                Delegate<bool()>             _rebindDependents;  ///< 새 장치에 놓았던 것을 다시 묶는다. 모두 묶었으면 true
            };

            DeviceRecovery();

            /** @brief 설정 값(`EngineConfig::_deviceLostPolicy`)을 받습니다. 정책은 짐작하지 않는다 — `None` 이면 기동을 오류로 끝낸다. 덮은 값(`overridePolicy`)은 지우지 않는다. */
            void applyConfiguredPolicy( RHIDeviceLostPolicy policy );
            /** @brief 설정 값 대신 @p policy 를 씁니다(`IEngineRenderer::overrideDeviceLostPolicy`). */
            void overridePolicy( RHIDeviceLostPolicy policy );
            /**
             * @brief 장치를 잃었으면 정책대로 한 번 답하고(다시 만들기 예약 또는 종료 요청) true 를 돌려줍니다. true 인 동안은 패킷을 내지 않는다.
             * @details 브레드크럼 보고는 손실을 처음 본 백엔드가 이미 했다(`GPUBreadcrumbs::reportDeviceLost`) — 여기서는 끝낼지 다시 만들지만 정한다.
             */
            [[nodiscard]] bool respondToDeviceLoss( RHI& rhi );
            /**
             * @brief 장치 분실에 대한 답입니다. 잃지 않았으면 비고, 잃었으면 지금 할 일(`Quit` 또는 `Recreate`)입니다.
             * @details `Recreate` 정책도 다시 만들 수 없는 @p backend(`RHI::canRecreateAfterDeviceLost`)면 `Quit` 다. 다시 만드는 길은 개발 · 배포 공통이다(`GameHostLoop::applyPendingDeviceChange`).
             */
            [[nodiscard]] static optional<RHIDeviceLostPolicy> decideResponse( const IRHIDevice& device, RHIBackend backend, RHIDeviceLostPolicy policy );
            /**
             * @brief 놓기 → @p requested 장치 → (못 세우면 @p previous 장치) → 다시 묶기 차례로 장치를 바꿉니다.
             * @details 놓기는 옛 장치가 살아 있을 때, 다시 묶기는 새 장치가 선 뒤에만 부른다. 두 백엔드 모두 서지 않으면 다시 묶지 않는다.
             * @param bRecreateLost 잃은 장치를 같은 백엔드로 다시 만드는 것이면 true 입니다(횟수를 따로 센다).
             */
            [[nodiscard]] BackendChangeResult replaceDevice( RHIBackend requested, RHIBackend previous, bool bRecreateLost, const Steps& steps );

            [[nodiscard]] const DevCounter& getDeviceRecreateCount() const { return _deviceRecreateCount; }
            [[nodiscard]] const DevCounter& getFailedBackendChangeCount() const { return _failedBackendChangeCount; }
            /** @brief 두 횟수를 0 으로 돌립니다(게임 인스턴스 경계). */
            void resetCounters();

        private:
            RHIDeviceLostPolicy _policy;       ///< 덮은 값이거나 설정 값(`None` 이면 아직 정하지 않았다)
            uint8               _bHandled : 1; ///< 분실에 답했다(로그 · 종료 요청을 프레임마다 되풀이하지 않는다). 새 장치가 서면 내린다
            SW_DEV_MEMBER( DevCounter )
            _deviceRecreateCount; ///< 잃은 장치를 다시 만들어 장면을 다시 묶은 횟수
            SW_DEV_MEMBER( DevCounter )
            _failedBackendChangeCount; ///< 요청한 백엔드로 장치를 세우지 못했거나 다시 묶지 못한 교체 횟수
        };

        /** @param startupScope 기동 범위입니다. 백엔드 교체가 그 컬렉션의 단계를 내리고 다시 세웁니다. 이 렌더러를 든 서브시스템의 주인이라 먼저 사라지지 않습니다. */
        EngineRenderer( SubsystemCollection& startupScope, RHISubsystem& rhiSubsystem, FrameRendererSubsystem& frameRendererSubsystem, RenderThread& renderThread );

        void                              onStartupFinished() override;
        void                              onShutdownBegin() override;
        [[nodiscard]] RHI*                findRHI() const override;
        [[nodiscard]] RHIInitResult       getRHIInitResult() const override;
        [[nodiscard]] const IRHIDevice*   findDevice() const override;
        [[nodiscard]] RenderThread*       findRenderThread() const override { return &_renderThread; }
        void                              flushSubmittedPackets() override;
        void                              waitRenderThreadIdle( RHIWaitIdleReason reason ) override;
        void                              submitFrame( RealSeconds renderDeltaTime, const FrameViewports& views, const ViewCameraProviderDelegate& sceneViewCameraProvider, FrameDrawMode drawMode ) override;
        void                              onGameStepEnded( Scene& activeScene ) override;
        [[nodiscard]] bool                hasPendingBackendChange() const override;
        [[nodiscard]] BackendChangeResult applyPendingBackendChange() override;
        void                              resetViewTargets() override;
        [[nodiscard]] uint32              countPendingCaptureJobs( const GameObjectManager* pManager ) const override;
        void                              overrideDeviceLostPolicy( RHIDeviceLostPolicy policy ) override;
        [[nodiscard]] const DevCounter&   getDeviceRecreateCount() const override { return _deviceRecovery.getDeviceRecreateCount(); }
        [[nodiscard]] const DevCounter&   getFailedBackendChangeCount() const override { return _deviceRecovery.getFailedBackendChangeCount(); }

        /** @brief 화면 출력의 마지막 요청과 적용한 값입니다. */
        [[nodiscard]] const DisplayOutput& getDisplayOutput() const { return _displayOutput; }

        /**
         * @brief 게임 인스턴스가 끝나면(`Ended`) 렌더러 쪽 프로세스 수명 상태 가운데 앞 인스턴스의 것을 비웁니다(`EngineRendererSubsystem` 이 경계에서 부른다 — 언리얼 PIE 종료의 월드 정리 자리).
         * @details 감시 값이 읽는 누적 카운터(장치 다시 만들기 · 백엔드 교체 실패 · 렌더러의 누적 수)를 0 으로 돌린다. 새 인스턴스가 개발 지연 장치(`RenderDiagnosticsPolicy::_psoVariantDelayFrames`)를 켰으면
         *          머티리얼 변형 PSO 도 놓는다. 장치는 변형이 아직 없는 첫 실행을 흉내 내는데, 앞 인스턴스가 만든 변형이 남으면 대신 그리기가 일어나지 않는다.
         *          장치를 끈 실행(배포는 늘 끔)은 PSO 를 남긴다. 언리얼 PIE 도 PSO 캐시를 비우지 않는다.
         */
        void resetGameInstanceState( GameInstanceBoundary boundary );
        /** @brief 앞 인스턴스의 누적 카운터가 남았으면 그 이름입니다(단계 사이 누수 검사 `Subsystem::findGameInstanceStateName`). */
        [[nodiscard]] const utf8* findGameInstanceStateName() const;

    private:
        /** @brief 지금 선 장치입니다. RHI 가 서지 않았거나 장치가 없으면(교체 실패) nullptr 입니다. */
        [[nodiscard]] IRHIDevice* findReadyDevice() const;
        /** @brief 장치에 매인 단계(씬의 디바이스 · 라이브 셰이더 · 렌더 스레드 · 렌더러)를 내리고 옛 장치의 GPU 를 비웁니다(`DeviceRecovery::Steps`). */
        void releaseDeviceDependents();
        /** @brief 새 장치에 자원을 다시 올리고 내렸던 단계를 다시 세웁니다. 모두 섰으면 true 입니다(`DeviceRecovery::Steps`). */
        [[nodiscard]] bool rebindDeviceDependents();
        /**
         * @brief 주 창 크기가 바뀌었습니다 — 렌더 스레드를 쉬게 한 뒤 스왑체인 크기를 바꿉니다(창 스레드).
         * @details 창 · RHI · 렌더 스레드를 모두 가진 쪽의 일이다(언리얼 `FSceneViewport::ResizeFrame` · Godot RenderingServer 와 같은 자리). 호스트는 모른다.
         */
        void onMainWindowResize( uint32 width, uint32 height );
        /**
         * @brief 주 창의 수명 이벤트입니다 — 표면이 사라지기 전에 렌더 스레드가 받은 패킷을 끝내게 합니다(창 스레드).
         * @details 표면을 잃으면 렌더 스레드를 쉬게 한 뒤 스왑체인 · 표면을 놓고(`IRHIDevice::releaseSurface`), 돌아오면 새 표면으로 다시 짓는다(`restoreSurface`).
         *          앱 멈춤의 오디오 출력 닫기 · 입력 리셋은 앱 몫이다(`App::onAppLifecycle` → `AudioSubsystem::OutputStream::suspend`).
         */
        void onMainWindowLifecycle( WindowLifecycleEvent event );
        /** @brief 주 렌더러와 화면 밖 렌더러의 트랜지언트 텍스처를 렌더 스레드에서 해제하고 끝날 때까지 기다립니다. 다음에 그리는 프레임이 다시 만든다. */
        void releaseTransientResources();

    private:
        SubsystemCollection&    _startupScope;
        RHISubsystem&           _rhiSubsystem;
        FrameRendererSubsystem& _frameRendererSubsystem;
        RenderThread&           _renderThread;   ///< 렌더 스레드 객체는 교체를 지나 그대로다. 시작하지 않았으면(헤드리스 · 실패) 붙어 있지 않다(`RenderThread::isAttached`)
        SceneSubsystem*         _pSceneManager;  ///< 활성 씬 · 미리보기 씬을 패킷에 싣는다
        UISubsystem*            _pUISubsystem;   ///< 캔버스를 패킷에 싣는다
        FontSubsystem*          _pFontSubsystem; ///< 캔버스가 글리프 캐시를 싣는다
        DisplayOutput           _displayOutput;
        DeviceRecovery          _deviceRecovery;
    };

    /**
     * @class EngineRendererSubsystem
     * @brief `EngineRenderer` 를 멤버로 들고 기동 범위의 수명 짝을 맡는 서브시스템입니다. 기동이 그 멤버를 `IEngineRenderer` 로 건다(`SubsystemCollection::exposeMember`).
     */
    class SW_API EngineRendererSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "EngineRenderer", MemoryTag::RenderCPU );
        SW_SUBSYSTEM_SLOT( EngineRendererSubsystem, Optional, ScopeOnly );
        static constexpr SubsystemHostMask        kSubsystemHost   = EngineSubsystemHost::kClient;             ///< 전용 서버는 만들지 않는다(등록 줄이 읽는다)
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 감시 값의 누적 카운터와 변형 PSO 다

        /** @brief 인자는 `EngineRenderer` 의 것입니다. */
        EngineRendererSubsystem( SubsystemCollection& startupScope, RHISubsystem& rhiSubsystem, FrameRendererSubsystem& frameRendererSubsystem, RenderThread& renderThread );

        void        resetGameInstanceState( GameInstanceBoundary boundary ) override { _renderer.resetGameInstanceState( boundary ); }
        const utf8* findGameInstanceStateName() const override { return _renderer.findGameInstanceStateName(); }

        /** @brief 공개할 엔진 렌더러입니다. */
        EngineRenderer& getEngineRenderer() { return _renderer; }

    private:
        EngineRenderer _renderer;
    };
} // namespace sw
