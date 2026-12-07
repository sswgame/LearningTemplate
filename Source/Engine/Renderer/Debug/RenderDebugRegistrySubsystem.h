/**
 * @file RenderDebugRegistrySubsystem.h
 * @brief 렌더링 런타임 디버그의 우편함입니다 — UI(에디터 렌더 디버거 창 · 개발 명령 · HUD)가 요청하고 렌더 스레드가 프레임 경계에서 처리해 값으로 공개합니다.
 * @details 다섯을 나른다: 렌더 그래프 사본(`RenderGraphSnapshot`), 프레임 디버거(멈춤 지점 설정 · 드로우 기록 — 유니티 Frame Debugger), 프레임 통계(드로우 · 삼각형 상한),
 *          그래프 밖 버퍼 읽기(`RenderGraphImportedResourceTable` 등록분 — `RenderBufferInspector` 가 렌더 쪽에서 읽는다), 메시 정점 대조 요청(`MeshVertexCheck`). `RenderTargetRegistrySubsystem` 와 같은 꼴이다: 값만 복사해 넘기고
 *          공개 번호(`get…Serial`)로 다시 읽을지 안다. 렌더러는 호스트(`FrameRendererHost::_pRenderDebug`)로만 이것을 받아 화면 밖 렌더러는 기록하지 않는다.
 *          렌더러 쪽 훅은 배포 구성(`SW_SHIPPING`)에서 빠진다 — 그때 이 객체는 아무도 채우지 않는다.
 *          요청을 처리하는 렌더 스레드 검사(정점 대조 · RHI 계약 · 버퍼 보기)는 개발 도구(`Dev/Tools/Client/Render`)가 `IRenderDebugChecks` 로 붙인다. 배포 구성은 그 코드를 짓지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Subsystem/ToolState.h"

#include "Engine/Renderer/Graph/RenderGraphSnapshot.h"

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
    enum class ShaderScalarKind : uint8;

    /**
     * @class IRenderDebugChecks
     * @brief 렌더 스레드의 개발 검사(패스 출력 NaN 감시, 주 렌더러는 우편함 요청의 메시 정점 대조 · RHI 계약 · 그래프 밖 버퍼 읽기)를 실행기에 붙이는 창구입니다.
     * @details 구현은 개발 도구(`Dev/Tools/Client/Render`)가 정적 등록자(`Registrar`)로 만들기 함수를 건다. 배포 구성 · 전용 서버는 그 소스를 짓지 않아 `create` 가 nullptr 이고,
     *          실행기는 아무것도 부르지 않는다. 실행기 하나가 하나를 만들어 든다(장치 자원을 렌더러 수명에 맞춘다). 언리얼 Gameplay Debugger 처럼 디버그 구현이 따로 된 모듈에 있다.
     */
    class SW_API IRenderDebugChecks
    {
    public:
        virtual ~IRenderDebugChecks() = default;

        /** @brief 프레임 업로드 단계 바로 뒤(렌더 패스 · 병렬 기록 밖)입니다. 정점 대조 · RHI 계약 검사가 요청을 꺼내 @p cmd 에 기록한다. */
        virtual void recordAfterFrameUploads( IRHICommandList& cmd, IRHIDevice& device, const GPUScene& scene, RenderDebugRegistrySubsystem& registry ) = 0;
        /** @brief 프레임 그래프를 다 기록한 뒤입니다. 버퍼 보기가 그래프가 둔 접근에서 읽고 되돌린다. */
        virtual void recordAfterFrameGraph( IRHICommandList& cmd, IRHIDevice* pDevice, const RenderGraphImportedResourceTable& table, const RenderGraphExecutionContext& context, RenderPSOCache& psoCache,
                                            RenderDebugRegistrySubsystem& registry ) = 0;
        /**
         * @brief 패스 출력 NaN · Inf 감시(`-gv_nanCheck`, 언리얼 `r.CheckNaN`)의 카운터 · 되읽기를 만듭니다(렌더러가 장치 자원을 만들 때). 정책이 끄면 아무것도 하지 않고 true 다.
         * @return 켜졌고 쓸 수 있는 백엔드인데 만들지 못하면 false 입니다(이유는 로그).
         */
        [[nodiscard]] virtual bool initializeNanCheck( IRHIDevice* pDevice ) = 0;
        /** @brief NaN 감시가 켜져 카운터가 갖춰졌는가. */
        [[nodiscard]] virtual bool isNanCheckActive() const = 0;
        /** @brief 그래프가 끝난 뒤 @p listPass 의 부동소수 컬러 출력(@p pool 의 첨부)을 @p pipeline(`RenderPassKind::NanCheck`)으로 훑고 카운터 되읽기를 요청합니다. 자기 명령 리스트로 낸다. */
        virtual void recordNanCheck( IRHIDevice& device, const vector<RenderGraphPassDesc>& listPass, const TransientAttachmentPool& pool, const ComputePipeline& pipeline ) = 0;
        /** @brief 도착한 NaN 카운터 사본을 읽어 늘어난 출력을 로그로 냅니다(프레임 그래프 앞). */
        virtual void pollNanCheck() = 0;
        /**
         * @brief 주 시점 첨부 목록을 렌더 타깃 창 우편함(@p registry)에 싣습니다 — 패스의 생산자 · 소비자 · 수명을 붙이고 이름순으로 정렬한다. 첨부를 만들거나 다시 가리킬 때만 부른다.
         * @param presented 화면에 나가는 첨부(꺼진 효과의 출력이면 그 원본으로 푼 이름)
         * @param listExtraTarget 패스가 아닌 그래프 밖 출력(HDR 표시 인코딩의 장면 · UI RT) — 그대로 싣는다
         */
        virtual void publishRenderTargets( RenderTargetRegistrySubsystem& registry, const TransientAttachmentPool& pool, const vector<RenderGraphPassDesc>& listPass, hashed_string presented,
                                           vector<RenderTargetInfo> listExtraTarget ) = 0;
        /**
         * @brief 렌더 스레드 프레임 끝(endFrame 뒤 — 그 프레임이 그린 내용이 들어 있다)입니다. 렌더 타깃 창의 CPU 읽기 요청과 `gpu.inspect` 의 첨부 값 덤프를 처리한다.
         * @details 렌더 타깃 읽기는 기다리지 않는 전송(다음 프레임들이 폴링), 픽셀 덤프는 개발 명령 한 번에 한 번 GPU 를 기다린다.
         */
        virtual void serviceAfterFrameEnd( IRHIDevice& factory ) = 0;
        /** @brief 진행 중인 렌더 타깃 읽기의 전송 티켓을 버립니다 — 팩토리보다 오래 살지 않게 렌더 스레드를 멈출 때 부른다. */
        virtual void discardRenderTargetRead() = 0;
        /** @brief 장치 자원을 놓습니다(렌더러가 장치 자원을 놓을 때). 여러 번 불러도 된다. */
        virtual void release( IRHIDevice* pDevice ) = 0;

        /** @brief 만드는 함수입니다(등록 칸에 거는 값). */
        struct Factory
        {
            unique_ptr<IRenderDebugChecks> ( *_pCreate )();
        };
        /** @brief 걸린 만들기 함수로 하나 만듭니다. 걸린 것이 없으면(배포 · 전용 서버) nullptr 입니다. */
        [[nodiscard]] static unique_ptr<IRenderDebugChecks> create();
        /** @brief 만들기 함수를 겁니다(정적 등록자가 부른다). 이미 다른 것이 걸려 있으면 공용 거절 로그를 남기고 false 입니다 — 이미지에 하나다. */
        [[nodiscard]] static bool attach( const Factory* pFactory );
        /** @brief 걸린 만들기 함수를 뗍니다(건 이미지가 내려갈 때). */
        static void detach( const Factory* pFactory );

        /** @struct Registrar @brief 개발 도구가 정적 객체로 만들기 함수를 겁니다 — 공통 틀 `StaticRegistrar` 라 건 이미지가 내려가면 뗀다. */
        struct Registrar final : StaticRegistrar<const Factory*>
        {
            explicit Registrar( const Factory& factory )
                : StaticRegistrar{ &factory, &IRenderDebugChecks::attach, &IRenderDebugChecks::detach }
            {
            }
        };
    };

    /** @brief 프레임 디버거의 멈춤 지점입니다. 주 시점의 씬 드로우에만 듣는다(렌더 타깃 창이 보는 풀과 같다). */
    struct FrameDebuggerSettings
    {
        string _stopPass;             ///< 멈출 패스(주 시점 뷰 그래프의 패스 이름). 그래프에 없으면 아무것도 건너뛰지 않는다
        uint32 _stopDraw{ 0 };        ///< 그 패스 안에서 이 번호(0 부터)의 드로우까지 그린다
        uint8  _bEnabled{ SW_FALSE }; ///< 꺼져 있으면 기록도 건너뛰기도 없다
    };

    /** @brief 드로우 하나의 기록입니다(값만 — 다른 스레드로 복사한다). */
    struct FrameDebugDrawEvent
    {
        string         _passName;
        vector<string> _listBinding;          ///< PSO 의 바인딩(리플렉션 이름 · 레지스터 · 종류 · 구조 보폭 · CB 멤버) 한 줄씩
        uint64         _pso{ 0 };             ///< 건 PSO 핸들
        uint64         _triangleCount{ 0 };   ///< 삼각형 상한(인덱스 / 3 × 가시 칸 — GPU 컬링 전의 값)
        uint32         _drawIndex{ 0 };       ///< 그 패스 안 번호
        uint32         _passOrder{ 0 };       ///< 그 패스의 실행 순서(주 시점 뷰 그래프에 없는 패스는 `MathUtil::kMaxUInt32` — 목록 끝)
        uint32         _indexCount{ 0 };      ///< 묶음 머리 배치의 인덱스 수
        uint32         _groupCount{ 0 };      ///< 멀티 드로우 한 번에 묶인 배치 수
        uint8          _bSkipped{ SW_FALSE }; ///< 멈춤 지점 뒤라 그리지 않았다
    };

    /** @brief 주 시점 씬 드로우의 프레임 통계입니다. */
    struct RenderFrameStats
    {
        uint64 _drawCount{ 0 };     ///< 낸 드로우(멀티 드로우는 한 번)
        uint64 _triangleCount{ 0 }; ///< 삼각형 상한의 합
        uint64 _serial{ 0 };        ///< 공개 번호(0 이면 아직 없다)
    };

    /** @brief 그래프 밖 버퍼 하나입니다(`RenderGraphImportedResourceTable` 등록 — 늘 크기가 있다). */
    struct RenderBufferEntry
    {
        /** @brief 원소 안의 멤버 하나입니다(그 버퍼를 거는 컴퓨트 셰이더의 리플렉션). */
        struct Member
        {
            string           _name;
            ShaderScalarKind _scalar{}; ///< 성분의 수 종류(`ShaderVariableInfo::_scalar`, 0 이 `Unknown`)
            uint32           _offset{ 0 };
            uint32           _sizeBytes{ 0 };
        };

        string         _name;
        uint32         _slot{ 0 };         ///< 뷰 칸(주 시점 0)
        uint32         _elementSize{ 0 };  ///< 원소 바이트(표는 크기 있는 등록만 받는다)
        uint32         _elementCount{ 0 }; ///< 원소 수
        vector<Member> _listMember;        ///< 원소 배치 — 컴퓨트가 이 버퍼를 건 것을 본 뒤에 찬다(원소 크기가 셰이더 선언과 다르면 비운다)
    };

    /** @brief 버퍼 하나를 CPU 로 읽은 결과입니다. */
    struct RenderBufferContent
    {
        RenderBufferEntry _entry{};
        vector<uint8>     _byte{};
        uint32            _serial{ 0 }; ///< 요청 번호(`requestBufferRead` 가 돌려준 값)
    };

    /**
     * @class RenderDebugRegistrySubsystem
     * @brief 파일 머리말 참고. 요청 · 설정은 아무 스레드, `take…` · `publish…` · `beginFrame` · `recordDraw` · `endFrame` 은 렌더 스레드입니다.
     */
    class SW_API RenderDebugRegistrySubsystem : public Subsystem
    {
    public:
        static constexpr const utf8* kSubsystemName      = "RenderDebugRegistrySubsystem";
        static constexpr MemoryTag   kSubsystemMemoryTag = MemoryTag::RenderCPU;
        /** @brief HUD 가 통계를 한 번 원하면 렌더러가 이만큼의 프레임 동안 센다(HUD 는 4 Hz 로 다시 원한다). */
        static constexpr uint32 kStatsWantedFrames = 60;

        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }

        RenderDebugRegistrySubsystem()                                                 = default;
        ~RenderDebugRegistrySubsystem() override                                       = default;
        RenderDebugRegistrySubsystem( const RenderDebugRegistrySubsystem& )            = delete;
        RenderDebugRegistrySubsystem& operator=( const RenderDebugRegistrySubsystem& ) = delete;

        // ------------------------------------------------------------------------------
        // 1) 렌더 그래프 사본
        // ------------------------------------------------------------------------------
        /** @brief 다음 프레임에 그래프 사본을 만들어 달라고 요청합니다. */
        void requestGraphCapture() { _bGraphCaptureRequested.store( SW_TRUE, std::memory_order_release ); }
        /** @brief 요청이 있으면 꺼내고 true 입니다(렌더 스레드). */
        [[nodiscard]] bool takeGraphCaptureRequest() { return _bGraphCaptureRequested.exchange( SW_FALSE, std::memory_order_acq_rel ) != SW_FALSE; }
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
        [[nodiscard]] bool recordDraw( hashed_string passName, uint64 pso, const ShaderBindingLayout* pLayout, uint32 indexCount, uint32 groupCount, uint64 triangleCount );
        /** @brief 프레임을 끝내고 기록 · 통계를 공개합니다(렌더 스레드). */
        void endFrame();

        /**
         * @brief 드로우 @p drawIndex(패스 @p passOrder 번째)가 멈춤 지점(@p stopOrder 번째 패스의 @p stopDraw 번)을 넘었는지 답합니다 — `recordDraw` 의 규칙(단위 테스트).
         * @details 멈춤 패스 앞의 패스는 모두 그리고, 멈춤 패스는 그 번호까지, 뒤의 패스는 그리지 않는다. 그래프에 없는 패스(@p passOrder 없음)는 그린다.
         */
        static bool isPastStop( optional<uint32> passOrder, uint32 drawIndex, uint32 stopOrder, uint32 stopDraw );
        /**
         * @brief 기록 @p listEvent 안에서 멈춤 지점을 @p delta 만큼(앞 +, 뒤 -) 옮긴 설정을 돌려줍니다 — 창의 다음 · 이전 단추와 `framedebug next|prev` 가 같은 규칙을 쓴다.
         * @details 지금 지점이 기록에 없으면(처음 · 전체 프레임) 앞으로는 첫 드로우, 뒤로는 마지막 드로우다. 끝을 넘지 않는다. 기록이 비면 @p current 그대로다.
         */
        static FrameDebuggerSettings stepStop( const vector<FrameDebugDrawEvent>& listEvent, const FrameDebuggerSettings& current, int32 delta );
        /** @brief 기록에서 멈춤 지점의 번호입니다. 없으면 nullopt 입니다. */
        static optional<uint32> findStopEvent( const vector<FrameDebugDrawEvent>& listEvent, const FrameDebuggerSettings& settings );
        /** @brief PSO 바인딩 레이아웃을 한 줄씩 글로 옮깁니다(`FrameDebugDrawEvent::_listBinding`). */
        static void describeBindings( const ShaderBindingLayout& layout, vector<string>& outList );

        // ------------------------------------------------------------------------------
        // 3) 그래프 밖 버퍼
        // ------------------------------------------------------------------------------
        /** @brief 다음 프레임에 버퍼 목록을 공개해 달라고 요청합니다. */
        void requestBufferList() { _bBufferListRequested.store( SW_TRUE, std::memory_order_release ); }
        /** @brief 목록 요청이 있으면 꺼내고 true 입니다(렌더 스레드). */
        [[nodiscard]] bool takeBufferListRequest() { return _bBufferListRequested.exchange( SW_FALSE, std::memory_order_acq_rel ) != SW_FALSE; }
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
        /** @brief 다음 프레임에 그리는 메시의 GPU 정점을 CPU 정점과 견주어 달라고 요청합니다(`MeshVertexCheck` — 결과는 로그). */
        void requestMeshVertexCheck() { _bMeshVertexCheckRequested.store( SW_TRUE, std::memory_order_release ); }
        /** @brief 대조 요청이 있으면 꺼내고 true 입니다(렌더 스레드). */
        [[nodiscard]] bool takeMeshVertexCheckRequest() { return _bMeshVertexCheckRequested.exchange( SW_FALSE, std::memory_order_acq_rel ) != SW_FALSE; }

        // ------------------------------------------------------------------------------
        // 5) RHI 계약 검사
        // ------------------------------------------------------------------------------
        /** @brief 다음 프레임에 RHI 공통 입구의 계약을 확인해 달라고 요청합니다(`RHIContractCheck` — 결과는 로그). */
        void requestRHIContractCheck() { _bRHIContractCheckRequested.store( SW_TRUE, std::memory_order_release ); }
        /** @brief 계약 검사 요청이 있으면 꺼내고 true 입니다(렌더 스레드). */
        [[nodiscard]] bool takeRHIContractCheckRequest() { return _bRHIContractCheckRequested.exchange( SW_FALSE, std::memory_order_acq_rel ) != SW_FALSE; }

    private:
        mutable mutex                          _mutex;
        vector<RenderGraphSnapshot> _listGraph SW_GUARDED_BY( _mutex );
        /// @brief 멈춤 지점 — Render Targets 창 · `framedebug` 이 걸고 창을 닫아도 남는 도구 상태다(자동화 단계 사이에 꺼진다).
        ToolState<FrameDebuggerSettings> _settings SW_GUARDED_BY( _mutex ){ *this, FrameDebuggerSettings{}, &_mutex };
        vector<FrameDebugDrawEvent> _listEvent     SW_GUARDED_BY( _mutex ); ///< 공개한 한 프레임의 기록
        RenderFrameStats _stats                    SW_GUARDED_BY( _mutex );
        vector<RenderBufferEntry> _listBuffer      SW_GUARDED_BY( _mutex );
        RenderBufferContent _bufferContent         SW_GUARDED_BY( _mutex );
        string _pendingBufferName                  SW_GUARDED_BY( _mutex );
        uint32 _pendingBufferSlot                  SW_GUARDED_BY( _mutex ){ 0 };
        uint32 _pendingBufferSerial                SW_GUARDED_BY( _mutex ){ 0 }; ///< 0 이면 요청 없음
        uint32 _lastBufferRequestSerial            SW_GUARDED_BY( _mutex ){ 0 };

        // 렌더 스레드의 이 프레임 상태 — 병렬 기록 워커도 `recordDraw` 로 오므로 `_frameMutex` 로 지킨다.
        mutable mutex                                        _frameMutex;
        FrameDebuggerSettings _frameSettings                 SW_GUARDED_BY( _frameMutex );
        unordered_map<hashed_string, uint32> _mapPassOrder   SW_GUARDED_BY( _frameMutex ); ///< 주 시점 뷰 그래프 실행 순서
        unordered_map<hashed_string, uint32> _mapPassDraw    SW_GUARDED_BY( _frameMutex ); ///< 패스마다 이 프레임에 본 드로우 수
        unordered_map<uint64, vector<string>> _mapPSOBinding SW_GUARDED_BY( _frameMutex ); ///< PSO 마다 바인딩 글(한 프레임 안 재사용)
        vector<FrameDebugDrawEvent> _listFrameEvent          SW_GUARDED_BY( _frameMutex );
        optional<uint32> _stopOrder                          SW_GUARDED_BY( _frameMutex ); ///< 멈춤 패스의 실행 순서(없으면 건너뛰지 않는다)
        uint64 _frameDrawCount                               SW_GUARDED_BY( _frameMutex ){ 0 };
        uint64 _frameTriangleCount                           SW_GUARDED_BY( _frameMutex ){ 0 };

        ToolState<uint32> _computeBindingLogFrames{ *this, 0u };

        atomic<uint64> _graphSerial{ 0 };
        atomic<uint64> _drawEventSerial{ 0 };
        atomic<uint64> _bufferListSerial{ 0 };
        atomic<uint32> _bufferContentSerial{ 0 };
        atomic<uint32> _statsWantedFrames{ 0 };
        atomic<uint8>  _bGraphCaptureRequested{ SW_FALSE };
        atomic<uint8>  _bMeshVertexCheckRequested{ SW_FALSE };
        atomic<uint8>  _bRHIContractCheckRequested{ SW_FALSE };
        atomic<uint8>  _bBufferListRequested{ SW_FALSE };
        atomic<uint8>  _bRecording{ SW_FALSE };

        SW_SUBSYSTEM_SLOT( RenderDebugRegistrySubsystem, Optional );
    };
} // namespace sw
