/**
 * @file RenderThread.h
 * @brief 패킷을 전용 렌더 스레드에서, 또는 부르는 스레드에서 바로(inline) 실행합니다.
 * @details start() 로 띄우면 워커가 그래픽스 컨텍스트를 가지고 GT 는 submit() 만 합니다.
 *          linkInline() 만 하면(start 없음) submit() 이 부르는 스레드에서 executeInline 합니다.
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/Queue/LockedSwapQueue.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Concurrency/condition_variable.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/array.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/RHI/RHIWaitIdleReason.h"
#include "Engine/Rendering/Renderer/Capture/ScreenshotWriter.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FrameRenderer;
    class IFrameCapture;
    class IRenderFrameValidator;
    class OffscreenSceneRenderers;
    class IRHICommandContext;
    class IRHIDevice;
    class PacketScreenshotClaim;
    class RHIUploadPhase;
    class Scene;

    /** @brief 렌더 스레드에서 실행할 일 하나입니다(`RenderThread::executeAndWait`). 디바이스는 그 스레드가 컨텍스트를 잡은 것입니다. */
    SW_DECLARE_DELEGATE( void, RenderCommandDelegate, IRHIDevice& );
    /** @brief 렌더 스레드가 프레젠트 직전과 직후에 부릅니다(`RenderThread::setPresentDelegate` · `setPostPresentDelegate`). 에디터 오버레이가 여기에 연결됩니다. */
    using PresentDelegate = Delegate<build::PresentInDev<void( IRHIDevice&, RenderFramePacket& )>>;
    /** @brief 렌더 스레드가 씬 렌더 뒤, 백버퍼 패스를 열기 전에 부릅니다(`RenderThread::setPrepareDelegate`). 그래프 기록 밖이라 업로드 토큰을 받는다(에디터 UI 의 그리기 목록). */
    using PrepareDelegate = Delegate<build::PresentInDev<void( const RHIUploadPhase&, RenderFramePacket& )>>;
    /** @brief 렌더 스레드가 프레임의 `beginFrame`(펜스 대기 자리) 바로 앞에서 부릅니다(`RenderThread::setBeginFrameDelegate`). 장치 손실 흉내 같은 개발 도구가 여기에 연결됩니다. */
    using BeginFrameDelegate = Delegate<build::PresentInDev<void( IRHIDevice& )>>;

    /**
     * @class RenderThread
     * @details RHI 그리기와 Present 를 워커(start)에서, 또는 submit() 안에서 바로 실행합니다.
     *          패킷을 실행하는 스레드에서 bindGraphicsContext 를 부릅니다.
     *          상태는 제 규칙을 가진 묶음이 나눠 든다: 게임 스레드와 주고받는 링(`PacketRing`) · 씬마다의 준비 표(`SceneReadinessTable`) · 붙은 렌더 쪽 객체(`Bindings`) · 사진(`ScreenshotWriter`).
     *          이 클래스에는 스레드의 수명과 프레임 단계의 순서만 남는다.
     */
    REFLECT( DevReflect )
    class SW_API RenderThread
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 렌더 스레드의 할당 태그입니다(스레드 첫 줄이 건다 — 어느 태그 아래에서 렌더 스레드를 띄우든 같은 용도다). */
        static constexpr MemoryTag kMemoryTag = MemoryTag::RenderCPU;

        /** @brief 지난 프레임에 씬 하나를 그린 그림에서 빠진 것의 수입니다(`findSceneReadiness`). */
        struct SceneReadiness
        {
            SceneKey _sceneKey{};
            uint32   _pendingCount{ 0 };  ///< 머티리얼 PSO 를 아직 만드는 중인 배치와 아직 읽는 중인 빛 파일(`RenderFramePacket::_pendingAssetCount`) — 기다리면 그려진다
            uint32   _buildingCount{ 0 }; ///< PSO 를 아직 만드는 중이다(`FrameRenderer::getLastBuildingPSOBatchCount`) — 직전 변형으로 대신 그린 것도 센다
            uint32   _failedCount{ 0 };   ///< 만들지 못해 버렸다 — 기다려도 그려지지 않는다. 렌더러가 프레임을 그리지 못했으면 1 이다
        };

        /** @brief 붙는 렌더 쪽 객체 셋입니다. 소유하지 않는다. 붙는 동안 바뀌지 않는다 — 하나씩 바꾸는 세터를 두지 않는다(렌더 스레드가 읽는 포인터를 다른 스레드가 덮는 모양을 쓸 수 없게). */
        struct Bindings
        {
            IRHIDevice*              _pDevice{ nullptr };
            FrameRenderer*           _pFrameRenderer{ nullptr };      ///< 패킷을 그리는 주 렌더러
            OffscreenSceneRenderers* _pOffscreenRenderers{ nullptr }; ///< 화면 밖 씬 렌더러(없으면 미리보기를 그리지 않는다). 소유는 `FrameRendererSubsystem`
        };

        /** @brief 아무것도 붙이지 않고 워커 없이 만듭니다. `attach` 로 붙입니다. */
        RenderThread();
        /** @brief 스레드를 멈추고 조인합니다. */
        ~RenderThread();

        /** @brief 복사를 금지합니다. */
        RenderThread( const RenderThread& ) = delete;
        /** @brief 대입을 금지합니다. */
        RenderThread& operator=( const RenderThread& ) = delete;

        /** @brief 워커를 멈춥니다. */
        void stop();
        /**
         * @brief 디바이스와 렌더러를 붙입니다. 전용 워커를 띄울지(`start`) 부르는 스레드에 붙일지(`linkInline`)는 `-gv_useRenderThread` 를 보고, 음수면 엔진 설정 `_render._bRenderThread` 를 봅니다.
         * @details 실행 중에 그 값이 바뀌면 `submit()` 이 모드를 그 자리에서 바꿉니다. 그래서 그 변수를 읽는 곳은 이 클래스뿐입니다.
         */
        [[nodiscard]] bool attach( const Bindings& bindings );
        /**
         * @brief 디바이스가 붙어 있으면(`attach` 뒤, `stop` 전) true 입니다. 거짓이면 패킷을 실행하는 쪽이 없다 — 시작하지 않은 헤드리스 실행이거나 백엔드 교체로 내려간 사이다.
         * @details 객체는 서브시스템과 함께 늘 있으므로 "렌더 스레드가 없다" 를 nullptr 이 아니라 이것으로 묻는다. 게임 스레드에서 부릅니다.
         */
        [[nodiscard]] bool isAttached() const { return _bindings._pDevice != nullptr; }

        /**
         * @brief 워커가 있으면 링에 넣고, 없으면 executeInline 합니다.
         * @details 패킷은 맞바꾸기로 들어갑니다. 호출하는 쪽의 패킷은 링에 있던 지난 패킷(저장소 포함)을 돌려받습니다.
         *          그래서 호출하는 쪽이 패킷 하나를 스크래치로 가지고 매 프레임 다시 채우면 프레임당 할당이 없습니다. 주의: 옮겨
         *          넣기(move)로 받으면 링 슬롯의 저장소가 프레임마다 버려집니다.
         */
        void submit( RenderFramePacket& packet );
        /** @brief 워커가 돌고 있으면 RT 큐가 빌 때까지 기다리고 디바이스 waitIdle 까지 합니다. 워커가 없으면 할 일이 없습니다. @p reason 은 디바이스 대기에 그대로 넘깁니다(`RHIWaitIdleReason`). */
        void waitIdle( RHIWaitIdleReason reason );
        /** @brief 렌더 스레드가 받은 패킷을 모두 끝낼 때까지 기다립니다(장치 대기는 하지 않습니다). 렌더 스레드 자신이 부르면 곧바로 돌아옵니다. */
        void pollPackets();
        /**
         * @brief @p command 를 렌더 스레드에서 실행하고 끝날 때까지 기다립니다(언리얼 `ENQUEUE_RENDER_COMMAND` + `FlushRenderingCommands`). 게임 스레드에서 부릅니다.
         * @details 받은 패킷을 먼저 끝낸 뒤 실행한다. 워커가 없으면(인라인 실행) 부른 스레드가 컨텍스트를 잡고 실행한다 — 그때는 그 스레드가 패킷을 실행하는 스레드다.
         *          렌더 쪽 객체(렌더러 · GPUScene · 머티리얼 프록시 · 디바이스 프레임)를 다른 스레드가 직접 만지지 않게 하는 길이다. 캡처(초상화 · 프로브 굽기)가 쓴다.
         *          예전에는 게임 스레드가 렌더 스레드를 세우고 컨텍스트를 빼앗아 직접 그렸다(`FrameRenderer::execute( scene )`) — 렌더 쪽 객체를 두 스레드가 만지는 모양이었다.
         * @return 실행했으면 true, 디바이스가 없거나 컨텍스트를 잡지 못했거나 멈추는 중이라 실행하지 못했으면 false 입니다(컨텍스트 실패 로그는 디바이스가 남긴다).
         */
        [[nodiscard]] bool executeAndWait( const RenderCommandDelegate& command );
        /**
         * @brief @p command 를 맡기고 기다리지 않습니다(어느 스레드에서나 — 언리얼 `ENQUEUE_RENDER_COMMAND` 를 flush 없이 쓰는 자리). 패킷을 실행하는 스레드가 다음 프레임을 기록하기 전에 맡긴 순서대로 실행합니다.
         * @details 렌더 쪽 객체(렌더러 · PSO 캐시 · 패스 자원)를 고치는 일을 게임 스레드가 렌더 스레드와 GPU 를 세우고(`waitIdle`) 직접 하지 않게 하는 길이다 — 옛 PSO · 트랜지언트는
         *          디바이스가 그것을 쓴 프레임의 GPU 완료 뒤로 미뤄 놓으므로(백엔드 해제 큐) 프레임 사이에 바꾸면 된다(셰이더 핫 리로드 · 파이프라인 바꾸기).
         *          명령이 잡은 객체는 다음 프레임까지 살아 있어야 한다. 멈춤(`stop`)이 남은 명령을 버리므로 렌더 스레드 단계보다 늦게 내려가는 서브시스템은 `this` 를 잡아도 된다.
         */
        void enqueueCommand( RenderCommandDelegate command );
        /**
         * @brief 지금까지 `enqueueCommand` 로 맡긴 명령이 모두 실행될 때까지 기다립니다(언리얼 `FlushRenderingCommands`). 게임 스레드에서, 명령이 잡은 객체를 내리기 직전에만 부릅니다.
         * @details 다음 패킷을 기다리지 않는다. 디바이스가 붙어 있지 않으면 할 일이 없다 — 멈춤(`stop`)이 남은 명령을 이미 버렸다.
         */
        void flushCommands();

        // 훅 세터 넷은 렌더 스레드가 받은 패킷을 모두 끝내기를 기다린 뒤(`pollPackets`) 패킷 실행 역할을 빌려 바꾼다. 패킷을 내는 쪽(게임 스레드)이 부르므로
        // 그동안 새 패킷이 들어오지 않는다 — 렌더 스레드가 훅을 부르는 중에 델리게이트를 덮는 일이 없다(언리얼도 렌더 스레드가 읽는 값은
        // `FlushRenderingCommands` 뒤나 렌더 명령으로만 바꾼다). 빈 델리게이트를 넘기면 훅을 뗀다 — 뗀 뒤에는 렌더 스레드가 그 훅의 주인을 다시 부르지 않는다.
        /**
         * @brief 씬 렌더 뒤, 백버퍼 패스를 열기 직전에 부를 훅을 정합니다 — 렌더 패스 밖이라 업로드(버퍼 · 텍스처 · bindless 등록)를 한다.
         * @details 열린 패스 안의 업로드는 Vulkan 이 패스를 닫아 그 뒤의 드로우를 버린다(전송 계약 3 — 업로드는 그리기 기록 전에). present 훅은 그리기만 한다.
         */
        void setPrepareDelegate( PrepareDelegate callback );
        /** @brief 씬 렌더 뒤, Present 전에 열린 백버퍼 패스 안에서 부를 훅을 정합니다(패킷을 실행하는 스레드에서 불립니다). 그리기만 한다 — 업로드는 `setPrepareDelegate` 의 훅이 한다. */
        void setPresentDelegate( PresentDelegate callback );
        /** @brief Present 뒤에 부를 훅을 정합니다(멀티 뷰포트와 플랫폼 창 처리용). */
        void setPostPresentDelegate( PresentDelegate callback );
        /** @brief 프레임의 `beginFrame` 바로 앞 훅을 겁니다(렌더 스레드가 부른다). */
        void setBeginFrameDelegate( BeginFrameDelegate callback );

        /** @brief 붙은 디바이스입니다(없으면 nullptr). 렌더 쪽 일은 이 디바이스로 `executeAndWait` 안에서 한다. */
        IRHIDevice* getDevice() const { return _bindings._pDevice; }
        /** @brief 패킷을 그리는 주 렌더러입니다(없으면 nullptr). 렌더 스레드 객체 — `executeAndWait` 의 명령 안에서만 만진다. */
        FrameRenderer* getFrameRenderer() const { return _bindings._pFrameRenderer; }
        /** @brief 화면 밖 씬 렌더러입니다(없으면 nullptr 이고 미리보기를 그리지 않는다). 소유는 `FrameRendererSubsystem`. 렌더 스레드 객체라 `executeAndWait` 의 명령 안에서만 만진다. */
        OffscreenSceneRenderers* getOffscreenRenderers() const { return _bindings._pOffscreenRenderers; }
        /**
         * @brief 지난 프레임에 씬 키 @p sceneKey(활성 씬 = 주 화면, 미리보기 씬)를 그린 렌더러가 그리지 못한 배치 묶음 수입니다. 만드는 중인 것과 실패한 것을 나눠 답합니다.
         * @details 지난 프레임에 그 씬을 그리지 않았으면 없음입니다. 어느 스레드에서 불러도 됩니다(캡처 준비 판정 `CaptureReadiness`).
         */
        [[nodiscard]] optional<SceneReadiness> findSceneReadiness( SceneKey sceneKey ) const { return _sceneReadiness.find( sceneKey ); }

        /** @brief 자동화 시나리오 동안 Present 캡처를 켜 둡니다(`<Screenshot>` 이 화면에 나간 이미지를 캡처합니다). 게임 스레드에서 부릅니다. */
        void setScenarioCaptureEnabled( bool bEnabled ) { _screenshotWriter.setScenarioCaptureEnabled( bEnabled ); }
        /**
         * @brief 그린 프레임 @p interval 개마다 하나만 화면에 내보냅니다(0 = 내보내지 않음 — 무인 시나리오, 언리얼 자동화의 `-RenderOffScreen` 자리 · 1 = 매 프레임 · N = 지켜보는 시나리오의 배속). 게임 스레드에서 부릅니다.
         * @details 그리기 · Present 캡처(사진은 캡처 사본에서 읽는다)는 매 프레임 그대로라 그림이 바뀌지 않고, 내보내기(DWM 합성 · VSync 대기)만 준다 — 편집기 체인 92 → 64 초(Release, 0).
         *          세는 쪽은 렌더 스레드다(게임 스레드가 프레임마다 켜고 끄면 한 프레임 늦게 도는 렌더 스레드와 어긋난다).
         */
        void setPresentInterval( uint32 interval ) { _presentInterval.store( interval, std::memory_order_release ); }

    private:
        /**
         * @brief 게임 스레드가 패킷과 기다릴 명령을 넣고 렌더 스레드가 꺼내는 링입니다. 잠금 · 조건 변수 · 멈춤 신호를 제가 들어 깨우기 순서가 이 클래스 안에서 끝납니다.
         * @details 넣는 쪽은 게임 스레드 하나, 꺼내는 쪽은 렌더 스레드 하나다. 닫으면(`close`) 기다리던 쪽이 모두 깨고, 꺼내는 쪽은 남은 패킷을 다 받은 뒤에야 끝을 본다.
         */
        class PacketRing
        {
        public:
            /** @brief 꺼낸 일 하나입니다. 둘 다 비었으면 링이 닫혔고 남은 패킷도 없다. */
            struct Job
            {
                RenderFramePacket*           _pPacket{ nullptr };
                const RenderCommandDelegate* _pCommand{ nullptr };
            };

            /** @brief 빈 링을 만듭니다. */
            PacketRing();

            /** @brief 닫힌 링을 다시 엽니다. 렌더 스레드를 띄우기 전에 부릅니다. */
            void open();
            /** @brief 링을 닫고 기다리는 쪽을 모두 깨웁니다. */
            void close();

            /** @brief (게임 스레드) 넣을 자리가 날 때까지 기다립니다. 닫혔으면 false 입니다. */
            [[nodiscard]] bool waitForFreeSlot();
            /** @brief (게임 스레드, `waitForFreeSlot` 뒤) @p packet 을 자리와 맞바꿔 넣고 렌더 스레드를 깨웁니다. */
            void push( RenderFramePacket& packet );
            /** @brief 넣은 패킷이 모두 끝나거나 링이 닫힐 때까지 기다립니다. */
            void waitUntilEmpty();
            /** @brief (게임 스레드) @p command 를 맡기고 끝날 때까지 기다립니다. 실행해 성공했으면 true, 닫히는 중이라 실행하지 못했으면 오류를 남기고 false 입니다. */
            [[nodiscard]] bool pushCommandAndWait( const RenderCommandDelegate& command );

            /** @brief (렌더 스레드) 다음 일을 기다려 받습니다. 명령은 받은 패킷을 모두 끝낸 뒤에 나온다 — 명령을 맡긴 게임 스레드가 그 앞에 낸 프레임이 먼저 그려진다. */
            [[nodiscard]] Job waitForJob();
            /** @brief (렌더 스레드) 받은 패킷을 끝냈습니다. 자리를 돌려주고 기다리는 쪽을 깨웁니다. */
            void completePacket();
            /** @brief (렌더 스레드) 받은 명령을 끝냈습니다. 멈출 때는 받지 않은 명령에도 false 로 불러 기다리는 쪽을 깨웁니다. */
            void completeCommand( bool bSucceeded );

        private:
            static constexpr uint32 kCapacity{ constant::render::kRenderFrameQueueDepth };
            // 게임 스레드와 렌더 스레드가 이 링을 동시에 만진다. 그래서 레이스 탐지기가 붙은
            // sw::array 대신 C 배열로 둔다. 이유는 Core/Container/array.h 머리말에 있다.
            RenderFramePacket _arrRingBuffer[kCapacity];
            atomic<uint32>    _head; ///< 생산자(GT)가 쓴다.
            atomic<uint32>    _tail; ///< 소비자(RT)가 쓴다.
            StopSource        _stop; ///< 렌더 스레드를 멈추라는 신호(다시 열면 새 원천으로 바꾼다)

            mutex              _mutex;
            condition_variable _cvProduce;
            condition_variable _cvConsume;
            condition_variable _cvIdle;
            /// @brief `pushCommandAndWait` 가 맡긴 명령입니다(받은 패킷을 끝낸 뒤 실행한다). 실행이 끝나면 비우고 `_cvIdle` 로 알린다. 맡기는 쪽은 게임 스레드 하나다.
            const RenderCommandDelegate* _pPendingCommand SW_GUARDED_BY( _mutex );
            uint8                                         _bCommandSucceeded : 1 SW_GUARDED_BY( _mutex );
        };

        /** @brief 지난 프레임에 그린 씬(주 화면 + 미리보기)마다 그리지 못한 배치 수의 표입니다. 렌더 스레드가 프레임마다 통째로 바꾸고 아무 스레드나 읽습니다. */
        class SceneReadinessTable
        {
        public:
            static constexpr uint32 kCapacity{ 1 + kMaxPreviewSceneView };

            /** @brief 빈 표를 만듭니다. */
            SceneReadinessTable();

            /** @brief 표를 @p arrReadiness 의 앞 @p count 줄로 바꿉니다. */
            void replace( const array<SceneReadiness, kCapacity>& arrReadiness, uint32 count );
            /** @brief 씬 키 @p sceneKey 의 줄입니다. 지난 프레임에 그 씬을 그리지 않았으면 없음입니다. */
            [[nodiscard]] optional<SceneReadiness> find( SceneKey sceneKey ) const;

        private:
            mutable mutex                                       _mutex;
            array<SceneReadiness, kCapacity> _arrSceneReadiness SW_GUARDED_BY( _mutex );
            uint32 _count                                       SW_GUARDED_BY( _mutex ); ///< `_arrSceneReadiness` 에 쓴 줄 수
        };

        /** @brief 렌더 스레드 루프입니다. 패킷을 꺼내 executePacket 합니다. */
        void threadMain();
        /** @brief 패킷을 실행하고, 중단되더라도 postPresent 훅이 호출되도록 보장합니다. 패킷 실행 역할(`_packetThread`)의 진입점입니다. */
        void executePacket( RenderFramePacket& packet );
        /** @brief 지금 스레드(패킷을 실행하는 스레드)에서 명령 하나를 실행합니다. 패킷처럼 컨텍스트를 잡고 끝나면 놓습니다. */
        [[nodiscard]] bool runCommand( const RenderCommandDelegate& command );
        /** @brief 실행 스레드가 잡은 컨텍스트를 놓습니다(패킷 · 명령 하나가 끝날 때). */
        void releaseContextAfterJob();
        /** @brief 멈출 때 붙은 객체를 놓습니다 — 남은 렌더 타깃 읽기 · 맡긴 명령을 버리고 디바이스 · 렌더러 포인터와 컨텍스트 표시를 비운다. */
        void releaseBoundObjects();
        /** @brief 훅 세터 넷의 몸통입니다 — 받은 패킷을 다 끝낸 뒤 패킷 실행 역할을 빌려 @p pSlot 의 훅을 바꾼다. */
        template <typename TSlot, typename TDelegate>
        void replaceDelegate( TSlot* pSlot, TDelegate callback );
        /**
         * @brief 씬 렌더부터 present 훅, Present 까지의 프레임 본문입니다.
         * @details 남은 본문은 프레임 단계의 순서(컨텍스트 → beginFrame → 게임 뷰 → 미리보기 → 백버퍼 → 훅 → Present → 촬영)가 곧 의미라 더 나누지 않는다.
         * @param screenshot 패킷이 실은 사진입니다. 워커에 넘기면 비고, 남기면 부른 쪽(`executePacket`)을 나갈 때 "쓰지 못함" 으로 알린다.
         * @return 프레임을 실제로 그렸으면 true 이고, 유효하지 않은 패킷이나 리소스라 건너뛰었으면 false 입니다.
         */
        [[nodiscard]] bool executeFrameBody( RenderFramePacket& packet, PacketScreenshotClaim& screenshot ) SW_REQUIRES_LOCK( _packetThread );
        /** @brief 그리지 않는 패킷(`FrameDrawMode::SimulationOnly`)의 본문입니다 — 컨텍스트 → beginFrame → 상태 받기(`FrameRenderer::executePacketWithoutDrawing`) → Present 없는 endFrame. 늘 false(그리지 않았다)입니다. */
        [[nodiscard]] bool executeSimulationOnlyBody( RenderFramePacket& packet ) SW_REQUIRES_LOCK( _packetThread );
        /** @brief (패킷을 실행하는 스레드, 기록 전) `enqueueCommand` 로 맡긴 명령을 맡긴 순서대로 실행하고, 앞단이 선 패스 PSO 를 갈아 끼웁니다(`FrameRenderer::updatePassPSOChanges`). */
        void runQueuedCommands() SW_REQUIRES_LOCK( _packetThread );
        /**
         * @brief 에디터 미리보기 씬마다 자기 타깃을 열고 그린 뒤 읽기 상태로 둡니다. 렌더러가 준비 전이거나 프레임 스트림이 없으면 건너뜁니다.
         * @details 그린 뒤 씬마다(주 화면 = 활성 씬 키, @p bMainDrew 면) 빠뜨린 배치 수를 표에 다시 쓴다(`findSceneReadiness`).
         */
        void drawScenePreviews( RenderFramePacket& packet, IRHICommandContext* pFrameStream, bool bMainDrew );
        /** @brief 아직 끝나지 않은 렌더 타깃 읽기를 버립니다(백엔드 교체 · 정지 전에 — 티켓이 팩토리보다 오래 살지 않게). */
        void discardPendingRenderTargetRead();
        /** @brief 주 렌더러의 개발 검사 셋입니다(렌더 타깃 창 읽기 · 픽셀 덤프). 개발 도구가 없는 구성 · 렌더러가 없으면 nullptr 입니다. */
        [[nodiscard]] IRenderFrameValidator* findDebugChecks() const;
        /** @brief 주 렌더러의 캡처입니다(사진 · 되읽기). 개발 도구가 없는 구성 · 렌더러가 없으면 nullptr 입니다. */
        [[nodiscard]] IFrameCapture* findCapture() const;
        /** @brief 지금 스레드에 그래픽스 컨텍스트가 있는지 확인합니다. 없으면 붙입니다. */
        [[nodiscard]] bool ensureContextOnCurrentThread();
        /** @brief `IRHIDevice::setRenderThreadFlush` 에 설정하는 함수입니다(`pContext` 는 이 객체입니다). */
        static void pollPacketsThunk( void* pContext );
        /**
         * @brief 워커 없이 디바이스와 렌더러를 붙입니다(GT 에서 바로 실행합니다).
         * @details submit() 이 부르는 스레드에서 executePacket 합니다.
         */
        [[nodiscard]] bool linkInline( const Bindings& bindings );
        /** @brief 호출한 스레드에서 패킷 하나를 처리합니다. */
        FUNCTION( TestCallable )
        void executeInline( RenderFramePacket& packet );
        /**
         * @brief 전용 워커를 띄웁니다. bindGraphicsContext 는 그 스레드에서 실행됩니다.
         * @details 장치가 만든 스레드 밖에서 쓸 수 없으면(`RHICapabilities::_bDedicatedRenderThread` 거짓, WebGPU) 오류를 남기고 false 입니다. 붙은 상태는 바꾸지 않는다.
         */
        FUNCTION( TestCallable )
        bool start( const Bindings& bindings );

    private:
        Bindings                _bindings;
        RenderFramePacketDeltas _pendingDeltas; ///< 받은 패킷들의 차분을 통째로 옮겨 쌓은 것 — 쓰는 쪽이 쓸 수 있는 프레임에 꺼낸다(그리지 않은 패킷의 차분도 잃지 않는다)
        /// @brief 패킷을 실행하는 스레드의 역할입니다(전용 워커면 그 스레드, 인라인이면 부른 스레드). 훅은 이 역할 아래에 있고 세터는 렌더 스레드를 비운 뒤 빌린다.
        SW_DEV_MEMBER( ThreadRole )
        _packetThread;
        SW_DEV_MEMBER( PrepareDelegate )
        _prepareDelegate SW_GUARDED_BY( _packetThread );
        SW_DEV_MEMBER( PresentDelegate )
        _presentDelegate SW_GUARDED_BY( _packetThread );
        SW_DEV_MEMBER( PresentDelegate )
        _postPresentDelegate SW_GUARDED_BY( _packetThread );
        SW_DEV_MEMBER( BeginFrameDelegate )
        _beginFrameDelegate SW_GUARDED_BY( _packetThread );
        sw::thread          _thread;
        PROPERTY( NoSave )
        atomic<bool> _bRunning;
        atomic<bool> _bContextBound; ///< 지금 실행 스레드에서 bindGraphicsContext 가 성공했는지 나타냅니다.
        /// @brief 직전 프레임에 디바이스로 전달한 제출 정책입니다. 바뀔 때만 로그를 남기려고 둡니다.
        uint8                                  _bLastImmediateSubmit : 1;
        uint8                                  _bConfiguredWorker    : 1; ///< 엔진 설정 `_render._bRenderThread` 를 `attach` 때 받은 값(`-gv_useRenderThread` 가 음수일 때 따른다)
        uint32                                 _budgetFrameCounter;       ///< 드라이버 GPU 메모리 값을 몇 프레임마다 물을지 센다(`kBudgetRefreshFrames`).
        atomic<uint32>                         _presentInterval;          ///< 그린 프레임 몇 개마다 하나를 내보내는가(`setPresentInterval` — 0 = 내보내지 않음)
        uint32                                 _presentFrameCounter;      ///< 내보내기 간격을 세는 렌더 스레드의 그린 프레임 수
        SceneReadinessTable                    _sceneReadiness;
        ScreenshotWriter                       _screenshotWriter;
        PacketRing                             _packetRing;
        LockedSwapQueue<RenderCommandDelegate> _queuedCommand; ///< `enqueueCommand` 가 맡긴 명령(다음 프레임 기록 전에 비운다)

        /// @brief 드라이버 GPU 메모리 값(`IRHIDevice::refreshGPUMemoryBudget`)을 묻는 간격입니다. DXGI 질의는 커널을 거치므로 프레임마다 묻지 않습니다.
        static constexpr uint32 kBudgetRefreshFrames{ 30 };

        SW_SUBSYSTEM_SLOT( RenderThread, Optional, HostOnly ); // 에디터의 반사 프로브 굽기가 렌더 스레드에 찍기를 맡긴다
    };
} // namespace sw
