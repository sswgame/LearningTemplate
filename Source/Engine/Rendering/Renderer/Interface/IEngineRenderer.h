/**
 * @file IEngineRenderer.h
 * @brief 엔진 루프 · 호스트가 렌더러를 보는 유일한 창구입니다 — 구현은 렌더러 폴더(`EngineRenderer`)가 스스로 등록하고, 렌더러를 짓지 않는 구성(전용 서버)에는 없습니다.
 * @details 언리얼 `IRendererModule` · Godot `RenderingServer` 와 같은 자리입니다. 엔진 루프는 렌더러 형식을 하나도 알지 못하고 이 포인터가 nullptr 이면 그리는 일을 건너뜁니다.
 *          렌더러는 층 10, 이 헤더는 층 2(`Renderer/Interface` — `UI/Interface` · `Audio/Interface` 와 같은 층)라 렌더러가 이것을 구현하고 층 11(엔진 루프)이 부른다.
 *          렌더 스레드를 직접 다뤄야 하는 클라이언트 전용 호스트(App)만 `findRenderThread` 를 쓴다. 그래픽 형식(뷰 요청 · RHI 열거형)은 앞 선언 · 참조로만 받는다 — 층 2 는 Graphics(4)를 읽지 못한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class CameraComponent;
    class DevCounter;
    enum class FrameDrawMode : uint8;
    struct FrameViewports;
    class GameObjectManager;
    class IRHIDevice;
    class RHI;
    class RenderThread;
    enum class RHIDeviceLostPolicy : uint8;
    enum class RHIInitResult : uint8;
    enum class RHIWaitIdleReason : uint8;
    struct ScopedMemoryTag;

    /**
     * @brief 이번 프레임의 뷰 카메라를 반환합니다. 호스트의 뷰 요청(`FrameViewports`)과 렌더 창구(`IEngineRenderer`)가 함께 씁니다.
     * @details tick 안의 핫 리로드와 씬 전환이 GameObject 를 파괴할 수 있으므로,
     *          카메라는 미리 잡아 두지 않고 파괴 단계가 끝난 뒤 이 델리게이트로 조회합니다.
     */
    SW_DECLARE_DELEGATE( CameraComponent*, ViewCameraProviderDelegate, void );

    /**
     * @brief 예약된 장치 교체 · 다시 만들기(`IEngineRenderer::applyPendingBackendChange`)의 결과입니다. 장치를 쓸 수 있는지가 결과 안에 있다 — 부르는 쪽이 RHI 를 다시 묻지 않는다.
     * @details 게임 호스트 루프(`GameHostLoop::applyPendingDeviceChange`)가 이것으로 모듈을 다시 세울지, 끝낼지를 가른다.
     */
    ENUM()
    enum class BackendChangeResult : uint8
    {
        Applied,  ///< 요청한 장치가 섰고 장면을 다시 묶었다(예약이 없었어도 이것이다)
        Restored, ///< 요청한 백엔드로 장치를 만들지 못해 앞 백엔드로 되돌렸다 — 장치는 서 있고 장면도 다시 묶었다
        Failed,   ///< 쓸 장치가 없다(되돌리지도 못했거나, 새 장치에 장면을 다시 묶지 못했다) — 모듈을 다시 세우지 않고 끝낸다
    };

    /**
     * @class IEngineRenderer
     * @brief 프레임 제출 · 백엔드 교체 · 창 크기 · 캡처 준비를 렌더러에 맡기는 인터페이스입니다. 게임 스레드에서만 부릅니다.
     */
    class IEngineRenderer
    {
    public:
        virtual ~IEngineRenderer() = default;

        /** @brief 기동 단계가 끝났습니다(실패했어도 부른다) — 선 RHI · 렌더 스레드를 잡고 주 창 크기를 따라가기 시작합니다. */
        virtual void onStartupFinished() = 0;
        /** @brief 종료를 시작합니다 — 창과 RHI 가 내려가기 전에 창 구독을 놓습니다. */
        virtual void onShutdownBegin() = 0;

        /** @brief 선 RHI 입니다(디바이스가 있습니다). 서지 않았으면(헤드리스 · 실패) nullptr 입니다. */
        [[nodiscard]] virtual RHI* findRHI() const = 0;
        /** @brief RHI 기동 단계의 결과입니다. 돌지 않았으면 `NotStarted` 입니다. */
        [[nodiscard]] virtual RHIInitResult getRHIInitResult() const = 0;
        /** @brief 지금 그리는 RHI 장치입니다. 장치가 서기 전 · 잃은 뒤면 nullptr 입니다 — 렌더러 헤더 없이 장치를 읽는 쪽(메모리 스냅숏의 GPU 자원 표)이 쓴다. */
        [[nodiscard]] virtual const IRHIDevice* findDevice() const = 0;
        /** @brief 렌더 스레드입니다(서지 않았으면 nullptr). 클라이언트 호스트만 씁니다 — 형식은 앞으로 선언뿐이고 쓰는 쪽이 렌더러 헤더를 읽습니다. */
        [[nodiscard]] virtual RenderThread* findRenderThread() const = 0;

        /** @brief 렌더 스레드가 받은 패킷을 다 그릴 때까지 기다립니다(GPU 는 기다리지 않는다 — 언리얼 FlushRenderingCommands). */
        virtual void flushSubmittedPackets( const ScopedMemoryTag& memoryScope ) = 0;
        /** @brief 렌더 스레드와 GPU 를 쉬게 합니다(핫 리로드 · 종료 앞). */
        virtual void waitRenderThreadIdle( RHIWaitIdleReason reason ) = 0;

        /**
         * @brief 머티리얼을 올리고 렌더 프레임 패킷을 채워 렌더 스레드에 냅니다.
         * @param renderDeltaTime 실제 경과입니다(게임 시간 정지 · 배율과 무관). 추가 뷰 갱신 주기(`RenderViewScheduler`)가 이 시계로 돈다. 갱신 주기는 GPU 예산이라 실제 시간으로 센다.
         */
        virtual void submitFrame( const ScopedMemoryTag& memoryScope, RealSeconds renderDeltaTime, const FrameViewports& views, const ViewCameraProviderDelegate& sceneViewCameraProvider, FrameDrawMode drawMode ) = 0;

        /** @brief 장치 교체 · 다시 만들기가 예약돼 있으면 true 입니다(`gv_rhiBackend` 변경 · 장치 분실의 `Recreate`). 프레임 경계에서 묻는다. */
        [[nodiscard]] virtual bool hasPendingBackendChange() const = 0;
        /** @brief 예약된 장치 교체 · 다시 만들기를 수행합니다. 모듈 인스턴스는 부르는 쪽이 이미 내렸다(`GameHostLoop::applyPendingDeviceChange`). */
        [[nodiscard]] virtual BackendChangeResult applyPendingBackendChange() = 0;

        /**
         * @brief 렌더러의 뷰 대상(풀 · TAA · 노출 · 깊이 기록 · 지터 순번)을 모두 버립니다 — 다음 프레임은 새 프로세스처럼 기록 없이 그린다(`FrameRenderer::resetViewTargets`).
         * @details 시나리오 시작 프레임(`AutomationSessionSubsystem::onFrameBegin`)과 렌더 정착 대기에서 에셋 일이 처음 0 이 된 프레임(`holdForRenderStable`)이 부른다.
         *          앞 단계 · 로딩 프레임이 그린 기록이 사진을 그 프레임 수에 따라 바꾸지 않게 한다. 이미 낸 패킷을 끝낸 뒤 렌더 스레드가 다음 프레임 앞에서 버린다.
         */
        virtual void resetViewTargets() = 0;
        /** @brief 시나리오 실행의 사진 준비를 켭니다(`RenderThread::setScenarioCaptureEnabled`). */
        virtual void setScenarioCaptureEnabled( bool bEnabled ) = 0;
        /** @brief 그린 프레임 @p interval 개마다 하나만 내보냅니다(0 = 내보내지 않음 — 무인 실행, `RenderThread::setPresentInterval`). */
        virtual void setPresentInterval( uint32 interval ) = 0;
        /** @brief 씬 @p pManager 의 주 화면 캡처까지 남은 일 수입니다(`CaptureReadiness::countPendingJobs`). */
        [[nodiscard]] virtual uint32 countPendingCaptureJobs( const GameObjectManager* pManager ) const = 0;
        /**
         * @brief 장치 분실 정책을 설정 값(`EngineConfig::_deviceLostPolicy`) 대신 @p policy 로 덮습니다. 개발 구성의 시나리오 입구(`-gv_deviceLostPolicy` — 개발 도구의 `StartupFaultSwitchSubsystem`)만 부른다.
         * @details 기동 순서와 상관없이 이긴다 — 설정 읽기(`onStartupFinished`)는 덮은 값을 지우지 않는다. `None` 은 받지 않는다(덮지 않음은 부르지 않는 것이다).
         */
        virtual void overrideDeviceLostPolicy( RHIDeviceLostPolicy policy ) = 0;
        /** @brief 잃은 장치를 다시 만들어 장면을 다시 묶은 횟수입니다(`RHIDeviceLostPolicy::Recreate`). 감시 값 `Render.DeviceRecreateCount` 만 읽는 개발 전용 칸(배포는 0)이다. */
        [[nodiscard]] virtual const DevCounter& getDeviceRecreateCount() const = 0;
        /** @brief 요청한 백엔드로 장치를 만들지 못한 교체 횟수입니다(되돌렸든 못 했든 — `BackendChangeResult::Applied` 가 아닌 것). 감시 값 `RHI.SwapFailedCount`. */
        [[nodiscard]] virtual const DevCounter& getFailedBackendChangeCount() const = 0;
    };
} // namespace sw
