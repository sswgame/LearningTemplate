/**
 * @file RenderDebugRegistrySubsystem.h
 * @brief 렌더링 런타임 디버그의 우편함입니다 — UI(에디터 렌더 디버거 창 · 개발 명령 · HUD)가 요청하고 렌더 스레드가 프레임 경계에서 처리해 값으로 공개합니다.
 * @details 여섯을 나른다: 렌더 그래프 사본(`RenderGraphSnapshot`), 프레임 디버거(멈춤 지점 설정 · 드로우 기록 — 유니티 Frame Debugger), 프레임 통계(드로우 · 삼각형 상한),
 *          그래프 밖 버퍼 읽기(`RenderGraphImportedResourceTable` 등록분 — `RenderBufferInspector` 가 렌더 쪽에서 읽는다), 메시 정점 대조 요청(`MeshVertexCheck`), 패스 출력 NaN 감시의 누계(`GPUNanCheck`). `RenderTargetRegistrySubsystem` 와 같은 꼴이다: 값만 복사해 넘기고
 *          공개 번호(`get…Serial`)로 다시 읽을지 안다. 렌더러는 호스트(`FrameRenderer::Dependencies::_pRenderDebug`)로만 이것을 받아 화면 밖 렌더러는 기록하지 않는다.
 *          렌더러 쪽 훅은 배포 구성(`SW_SHIPPING`)에서 빠진다 — 그때 이 객체는 아무도 채우지 않는다.
 *          요청을 처리하는 렌더 스레드 검사(정점 대조 · RHI 계약 · 버퍼 보기)는 개발 도구(`Dev/Tools/Client/Render`)가 `IRenderDebugHook` 로 붙인다. 배포 구성은 그 코드를 짓지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Subsystem/ToolState.h"

#include "Engine/Rendering/Renderer/Diagnostics/FrameDebugDrawEvent.h"
#include "Engine/Rendering/Renderer/Diagnostics/RenderBufferEntry.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphSnapshot.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RenderGraphImportedResourceTable;
    class GPUScene;
    class IRHICommandList;
    class IRHIDevice;
    class RenderDebugRegistrySubsystem;
    class RenderTargetRegistrySubsystem;
    struct RenderTargetInfo;
    class RenderPSOCache;
    class ShaderBindingLayout;
    class TransientAttachmentPool;
    struct ComputePipeline;
    struct RenderGraphExecutionContext;
    struct RenderGraphPassDesc;
    struct RHICompiledGraphicsStages;
    enum class ShaderScalarType : uint8;

    /**
     * @class IRenderDebugHook
     * @brief 렌더 스레드의 개발 검사(패스 출력 NaN 감시, 주 렌더러는 우편함 요청의 메시 정점 대조 · RHI 계약 · 그래프 밖 버퍼 읽기)를 실행기에 붙이는 창구입니다.
     * @details 구현은 개발 도구(`Dev/Tools/Client/Render`)가 정적 등록자(`AutoRegister`)로 만들기 함수를 건다. 배포 구성 · 전용 서버는 그 소스를 짓지 않아 `create` 가 nullptr 이고,
     *          실행기는 아무것도 부르지 않는다. 실행기 하나가 하나를 만들어 든다(장치 자원을 렌더러 수명에 맞춘다). 언리얼 Gameplay Debugger 처럼 디버그 구현이 따로 된 모듈에 있다.
     */
    class SW_API IRenderDebugHook
    {
    public:
        virtual ~IRenderDebugHook() = default;

        /** @brief 프레임 업로드 단계 바로 뒤(렌더 패스 · 병렬 기록 밖)입니다. 정점 대조 · RHI 계약 검사가 요청을 꺼내 @p cmd 에 기록한다. */
        virtual void recordAfterFrameUploads( IRHICommandList& cmd, IRHIDevice& device, const GPUScene& scene, RenderDebugRegistrySubsystem& registry ) = 0;
        /** @brief 모든 뷰를 낸 뒤, 비동기 컴퓨트를 조인한 다음의 프레임 끝입니다. 버퍼 보기가 프레임 그래프가 둔 접근에서 읽고 되돌린다. */
        virtual void recordAfterFrameGraph( IRHICommandList& cmd, IRHIDevice* pDevice, const RenderGraphImportedResourceTable& table, const RenderGraphExecutionContext& context, RenderPSOCache& psoCache,
                                            RenderDebugRegistrySubsystem& registry ) = 0;
        /**
         * @brief 패스 출력 NaN · Inf 감시(`-gv_nanCheck`, 언리얼 `r.CheckNaN`)의 카운터 · 되읽기를 만듭니다(렌더러가 장치 자원을 만들 때와 정책이 바뀔 때). 정책이 끄면 만든 것을 놓고 true 다.
         * @return 켜졌고 쓸 수 있는 백엔드인데 만들지 못하면 false 입니다(이유는 로그).
         */
        [[nodiscard]] virtual bool initializeNanCheck( IRHIDevice* pDevice ) = 0;
        /** @brief NaN 감시가 켜져 카운터가 갖춰졌는가. */
        [[nodiscard]] virtual bool isNanCheckActive() const = 0;
        /** @brief 그래프가 끝난 뒤 @p listPass 의 부동소수 컬러 출력(@p pool 의 첨부)을 @p pipeline(`NanCheck`)으로 훑고 카운터 되읽기를 요청합니다. 자기 명령 리스트로 낸다. */
        virtual void recordNanCheck( IRHIDevice& device, const vector<RenderGraphPassDesc>& listPass, const TransientAttachmentPool& pool, const ComputePipeline& pipeline ) = 0;
        /** @brief 도착한 NaN 카운터 사본을 읽어 늘어난 출력을 로그로 냅니다(프레임 그래프 앞). */
        virtual void pollNanCheck() = 0;
        /**
         * @brief 주 시점 첨부 목록을 렌더 타깃 창 우편함(@p registry)에 싣습니다 — 패스의 생산자 · 소비자 · 수명을 붙이고 이름순으로 정렬한다. 첨부를 만들거나 다시 가리킬 때만 부른다.
         * @param presented 화면에 나가는 첨부(꺼진 효과의 출력이면 그 원본으로 푼 이름)
         * @param listExtraTarget 패스가 아닌 그래프 밖 출력(HDR 표시 인코딩의 장면 · UI RT) — 그대로 싣는다
         */
        virtual void publishRenderTargets( RenderTargetRegistrySubsystem& registry, const TransientAttachmentPool& pool, const vector<RenderGraphPassDesc>& listPass, const hashed_string& presented,
                                           vector<RenderTargetInfo> listExtraTarget ) = 0;
        /**
         * @brief 렌더 스레드 프레임 끝(endFrame 뒤 — 그 프레임이 그린 내용이 들어 있다)입니다. 렌더 타깃 창의 CPU 읽기 요청과 `gpu.inspect` 의 첨부 값 덤프를 처리한다.
         * @details 렌더 타깃 읽기는 기다리지 않는 전송(다음 프레임들이 폴링), 픽셀 덤프는 개발 명령 한 번에 한 번 GPU 를 기다린다.
         */
        virtual void serviceAfterFrameEnd( IRHIDevice& device ) = 0;
        /** @brief 진행 중인 렌더 타깃 읽기의 전송 티켓을 버립니다 — 장치보다 오래 살지 않게 렌더 스레드를 멈출 때 부른다. */
        virtual void discardRenderTargetRead() = 0;
        /** @brief 장치 자원을 놓습니다(렌더러가 장치 자원을 놓을 때). 여러 번 불러도 된다. */
        virtual void release( IRHIDevice* pDevice ) = 0;

        /** @brief 만드는 함수입니다(등록 칸에 거는 값). */
        using Factory = unique_ptr<IRenderDebugHook> ( * )();
        /** @brief 걸린 만들기 함수로 하나 만듭니다. 걸린 것이 없으면(배포 · 전용 서버) nullptr 입니다. */
        [[nodiscard]] static unique_ptr<IRenderDebugHook> create();

        /** @struct AutoRegister @brief 개발 도구가 정적 객체로 만들기 함수를 겁니다 — 공통 틀 `StaticAutoRegister` 라 건 이미지가 내려가면 뗀다. */
        SW_DEFINE_STATIC_AUTO_REGISTER( AutoRegister, Factory, &IRenderDebugHook::subscribe );

    private:
        /** @brief 만들기 함수를 걸고 그 걸기를 소유하는 구독을 돌려줍니다(정적 등록자가 든다). 이미 다른 것이 걸려 있으면 공용 거절 로그를 남기고 빈 구독입니다(이미지에 하나다). */
        [[nodiscard]] static Subscription subscribe( Factory factory );
    };

    /**
     * @class RenderDebugRegistrySubsystem
     * @brief 파일 머리말 참고. 요청 · 설정은 아무 스레드, `take…` · `publish…` · `beginFrame` · `recordDraw` · `endFrame` 은 렌더 스레드입니다.
     */
    REFLECT( DevReflect )
    class SW_API RenderDebugRegistrySubsystem : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        SW_SUBSYSTEM_NAME( "RenderDebugRegistrySubsystem", MemoryTag::RenderCPU );
        /** @brief HUD 가 통계를 한 번 원하면 렌더러가 이만큼의 프레임 동안 센다(HUD 는 4 Hz 로 다시 원한다). */
        static constexpr uint32 kStatsWantedFrames = 60;

        RenderDebugRegistrySubsystem()                                                 = default;
        ~RenderDebugRegistrySubsystem() override                                       = default;
        RenderDebugRegistrySubsystem( const RenderDebugRegistrySubsystem& )            = delete;
        RenderDebugRegistrySubsystem& operator=( const RenderDebugRegistrySubsystem& ) = delete;

        /** @brief 아무 스레드가 켜고(`request`) 렌더 스레드가 다음 프레임에 한 번 꺼내는(`take`) 요청 하나입니다. 여러 번 켜도 한 번 처리한다. */
        class RequestFlag
        {
        public:
            void request() { _bRequested.store( SW_TRUE, std::memory_order_release ); }
            /** @brief 요청이 있으면 꺼내고 true 입니다(렌더 스레드). */
            [[nodiscard]] bool take() { return _bRequested.exchange( SW_FALSE, std::memory_order_acq_rel ) != SW_FALSE; }

        private:
            atomic<uint8> _bRequested{ SW_FALSE };
        };

        /**
         * @brief RHI 계약 검사의 요청 하나입니다 — `RequestFlag` 와 같되 게임 스레드가 컴파일한 검사 셰이더를 싣는다(렌더 스레드는 PSO 만 만든다).
         * @details 꺼내기 전에 다시 요청하면 새것으로 바뀐다. 렌더 스레드가 프레임마다 묻는 자리라 잠금 대신 포인터를 맞바꾼다.
         */
        class SW_API RHIContractCheckRequest
        {
        public:
            RHIContractCheckRequest() = default;
            ~RHIContractCheckRequest();
            RHIContractCheckRequest( const RHIContractCheckRequest& )            = delete;
            RHIContractCheckRequest& operator=( const RHIContractCheckRequest& ) = delete;

            void request( unique_ptr<RHICompiledGraphicsStages> stages );
            /** @brief 요청이 있으면 실린 스테이지를 꺼냅니다. 없으면 nullptr 입니다(렌더 스레드). */
            [[nodiscard]] unique_ptr<RHICompiledGraphicsStages> take();

        private:
            atomic<RHICompiledGraphicsStages*> _pStages{ nullptr }; ///< 소유한다(`take` · 소멸자가 놓는다)
        };

        // ------------------------------------------------------------------------------
        // 1) 렌더 그래프 사본
        // ------------------------------------------------------------------------------
        /** @brief 다음 프레임에 그래프 사본을 만들어 달라는 요청입니다. */
        RequestFlag& getGraphCaptureRequest() { return _graphCaptureRequest; }
        /** @brief 사본을 공개합니다(렌더 스레드). */
        void publishGraphs( vector<RenderGraphSnapshot> listGraph );
        /** @brief 공개할 때마다 느는 번호입니다(0 이면 아직 없다). */
        uint64 getGraphSerial() const { return _graphSerial.load( std::memory_order_acquire ); }
        /** @brief 공개한 사본을 복사합니다. */
        void copyGraphs( vector<RenderGraphSnapshot>& outList ) const;

        // ------------------------------------------------------------------------------
        // 2) 프레임 디버거 · 프레임 통계
        // ------------------------------------------------------------------------------
        /** @brief 멈춤 지점을 정합니다(다음 프레임부터). */
        void setFrameDebugger( const FrameDebuggerSettings& settings );
        /** @brief 지금 멈춤 지점의 사본입니다. */
        FrameDebuggerSettings getFrameDebugger() const;
        /** @brief 드로우 기록을 공개할 때마다 느는 번호입니다. */
        uint64 getDrawEventSerial() const { return _drawEventSerial.load( std::memory_order_acquire ); }
        /** @brief 마지막으로 공개한 한 프레임의 드로우 기록을 복사합니다(패스 실행 순서 · 패스 안 번호 순). */
        void copyDrawEvents( vector<FrameDebugDrawEvent>& outList ) const;
        /** @brief 통계를 원합니다 — 렌더러가 `kStatsWantedFrames` 프레임 동안 센다. */
        void requestStats() { _statsWantedFrames.store( kStatsWantedFrames, std::memory_order_release ); }
        /** @brief 마지막으로 공개한 통계입니다. */
        RenderFrameStats getStats() const;

        /**
         * @brief 프레임을 시작합니다(렌더 스레드, 주 시점의 씬 기록 앞). @p listPassOrder 는 주 시점 뷰 그래프의 실행 순서다 — 멈춤 패스 뒤의 패스를 가른다.
         * @details 설정을 이 프레임의 사본으로 옮기고 패스마다의 드로우 번호를 비운다. 기록할 일이 없으면(꺼짐 · 통계를 원하지 않음) `isRecording` 이 거짓이다.
         */
        void beginFrame( const vector<hashed_string>& listPassOrder );
        /** @brief 이 프레임에 드로우를 기록하는가(렌더 스레드). 거짓이면 `recordDraw` 를 부를 까닭이 없다. */
        bool isRecording() const { return _bRecording.load( std::memory_order_relaxed ) != SW_FALSE; }
        /**
         * @brief 주 시점 씬 드로우 하나를 기록하고 그려도 되는지 답합니다(렌더 스레드 — 병렬 기록 워커에서도 부른다. 패스 하나는 한 스레드가 기록한다).
         * @return 멈춤 지점 뒤면 false — 부르는 쪽은 그 드로우를 내지 않는다.
         */
        [[nodiscard]] bool recordDraw( const hashed_string& passName, uint64 pso, const ShaderBindingLayout* pLayout, uint32 indexCount, uint32 groupCount, uint64 triangleCount );
        /**
         * @brief 낸 드로우의 배치 하나를 메시별 · 머티리얼별 합에 더합니다(멀티 드로우는 배치마다 메시가 달라 배치마다 부른다).
         * @param meshHash 원본 에셋 id 의 해시(코드로 만든 메시는 0)
         */
        void recordBatch( uint64 meshHash, string_view meshName, string_view materialName, uint64 triangleCount );
        /** @brief 새 멀티 드로우가 시작된 까닭 하나를 셉니다(`None` 은 세지 않는다). */
        void recordGroupBreak( DrawGroupBreak reason );
        /** @brief 이 프레임에 주 시점이 그리는 그림자 뷰 수를 적습니다(렌더 스레드). */
        void recordShadowViews( uint32 viewCount );
        /** @brief 프레임을 끝내고 기록 · 통계를 공개합니다(렌더 스레드). */
        void endFrame();

        /**
         * @brief 기록 @p listEvent 안에서 멈춤 지점을 @p delta 만큼(앞 +, 뒤 -) 옮긴 설정을 돌려줍니다 — 창의 다음 · 이전 단추와 `framedebug next|prev` 가 같은 규칙을 쓴다.
         * @details 지금 지점이 기록에 없으면(처음 · 전체 프레임) 앞으로는 첫 드로우, 뒤로는 마지막 드로우다. 끝을 넘지 않는다. 기록이 비면 @p current 그대로다.
         */
        static FrameDebuggerSettings stepStop( const vector<FrameDebugDrawEvent>& listEvent, const FrameDebuggerSettings& current, int32 delta );
        /** @brief 기록에서 멈춤 지점의 번호입니다. 없으면 nullopt 입니다. */
        static optional<uint32> findStopEvent( const vector<FrameDebugDrawEvent>& listEvent, const FrameDebuggerSettings& settings );

        // ------------------------------------------------------------------------------
        // 3) 그래프 밖 버퍼
        // ------------------------------------------------------------------------------
        /** @brief 다음 프레임에 버퍼 목록을 공개해 달라는 요청입니다. */
        RequestFlag& getBufferListRequest() { return _bufferListRequest; }
        /** @brief 목록을 공개합니다(렌더 스레드). */
        void publishBufferList( vector<RenderBufferEntry> listEntry );
        /**
         * @brief 컴퓨트 바인딩 기록(장치의 `RHIComputeBindingLog`)을 켜 둘 남은 프레임입니다. 버퍼 보기가 목록 요청 뒤에 세고(렌더 스레드), 장치 기록은 이 값을 따른다.
         * @details 도구 상태라 자동화 단계 사이에 0 으로 돌아가고, 다음 프레임에 버퍼 보기가 장치 기록을 끈다. 장치는 서브시스템이 아니라 칸을 여기 둔다.
         */
        uint32 getComputeBindingLogFrames() const { return _computeBindingLogFrames.get(); }
        void   setComputeBindingLogFrames( uint32 frameCount ) { _computeBindingLogFrames.set( frameCount ); }
        /** @brief 목록을 공개할 때마다 느는 번호입니다. */
        uint64 getBufferListSerial() const { return _bufferListSerial.load( std::memory_order_acquire ); }
        /** @brief 공개한 목록을 복사합니다. */
        void copyBufferList( vector<RenderBufferEntry>& outList ) const;

        /** @brief 이름 @p name 칸 @p slot 버퍼를 읽어 달라고 요청합니다. 아직 처리하지 않은 요청은 이것으로 바뀝니다. @return 요청 번호입니다. */
        uint32 requestBufferRead( const string& name, uint32 slot );
        /** @brief 처리할 읽기 요청을 꺼냅니다(렌더 스레드). */
        [[nodiscard]] bool takeBufferReadRequest( string& outName, uint32& outSlot, uint32& outSerial );
        /** @brief 읽은 결과를 공개합니다(렌더 스레드). */
        void publishBufferContent( RenderBufferContent content );
        /** @brief 마지막 결과의 요청 번호입니다(0 이면 없다). */
        uint32 getBufferContentSerial() const { return _bufferContentSerial.load( std::memory_order_acquire ); }
        /** @brief 마지막 결과를 복사합니다. 없으면 false 입니다. */
        [[nodiscard]] bool copyBufferContent( RenderBufferContent& outContent ) const;

        // ------------------------------------------------------------------------------
        // 4) 메시 정점 대조
        // ------------------------------------------------------------------------------
        /** @brief 다음 프레임에 그리는 메시의 GPU 정점을 CPU 정점과 견주어 달라는 요청입니다(`MeshVertexCheck` — 결과는 로그). */
        RequestFlag& getMeshVertexCheckRequest() { return _meshVertexCheckRequest; }

        // ------------------------------------------------------------------------------
        // 5) RHI 계약 검사
        // ------------------------------------------------------------------------------
        /** @brief 다음 프레임에 RHI 공통 입구의 계약을 확인해 달라는 요청입니다(`RHIContractCheck` — 결과는 로그). */
        RHIContractCheckRequest& getRHIContractCheckRequest() { return _rhiContractCheckRequest; }

        // ------------------------------------------------------------------------------
        // 6) 패스 출력 NaN 감시
        // ------------------------------------------------------------------------------
        /** @brief 감시가 도는지와 지금까지 센 NaN · Inf 텍셀 수를 공개합니다(렌더 스레드, 프레임 끝). */
        void publishNanCheck( bool bActive, uint64 badTexelCount )
        {
            _nanTexelCount.store( badTexelCount, std::memory_order_release );
            _bNanCheckActive.store( bActive ? SW_TRUE : SW_FALSE, std::memory_order_release );
        }
        /** @brief 마지막으로 공개한 프레임에 NaN 감시가 돌았는가. */
        bool isNanCheckActive() const { return _bNanCheckActive.load( std::memory_order_acquire ) != SW_FALSE; }
        /** @brief 지금까지 센 NaN · Inf 텍셀 수입니다(몇 프레임 늦게 되읽는다). */
        uint64 getNanTexelCount() const { return _nanTexelCount.load( std::memory_order_acquire ); }

    private:
        /**
         * @brief 드로우 @p drawIndex(패스 @p passOrder 번째)가 멈춤 지점(@p stopOrder 번째 패스의 @p stopDraw 번)을 넘었는지 답합니다 — `recordDraw` 의 규칙(단위 테스트).
         * @details 멈춤 패스 앞의 패스는 모두 그리고, 멈춤 패스는 그 번호까지, 뒤의 패스는 그리지 않는다. 그래프에 없는 패스(@p passOrder 없음)는 그린다.
         */
        FUNCTION( TestCallable )
        static bool isPastStop( optional<uint32> passOrder, uint32 drawIndex, uint32 stopOrder, uint32 stopDraw );

    private:
        /** @brief 그래프 밖 버퍼 읽기 요청의 칸입니다. 아직 꺼내지 않은 요청은 하나이고, 새 요청이 그것을 바꾼다. */
        struct BufferReadRequest
        {
            string _name;
            uint32 _slot{ 0 };
            uint32 _serial{ 0 };     ///< 꺼내지 않은 요청의 번호. 0 이면 요청 없음
            uint32 _lastSerial{ 0 }; ///< 마지막으로 내준 번호. 꺼낸 뒤에도 남는다
        };

        /** @brief 렌더 스레드가 이 프레임에 모으는 드로우 기록과 통계입니다. 잠그지 않는다 — 부르는 쪽이 `_frameMutex` 를 쥔다. */
        struct FrameRecording
        {
            /** @brief 패스 하나의 이 프레임 상태입니다. 순서가 없는 패스는 주 시점 뷰 그래프에 없다. */
            struct PassFrame
            {
                optional<uint32> _order;            ///< 주 시점 뷰 그래프 실행 순서(멈춤 지점을 켠 프레임만 채운다)
                uint32           _drawCount{ 0 };   ///< 이 프레임에 본 드로우 수
                uint32           _issuedCount{ 0 }; ///< 그 가운데 낸 드로우 수(멈춤 지점 앞)
                uint64           _triangleCount{ 0 };
            };

            FrameDebuggerSettings                                   _settings;
            unordered_map<hashed_string, PassFrame>                 _mapPass;
            unordered_map<uint64, RenderBatchStats>                 _mapMesh;     ///< 키는 원본 에셋 id 해시
            unordered_map<hashed_string, RenderBatchStats>          _mapMaterial; ///< 키는 머티리얼 이름
            uint32                                                  _arrGroupBreak[static_cast<uint32>( DrawGroupBreak::Count )]{};
            uint32                                                  _shadowViewCount{ 0 };
            unordered_map<uint64, shared_ptr<const vector<string>>> _mapPSOBinding; ///< PSO 마다 바인딩 글(한 프레임 안 재사용, 이벤트가 나눠 든다)
            vector<FrameDebugDrawEvent>                             _listEvent;
            optional<uint32>                                        _stopOrder; ///< 멈춤 패스의 실행 순서(없으면 건너뛰지 않는다)
            uint64                                                  _drawCount{ 0 };
            uint64                                                  _triangleCount{ 0 };

            /** @brief 앞 프레임의 기록을 비우고 이 프레임의 설정 · 패스 순서를 적습니다. */
            void begin( const FrameDebuggerSettings& settings, const vector<hashed_string>& listPassOrder );
            /** @brief 드로우 하나를 더하고 그려도 되는지 답합니다(`RenderDebugRegistrySubsystem::recordDraw`). */
            [[nodiscard]] bool recordDraw( const hashed_string& passName, uint64 pso, const ShaderBindingLayout* pLayout, uint32 indexCount, uint32 groupCount, uint64 triangleCount );
            /** @brief 낸 드로우의 배치 하나를 메시별 · 머티리얼별 합에 더합니다. */
            void recordBatch( uint64 meshHash, string_view meshName, string_view materialName, uint64 triangleCount );
            /** @brief 모은 값으로 통계를 만듭니다(목록은 삼각형이 많은 순). 공개 번호는 비워 둔다. */
            [[nodiscard]] RenderFrameStats makeStats() const;
            /** @brief 프레임 디버거를 켠 프레임이면 드로우 기록을 패스 실행 순서 · 패스 안 번호 순으로 꺼내고 true 입니다. */
            [[nodiscard]] bool takeEvents( vector<FrameDebugDrawEvent>& outListEvent );
        };

        mutable mutex                          _mutex;
        vector<RenderGraphSnapshot> _listGraph SW_GUARDED_BY( _mutex );
        /// @brief 멈춤 지점 — Render Targets 창 · `framedebug` 이 걸고 창을 닫아도 남는 도구 상태다(자동화 단계 사이에 꺼진다).
        ToolState<FrameDebuggerSettings> _settings SW_GUARDED_BY( _mutex ){ *this, FrameDebuggerSettings{}, &_mutex };
        vector<FrameDebugDrawEvent> _listEvent     SW_GUARDED_BY( _mutex ); ///< 공개한 한 프레임의 기록
        RenderFrameStats _stats                    SW_GUARDED_BY( _mutex );
        vector<RenderBufferEntry> _listBuffer      SW_GUARDED_BY( _mutex );
        RenderBufferContent _bufferContent         SW_GUARDED_BY( _mutex );
        BufferReadRequest _bufferReadRequest       SW_GUARDED_BY( _mutex );

        mutable mutex                  _frameMutex; ///< 렌더 스레드의 이 프레임 상태를 지킨다 — 병렬 기록 워커도 `recordDraw` 로 온다
        FrameRecording _frameRecording SW_GUARDED_BY( _frameMutex );

        ToolState<uint32> _computeBindingLogFrames{ *this, 0u };

        atomic<uint64> _graphSerial{ 0 };
        atomic<uint64> _drawEventSerial{ 0 };
        atomic<uint64> _bufferListSerial{ 0 };
        atomic<uint32> _bufferContentSerial{ 0 };
        atomic<uint32> _statsWantedFrames{ 0 };
        atomic<uint64> _nanTexelCount{ 0 };
        atomic<uint8>  _bRecording{ SW_FALSE };
        atomic<uint8>  _bNanCheckActive{ SW_FALSE };
        RequestFlag    _graphCaptureRequest;
        RequestFlag    _meshVertexCheckRequest;
        RequestFlag    _bufferListRequest;

        RHIContractCheckRequest _rhiContractCheckRequest;

        SW_SUBSYSTEM_SLOT( RenderDebugRegistrySubsystem, Optional, HostOnly );
    };
} // namespace sw
