/**
 * @file MaterialPSOBuilder.h
 * @brief 머티리얼 변형 PSO 와 코드가 짓는 PSO(입자 · 쿠키 · 후처리 · 확장)를 렌더 스레드 밖에서 만드는 전용 빌더 스레드와 그 작업 줄입니다(RHI 비동기 업로드).
 * @details 요청은 렌더 스레드가 셋업 구간에 넣고(`submit`), 결과는 완료 목록에 쌓여 렌더 스레드가 프레임 첫머리에 가져갑니다(`takeResults`).
 *          그래서 PSO 저장소를 쓰는 스레드는 렌더 스레드 하나로 유지되어 "삽입은 기록 시작 전에만" 불변식이 섭니다.
 *          스레드는 하나입니다. PSO 병렬 생성은 드라이버가 직렬이라 이득 9 % 로 기각됐고, 이 빌더는 빨리 만들려는 것이 아니라 렌더 스레드의 임계 경로에서 빼려는 것입니다.
 *          앞단(스테이지 컴파일 · 정점 리플렉션 · 바인딩 레이아웃, `PreparedGraphicsPSO::prepare`)은 늘 빌더 스레드가 짓습니다 — 렌더 스레드는 셰이더 로드를 기다리지 않습니다.
 *          다른 스레드에서 자원을 만들 수 없는 백엔드(GL, `RHICapabilities::_bThreadSafeResourceCreation` 이 거짓)나 `-gv_psoAsync=0` 은 드라이버 생성만 렌더 스레드가 시간 예산 안에서
 *          합니다(`createOnCaller`) — 폴백이 아니라 같은 `Pending` 상태 규칙을 다른 방식으로 채웁니다.
 *          결정적 실행(`DeterministicRunPolicy::shouldFinishAssetJobsEachFrame`)만 다르다: 그 프레임에 끝내야 하므로 `createOnCaller` 가 앞단까지 작업 풀로 나눠 짓고 기다린다.
 *          언리얼의 PSO 비동기 컴파일 스레드와 같은 모양입니다. 스레드는 집의 전용 스레드 큐(`DedicatedWorker`)이고, 줄(급한 줄 · 미리 만들기 줄)은
 *          `createOnCaller` 와 나눠 쓰므로 여기 둔다 — 전용 스레드에는 "하나 꺼내 만들어라" 신호만 넣는다. TaskSubsystem 워커에 두지 않는 이유: 드라이버가
 *          직렬이라 생성 하나가 워커를 수 ms 막는다. 핸들 칸 번호는 만드는 차례를 따르므로 드라이버 생성은 어느 길에서나 꺼낸 차례로 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/deque.h"
#include "Core/Container/vector.h"
#include "Core/Task/DedicatedWorker.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineState.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Renderer/Frame/Resource/PreparedGraphicsPSO.h"

namespace sw
{
    class FrameTimeBudget;
    class IRHIDevice;
    class ShaderBindingLayout;
    class ShaderBindingLayoutCache;
    enum class TaskExecutionThread : uint8;
    enum class RenderViewMode : uint8;
    enum class Priority : uint8;

    /**
     * @struct MaterialPSOKey
     * @brief 머티리얼 변형 PSO 의 키입니다 — 축을 값으로 들고 값으로 견준다. 축을 섞은 해시 하나만 키로 쓰면 두 변형의 해시가 부딪힐 때 남의 PSO 로 조용히 그린다
     *        (언리얼 PSO 캐시도 초기화 서술을 값으로 견준다).
     * @details 뷰 모드가 한 축이다 — 같은 머티리얼이라도 Lit 와 Wireframe 은 다른 PSO 이고, 모드를 되돌리면 이미 만들어 둔 것이 다시 나온다.
     *          컬 반전(거울 변환 배치, `GPUMeshBatch::_bReverseCulling`)과 메시 정점 형식(`Mesh::getVertexFormat` — 입력 레이아웃만 다른 PSO, 언리얼에서 vertex factory 가 PSO 키에 드는 자리)도 축이다.
     */
    struct MaterialPSOKey
    {
        RHIPipelineStateHandle _passPSO{ 0 };         ///< 물려받을 패스 PSO(0 이면 빈 키)
        uint64                 _permutationHash{ 0 }; ///< `GPUShaderPermutation::_psoHash`(0 = 퍼뮤테이션 없음). 표지만 다른 변형은 같은 값이다
        RenderViewMode         _viewMode{};           ///< 파이프라인 보기 모드(`RenderViewModeInfo::getPipelineMode`)
        MeshVertexFormat       _vertexFormat{};
        uint8                  _bReverseCulling{ SW_FALSE };

        bool operator==( const MaterialPSOKey& other ) const
        {
            return _passPSO == other._passPSO && _permutationHash == other._permutationHash && _viewMode == other._viewMode && _vertexFormat == other._vertexFormat &&
                   _bReverseCulling == other._bReverseCulling;
        }
        /** @brief 맵 해시입니다(`DefaultHash` 가 부른다). */
        uint64 computeHash() const noexcept;
    };

    /**
     * @class MaterialPSOBuilder
     * @brief 머티리얼 변형 · 코드 PSO 의 생성 작업 줄과 전용 스레드입니다. 줄과 결과는 `_mutex` 로 지키고, 요청과 가져가기는 렌더 스레드만 부릅니다.
     */
    class MaterialPSOBuilder final
    {
    public:
        /** @brief 만들 PSO 하나입니다. */
        struct Job
        {
            MaterialPSOKey       _key{};
            RHIPipelineStateDesc _desc{};
            uint64               _globalDescHash{ 0 };      ///< 코드가 짓는 PSO 면 그 서술체 지문입니다(`RenderPSOCache::requestGlobalPSO`). 0 이면 머티리얼 변형 `_key` 다
            uint64               _generation{ 0 };          ///< 넣을 때의 세대(`submit` 이 적는다)
            bool                 _bUrgent{ false };         ///< 급한 줄에 넣었는가(`submit` 이 적는다)
            bool                 _bCreateOnCaller{ false }; ///< 드라이버 생성은 `createOnCaller` 가 하는가(`submit` 이 적는다)
        };

        /** @brief 만든 결과입니다. `_pso` 가 비면 실패입니다. 가져간 쪽이 소유합니다. */
        struct Result
        {
            MaterialPSOKey             _key{};
            RHIPipelineStateDesc       _desc{};
            RHIPipelineState           _pso{};
            const ShaderBindingLayout* _pLayout{ nullptr }; ///< `_desc` 의 바인딩 레이아웃(만든 쪽이 구한다). `_pso` 가 비어도 셰이더가 컴파일됐으면 있다 — 옛 PSO 로 되돌려도 되는지 견준다
            uint64                     _globalDescHash{ 0 };
            uint64                     _generation{ 0 };
            bool                       _bDiscarded{ false };
        };

        /** @brief 레이아웃을 @p layoutCache 에서 구합니다. 캐시는 빌더보다 오래 삽니다(둘 다 `RenderPSOCache` 가 소유한다). */
        explicit MaterialPSOBuilder( ShaderBindingLayoutCache& layoutCache );
        /** @brief 전용 스레드를 멈추고 합류합니다(남은 결과의 PSO 는 버립니다 — 디바이스가 살아 있다면 먼저 `shutdown` 을 부릅니다). */
        ~MaterialPSOBuilder();

        MaterialPSOBuilder( const MaterialPSOBuilder& )            = delete;
        MaterialPSOBuilder& operator=( const MaterialPSOBuilder& ) = delete;

        /**
         * @brief 생성 작업을 줄에 넣습니다.
         * @param pDevice 만들 디바이스입니다. 줄이 비워질 때까지 살아 있어야 합니다(`shutdown` 이 그 전에 불립니다).
         * @param priority 이번 프레임 배치가 필요한 키는 `High`, 미리 만들기(`warmPinnedMaterialPSOs`)는 `Low` 입니다. `Low` 가 아니면 급한 줄에 넣고, 급한 줄이 먼저 나갑니다.
         * @param placement `Worker` 면 빌더 스레드가 끝까지 만듭니다. `CallingThread` 면 빌더 스레드는 앞단만 짓고 드라이버 생성은 `createOnCaller` 가 합니다(결정적 실행은 앞단도 `createOnCaller` 다).
         */
        void submit( IRHIDevice* pDevice, Job&& job, Priority priority, TaskExecutionThread placement );
        /**
         * @brief 지금까지 넣은 작업을 모두 무효로 합니다 — 줄(앞단을 지어 둔 작업 포함)은 비우고, 만드는 중이거나 끝난 것은 결과에 버림 표시(`Result::_bDiscarded`)가 붙습니다.
         * @details 셰이더 핫 리로드가 부른다: 만드는 중인 작업이 옛 바이트코드를 이미 집었을 수 있어 그 PSO 를 받으면 안 된다.
         */
        void discardPending();
        /** @brief 완료된 결과를 @p outListResult 로 옮깁니다(앞의 내용은 지웁니다). */
        void takeResults( vector<Result>& outListResult );
        /**
         * @brief 앞단이 선 작업의 PSO 를 부른 스레드에서 만듭니다. 급한 것부터 @p budget 이 다 찰 때까지 하고(쓴 시간은 @p budget 에 더한다), 있으면 최소 하나는 만듭니다(무제한이면 전부).
         * @details 앞단이 아직인 작업은 기다리지 않고 다음 호출로 넘긴다. 결정적 실행만 줄의 앞단을 작업 풀로 나눠 지으며 기다려 이 호출에서 모두 끝낸다.
         *          결과는 만든 차례 그대로 완료 목록에 붙는다.
         * @return 이번에 끝낸 작업 수입니다(결과는 `takeResults` 로 가져옵니다).
         */
        uint32 createOnCaller( FrameTimeBudget& budget );
        /** @brief 줄에 있거나(앞단만 선 것 포함) 만드는 중인 작업 수입니다(결과 대기 제외). */
        [[nodiscard]] uint32 getPendingCount() const;
        /**
         * @brief 스레드를 합류하고 줄을 버리고 남은 결과의 PSO 를 파괴합니다. @p pDevice 가 null 이면 핸들만 잊습니다(디바이스가 이미 없을 때).
         * @details 이 뒤에 `submit` 하면 스레드를 다시 시작합니다.
         */
        void shutdown( IRHIDevice* pDevice );

    private:
        /** @brief 앞단을 지은 작업입니다. */
        struct PreparedJob
        {
            Job                 _job{};
            PreparedGraphicsPSO _prepared{};
        };

        /** @brief 급한 줄과 미리 만들기 줄 한 쌍입니다. 급한 줄이 비어야 미리 만들기 줄을 꺼낸다. */
        template <typename TItem>
        struct PriorityQueue
        {
            deque<TItem> _listUrgent; ///< 앞에서 하나씩 꺼내는 줄이라 deque 다(vector 의 앞 erase 는 남은 서술 · 문자열을 모두 옮겨 꺼낼수록 드레인이 제곱이 된다)
            deque<TItem> _listLow;

            void push( TItem&& item, bool bUrgent ) { ( bUrgent ? _listUrgent : _listLow ).push_back( std::move( item ) ); }
            bool tryPop( TItem& outItem )
            {
                deque<TItem>& listItem = _listUrgent.empty() ? _listLow : _listUrgent;
                if ( listItem.empty() )
                    return false;
                outItem = std::move( listItem.front() );
                listItem.pop_front();
                return true;
            }
            size_t size() const { return _listUrgent.size() + _listLow.size(); }
            void   clear()
            {
                _listUrgent.clear();
                _listLow.clear();
            }
        };

        /** @brief 전용 스레드의 처리 함수입니다. 신호 하나에 줄의 작업 하나를 한다(멈추는 중이면 하지 않는다 — `shutdown` 이 줄을 버린다). */
        void createOneOnWorker( uint8& signal, bool bStopping );
        /** @brief 줄의 작업을 모두 꺼내 앞단을 작업 풀로 나눠 짓고 기다립니다(결정적 실행). 앞단이 선 작업은 넣은 차례로 줄을 선다. */
        void prepareAllOnCaller();
        /** @brief 앞단을 지은 작업을 줄에 넣고 만드는 중에서 뺍니다. 그 사이 무효가 됐으면(`discardPending`) 버립니다. */
        void pushPrepared( PreparedJob&& prepared );
        /** @brief 앞단을 지은 작업을 급한 것부터 하나 꺼내 만드는 중으로 셉니다. 없으면 false 입니다. */
        bool tryPopPrepared( PreparedJob& outPrepared, IRHIDevice*& pOutDevice );
        /** @brief 앞단을 지은 작업의 PSO 를 만들어 완료 목록에 붙이고 만드는 중에서 뺍니다. 실패도 결과다 — 가져간 쪽이 실패 항목으로 적는다. */
        void createPrepared( PreparedJob& prepared, IRHIDevice& device );

    private:
        ShaderBindingLayoutCache&                _layoutCache;
        mutable mutex                            _mutex;
        uint32 _inFlight                         SW_GUARDED_BY( _mutex ){ 0 }; ///< 줄에서 꺼내 다음 줄이나 완료 목록에 아직 넣지 않은 작업 수
        PriorityQueue<Job> _jobs                 SW_GUARDED_BY( _mutex );      ///< 앞단 앞의 작업
        PriorityQueue<PreparedJob> _preparedJobs SW_GUARDED_BY( _mutex );      ///< 앞단이 서 `createOnCaller` 를 기다리는 작업
        vector<Result> _listResult               SW_GUARDED_BY( _mutex );
        IRHIDevice* _pDevice                     SW_GUARDED_BY( _mutex ){ nullptr };
        uint64 _generation                       SW_GUARDED_BY( _mutex ){ 0 }; ///< `discardPending` 이 올린다. 앞 세대의 결과는 버린다
        /** @brief 빌더 스레드입니다. 일은 신호(값은 쓰지 않는다)이고 작업 자체는 위 줄에서 급한 것부터 꺼낸다. 처음 넣을 때 띄운다. */
        DedicatedWorker<uint8> _worker;
    };
} // namespace sw
