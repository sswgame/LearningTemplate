/**
 * @file GPUScene.h
 * @brief 렌더 스레드의 씬 GPU 데이터입니다. 스냅샷을 받아 인스턴스, 배치 테이블, 간접 인자, 머티리얼 버퍼로 올립니다.
 * @details 씬(MeshComponent)은 보지 않는다. 입력은 `GPUSceneSnapshot` 하나이고(`applyCPUSnapshot`), 여기서 만드는
 *          값(GPU 핸들, 컬 뷰, 간접 개수)은 스냅샷 타입에 없어 게임 스레드로 되돌아갈 수 없다. 스냅샷을 만드는
 *          쪽은 `GPUSceneBuilder` 다.
 */
#pragma once
#include "Core/Base/EnumUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIGeometryBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"
#include "Engine/Rendering/Renderer/Interface/InstanceHighlight.h"
#include "Engine/Rendering/Renderer/Scene/GPUInstanceMotionHistory.h"
#include "Engine/Rendering/Renderer/Scene/GPUMeshBatchBinding.h"
#include "Engine/Rendering/Renderer/Scene/GPUMeshVertexPool.h"
#include "Engine/Rendering/Renderer/Scene/GPUMeshletCulling.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSlotBuffer.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

#include "shared/binding/binding_slots.hlsli"
#include "shared/common/batch_data.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GPUDeformPool;
    class GPUVertexAnimationPool;
    class IRHICommandList;
    class IRHIDevice;
    class RHIUploadPhase;
    class Mesh;
    struct Frustum;

    /**
     * @brief 컬링 슬롯마다의 구간입니다. 모든 슬롯이 간접 인자 · 가시 목록 · LOD 전환 상태 버퍼를 하나씩 나눠 쓰고, 슬롯 n 의 구간은 n × 슬롯당 원소 수에서 시작한다.
     * @details 컬링 결과는 절두체에 종속돼 슬롯(주 시점 · 그림자 · 캐스케이드 · 점광 · 비 가림)마다 따로 있어야 한다. 슬롯 모델 백엔드(DX11 · GL · WebGPU)는 UAV 칸을
     *          슬롯 수만큼 걸 수 없어, 슬롯을 한 버퍼의 구간으로 두어야 디스패치 한 번이 여러 슬롯을 거른다(언리얼 FInstanceCullingManager 가 뷰들의
     *          인스턴스 ID · 간접 인자를 한 버퍼에 두고 뷰마다 구간을 주는 자리). 그리는 쪽은 간접 인자의 시작 인스턴스로 가시 목록 구간을 건너뛴다(`GPUScene::uploadIndirectArgs`).
     */
    struct GPUCullLayout
    {
        uint32 _slotCount{ 0 };
        uint32 _argsPerSlot{ 0 };     ///< 슬롯당 간접 인자 원소(배치 · 압축 구간 · 통계 칸, `GPUScene::getCullStatsArgumentIndex` + 1)
        uint32 _visiblePerSlot{ 0 };  ///< 슬롯당 가시 목록 칸(`computeVisiblePerSlot` — 그리는 칸 · 성긴 칸 · 블록 칸)
        uint32 _lodStatePerSlot{ 0 }; ///< 슬롯당 LOD 전환 상태 칸(GPUScene 칸 수, LOD 그룹이 없으면 0)

        /**
         * @brief 차례 보존 압축(gpu_cull.hlsl 머리말)의 블록 칸 수입니다. 배치 b 의 블록은 `computeBlockStart` 부터 가시 구간 칸 수 / 64(올림) 개다.
         * @param visibleCount 가시 구간의 합(`GPUSceneSnapshot::getVisibleSlotCount`)
         */
        static constexpr uint32 computeBlockWords( uint32 visibleCount, uint32 batchCount ) { return ( visibleCount >> SW_CULL_COMPACT_BLOCK_SHIFT ) + batchCount; }
        /** @brief 슬롯 하나의 가시 목록 칸 수입니다 — 그리는 칸 V, 성긴 칸 V, 블록 개수 W, 블록 시작 W(언리얼 FInstanceCullingContext 의 압축 전 목록 · 블록 표 자리). */
        static constexpr uint32 computeVisiblePerSlot( uint32 visibleCount, uint32 batchCount ) { return 2u * visibleCount + 2u * computeBlockWords( visibleCount, batchCount ); }
        /** @brief 되돌리기 커널(gpu_cull.hlsl `SW_CULL_RESET_ARGS`)의 행마다 스레드 수입니다 — 성긴 칸 · 블록 개수 칸마다 하나. W 가 배치 수를 품어 배치마다의 개수 칸도 덮는다. */
        static constexpr uint32 computeResetThreadCount( uint32 visibleCount, uint32 batchCount ) { return visibleCount + computeBlockWords( visibleCount, batchCount ); }

        uint32 getArgsBase( uint32 slot ) const { return slot * _argsPerSlot; }
        uint32 getVisibleBase( uint32 slot ) const { return slot * _visiblePerSlot; }
        uint32 getLODStateBase( uint32 slot ) const { return slot * _lodStatePerSlot; }
        uint32 getArgsCount() const { return _slotCount * _argsPerSlot; }
        uint32 getVisibleCount() const { return _slotCount * _visiblePerSlot; }
        uint32 getLODStateCount() const { return _slotCount * _lodStatePerSlot; }
    };

    /**
     * @brief 컬링 슬롯 하나가 그리는 패스와 거르는 비트입니다. 슬롯을 나누는 쪽(`FrameRenderer::assignCullSlots`)이 프레임마다 정한다.
     * @details GPU 컬링(`GPUCullView::_visibility`, scene_compute_params.hlsli)과 컬링이 없는 길(`GPUScene::CPUFilteredSlots`)이 이 값 하나를 같은 판정(`GPUInstance::isVisibleInView`)으로 읽어
     *          두 길이 같은 인스턴스를 그린다. 카메라 행은 렌더 레이어, 그림자 행은 빛의 조명 채널로 거른다. 두 마스크는 인스턴스 플래그의 다른 비트라
     *          만드는 함수를 둘로 나눠 마스크를 다른 칸으로 잘못 밀 수 없게 한다.
     */
    struct SW_API GPUCullSlotVisibility
    {
        /** @brief 모든 레이어를 보는 메인 패스 행입니다(아직 정하지 않은 슬롯의 값). */
        GPUCullSlotVisibility() = default;
        /** @brief 카메라 · 캡처 · 비 가림 행입니다. 그릴 것의 렌더 레이어가 @p renderLayerMask 와 겹치면 센다. */
        static GPUCullSlotVisibility makeView( GPUInstance::Flag pass, uint32 renderLayerMask ) { return GPUCullSlotVisibility{ pass, GPUInstance::makeViewLayerBits( renderLayerMask ) }; }
        /** @brief 그림자 행입니다. 그릴 것의 조명 채널이 빛의 @p lightingChannels 와 겹치면 센다(카메라 레이어는 보지 않는다). */
        static GPUCullSlotVisibility makeShadow( uint32 lightingChannels )
        {
            return GPUCullSlotVisibility{ GPUInstance::Flag::Shadow, GPUInstance::makeLightingChannelBits( lightingChannels ) };
        }

        /** @brief 행의 패스 비트입니다(셰이더 `_visibility.x`). */
        GPUInstance::Flag getPass() const { return _pass; }
        /** @brief 인스턴스 플래그 자리로 민 행 비트입니다(셰이더 `_visibility.y`). */
        uint32 getViewBits() const { return _viewBits; }
        bool   isVisible( uint32 instanceFlags ) const { return GPUInstance::isVisibleInView( instanceFlags, _pass, _viewBits ); }
        bool   operator==( const GPUCullSlotVisibility& other ) const { return _pass == other._pass && _viewBits == other._viewBits; }
        bool   operator!=( const GPUCullSlotVisibility& other ) const { return ( *this == other ) == false; }

    private:
        GPUCullSlotVisibility( GPUInstance::Flag pass, uint32 viewBits )
            : _pass{ pass }
            , _viewBits{ viewBits }
        {
        }

    private:
        GPUInstance::Flag _pass{ GPUInstance::Flag::MainPass };
        uint32            _viewBits{ GPUInstance::makeViewLayerBits( GPUInstance::kAllLayers ) };
    };

    /**
     * @brief 배치의 가시 목록 정렬 방식입니다.
     * @details 컬링이 압축을 하면 슬롯 번호가 원자 연산의 완료 순서로 정해진다. 불투명은 상관없지만
     *          투명은 그 순서가 곧 블렌딩 순서다. 그래서 투명은 컬링 뒤에 GPU 에서 CPU 정렬 순서로 되돌린다
     *          (instance_sort.hlsl. 인스턴스 번호가 곧 CPU 가 정한 그리는 순서다). 한 워크그룹에 담기지 않는 큰 배치는 같은 정렬을 여러 디스패치로 한다.
     */
    ENUM()
    enum class GPUBatchSortMode : uint32
    {
        None      = 0, ///< 불투명. 압축만 하고 순서는 상관없다.
        OneGroup  = 1, ///< 압축한 뒤 워크그룹 하나가 CPU 정렬 순서(인스턴스 번호)로 되돌린다(투명 기본, instance_sort.hlsl).
        MultiPass = 2, ///< 워크그룹 하나에 담기지 않는 큰 투명 배치 — 같은 되돌리기를 배치마다 여러 디스패치로 한다(`GPUScene::collectSortStages`).
    };

    /// @brief 워크그룹 하나가 정렬할 수 있는 인스턴스 수이자 다단 정렬의 블록 크기입니다(instance_sort.hlsl 의 SW_SORT_MAX_ELEMENTS 와 같은 정의).
    inline constexpr uint32 kGPUSortMaxElements = SW_GPU_SORT_GROUP_ELEMENTS;
    /// @brief 간접 인자 압축 구간의 배치 수 상한 · 하한입니다(`GPUScene::collectCompactSegments`).
    inline constexpr uint32 kMaxCompactSegment = 64;
    inline constexpr uint32 kMinCompactSegment = 4;

    /** @brief 다단 정렬(instance_sort.hlsl 의 `SW_SORT_MULTI_PASS`)의 단계 종류입니다. 값은 셰이더의 kSortStage* 와 같은 정의(binding_slots.hlsli)다. */
    ENUM()
    enum class GPUSortStepType : uint32
    {
        Block    = SW_SORT_STAGE_BLOCK,    ///< 블록(`kGPUSortMaxElements` 칸)마다 그룹공유 정렬
        Flip     = SW_SORT_STAGE_FLIP,     ///< 블록 합치기의 첫 비교(뒤 절반을 뒤집어 견준다)
        Distance = SW_SORT_STAGE_DISTANCE, ///< 블록 크기 이상의 거리 비교
        Merge    = SW_SORT_STAGE_MERGE,    ///< 블록 절반부터 1 까지의 거리 비교를 블록 안에서
        Resolve  = SW_SORT_STAGE_RESOLVE,  ///< 차례 → 칸
    };

    /** @brief 다단 정렬의 디스패치 하나입니다. */
    struct GPUSortStep
    {
        GPUSortStepType _type{ GPUSortStepType::Block };
        uint32          _span{ 0 };        ///< 뒤집기의 블록 칸 수 · 펼치기의 거리
        uint32          _threadCount{ 0 }; ///< 디스패치 스레드 수(그룹 크기의 배수가 아니면 올림한다 — 셰이더가 개수 밖을 건너뛴다)
    };

    /**
     * @brief 배치 테이블의 원소 하나입니다. 컬링 컴퓨트(t1)와 정점 셰이더(`g_SwBatches`, t9)가 같은 테이블을 읽습니다.
     * @details 컬링은 배치의 인스턴스 구간으로 "이 배치의 가시 목록은 어디서 시작하나" 를 알고, 정점 셰이더는 모프와 정점 풀 오프셋을 읽는다.
     *          칸은 셰이더와 함께 컴파일하는 `BatchData`(batch_data.hlsli) 하나에 적는다.
     */
    using GPUBatchInfo = shadermath::BatchData;

    /**
     * @class GPUScene
     * @brief 렌더 스레드가 영속적으로 소유하는 씬 GPU 상태입니다. 매 프레임 패킷의 스냅샷을 받아(`applyCPUSnapshot`) 올립니다(`upload`).
     * @details GPU 버퍼와 핸들은 프레임을 넘어 재사용한다. GPU 상태까지 통째로 바꿔 끼우면 직전 프레임에 올린 버퍼를
     *          `releaseGPU` 없이 잃어 매 프레임 새로 만드는 리크가 된다. 그래서 스냅샷만 교체하고 GPU 쪽은 여기에 남긴다.
     */
    REFLECT( DevReflect )
    class SW_API GPUScene
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 다단 정렬이 필요한 투명 배치 하나입니다. 배치 표를 올릴 때의 값이다 — 배치가 없는 씬은 표를 올리지 않으므로 지금 스냅샷의 배치 목록에서 되찾지 않는다. */
        struct MultiPassSortBatch
        {
            uint32 _batchIndex{ 0 };    ///< 올린 배치 표의 번호
            uint32 _instanceCount{ 0 }; ///< 그 배치의 인스턴스 수
        };

        /**
         * @class CPUFilteredSlots
         * @brief 컬링이 없는 길(GPU 가 개수를 채우지 않는 업로드)이 슬롯마다 거른 목록과 그 버퍼입니다.
         * @details 정점 셰이더는 두 길 모두 가시 목록 자리(`g_SwVisibleInstanceIDs`)에서 칸을 읽는다. 모든 인스턴스가 통과하는 슬롯은 차례 → 칸 목록을 그대로 읽고,
         *          거르는 슬롯은 같은 (패스, 레이어) 끼리 하나씩인 거른 목록을 읽는다(언리얼이 GPUScene 없는 길에서 뷰마다 보이는 프리미티브 목록을 CPU 로 모으는 자리).
         *          거르는 슬롯이 없으면 목록이 비고, 부르는 쪽은 차례 → 칸 목록을 건다(`getCPUFilteredInstanceList`).
         */
        class SW_API CPUFilteredSlots
        {
        public:
            /// @brief 목록 안에서 배치 하나의 구간입니다(간접 인자의 시작 인스턴스 · 개수).
            struct Range
            {
                uint32 _start{ 0 };
                uint32 _count{ 0 };
            };

            /**
             * @brief 목록을 다시 만듭니다(CPU 만 — 올리기는 `refresh`). 슬롯마다 차례 구간 [배치 인스턴스 시작, + 개수) 에서 `GPUCullSlotVisibility::isVisible` 를 통과한 칸만 차례대로 남긴다(투명 순서 그대로).
             * @details 모든 인스턴스가 함께 가진 비트로 슬롯을 먼저 본다 — 기본 장면(모든 패스 · 레이어 0, 카메라 모든 레이어)은 목록을 만들지 않고 끝난다.
             *          같은 (패스, 레이어) 슬롯은 목록 하나를 나눠 쓴다. 차례 목록 @p pListOrder 가 없으면 차례가 곧 칸이다.
             */
            void collect( const vector<GPUInstance>& listInstance, const vector<uint32>* pListOrder, uint32 orderCount, vector_reference<const GPUMeshBatch> listBatch,
                          vector_reference<const GPUCullSlotVisibility> listSlot );
            /** @brief @p snapshot 의 목록을 다시 만들어 올립니다. 올리지 못하면 거르는 슬롯은 이번에 그리지 않고(`skipFilteredSlots`) 다음 업로드가 다시 하게 둡니다(`isDirty`). */
            void refresh( const RHIUploadPhase& phase, const GPUSceneSnapshot& snapshot, vector_reference<const GPUCullSlotVisibility> listSlot );
            /**
             * @brief 목록을 올리지 못한 프레임에 거르는 슬롯이 아무것도 그리지 않게 합니다. 거르지 않는 슬롯은 차례 → 칸 목록을 그대로 읽는다.
             * @details 걸 목록을 비우고 열쇠마다 배치 구간의 개수를 0 으로 둔다. 슬롯 → 열쇠는 남긴다. 마스크 없이 그리는 폴백은 숨긴 레이어 · 그림자를 끈 물체를 보이게 한다.
             */
            void skipFilteredSlots();
            /** @brief 목록을 비웁니다(GPU 가 개수를 채우는 업로드 — 그 길은 컬링이 거른다). 버퍼는 남긴다. */
            void clear();
            /** @brief 슬롯의 패스 · 레이어가 바뀌었습니다. 다음 업로드가 목록을 다시 거릅니다. */
            void markDirty() { _bDirty = SW_TRUE; }
            /** @brief 버퍼를 놓고 목록을 비웁니다. 다음 업로드가 다시 만든다. */
            void release( IRHIDevice* pDevice );

            /** @brief 스냅샷이 그대로여도 다음 업로드가 목록을 다시 걸러야 하면 true 입니다. */
            bool isDirty() const { return _bDirty != SW_FALSE; }
            /** @brief 걸 목록입니다: 앞 차례 수만큼은 차례 → 칸 그대로, 그 뒤로 열쇠마다 배치 순으로 거른 칸. 거르는 슬롯이 없으면 비어 있다. */
            const vector<uint32>& getEntries() const { return _listEntry; }
            /** @brief `getEntries` 를 올린 버퍼입니다. */
            const RHIStructuredBuffer& getBuffer() const { return _buffer; }
            /** @brief 거르는 슬롯 @p slot 의 배치마다의 구간입니다. 거르지 않는 슬롯이면 비어 있고, 그 슬롯은 배치의 인스턴스 구간을 그대로 읽는다. */
            vector_reference<const Range> findSlotRanges( uint32 slot ) const;

        private:
            /// @brief `_listSlotKey` 에서 거르지 않는 슬롯입니다.
            static constexpr uint32 kUnfiltered = ~0u;

            vector<uint32>                _listEntry;    ///< 걸 목록(`getEntries`)
            vector<uint32>                _listSlotKey;  ///< 슬롯마다 열쇠 번호(`_listKey`), 거르지 않으면 `kUnfiltered`
            vector<GPUCullSlotVisibility> _listKey;      ///< 거르는 (패스, 레이어)
            vector<Range>                 _listKeyBatch; ///< 열쇠 × 배치 수 — 열쇠 k 의 배치 b 구간은 `k × _batchCount + b`
            uint32                        _batchCount{ 0 };
            uint8                         _bDirty{ SW_TRUE };
            RHIStructuredBuffer           _buffer; ///< `_listEntry` 를 올린 버퍼
        };

        GPUScene()  = default;
        ~GPUScene() = default;

        GPUScene( GPUScene&& )            = delete; ///< 워커가 멤버를 빌려 계산한다(`_motionHistory`) — 옮기지 않는다
        GPUScene& operator=( GPUScene&& ) = delete;

        GPUScene( const GPUScene& )            = delete;
        GPUScene& operator=( const GPUScene& ) = delete;

        /** @brief 스냅샷과 그 안의 소유권을 해제하고 개수를 0으로 되돌립니다. GPU 버퍼는 `releaseGPU` 가 해제합니다. */
        void clear();
        /**
         * @brief 패킷의 스냅샷을 받아 갑니다. 맞바꾸기라서 받는 쪽의 지난 스냅샷이 패킷 쪽으로 돌아갑니다.
         *        GPU 핸들, 용량, 간접 개수 같은 RT 소유 상태는 타입이 달라 건드릴 수 없습니다.
         * @details 옮기기(move)만 하면 패킷 쪽 저장소가 비어, 다음에 GT 가 그 슬롯을 다시 채울 때 모두 새로
         *          할당한다. 맞바꾸면 저장소가 GT, 링, RT, 링, GT 순으로 돌아 용량이 남는다(프레임당 할당 0).
         */
        void applyCPUSnapshot( GPUSceneSnapshot& snapshot );
        /**
         * @brief 스냅샷을 GPU 에 올립니다(RT). 인스턴스 버퍼, 배치 테이블, 간접 인자, 머티리얼 그룹 버퍼, 정점 풀을 맞춥니다.
         *        인스턴스 버퍼와 메인 뷰 간접 인자가 모두 있으면 true 를 반환합니다.
         */
        bool upload( const RHIUploadPhase& phase, uint32 meshPoolMaxVertices );
        /**
         * @brief 프레임 업로드 단계 — 정점 풀이 쌓은 GPU 복사(렌더 프록시 → 풀, 옛 풀 → 새 풀)를 @p cmd 에 기록합니다. 실행기가 파이프라인과 무관하게 첫 리스트 앞에서 부른다(`FrameRecorder::submitGraph`).
         */
        void recordFrameUploads( IRHICommandList& cmd, IRHIDevice& device );
        /** @brief 지금 스냅샷의 메시(동적 메시 밖)를 게임 스레드가 넘기기 전에 만들었는지입니다(`GPUSceneSnapshot::_bMeshesCreatedBeforeHandoff`) — 렌더 스레드는 다시 만들지 않는다. */
        bool isEveryMeshCreatedBeforeHandoff() const { return _snapshot._bMeshesCreatedBeforeHandoff == SW_TRUE; }
        /** @brief GPU 버퍼를 해제합니다. */
        void releaseGPU( IRHIDevice* pDevice );

        /** @brief 칸 순 인스턴스 목록입니다(원소 번호가 GPUScene 칸, 구멍 포함). 그리는 순서는 차례 → 칸 목록(`getInstanceOrderBuffer`)이 정한다. */
        const vector<GPUInstance>& getInstances() const { return _snapshot.getInstances(); }
        /** @brief GPUScene 칸 수(칸 순 인스턴스 버퍼의 원소 수, 구멍 포함)입니다. 정점 셰이더가 읽는 인스턴스 번호의 범위다. */
        uint32 getInstanceSlotCount() const { return static_cast<uint32>( _snapshot.getInstances().size() ); }
        /** @brief 그리는 차례의 수(배치에 실린 인스턴스 수)입니다. 컬링은 차례마다 스레드 하나를 돈다. */
        uint32 getInstanceOrderCount() const { return _snapshot.getInstanceOrderCount(); }
        /**
         * @brief 차례 → 칸 목록 버퍼입니다(원소 `uint32`, 차례 수만큼). 컬링(`gpu_cull.hlsl` · `instance_sort.hlsl` 의 t3)이 차례의 칸을 읽고,
         *        컬링이 없는 길은 이 버퍼를 가시 목록 자리(`g_SwVisibleInstanceIDs`)에 건다 — 정점 셰이더가 두 길을 같은 형식으로 읽는다.
         */
        const RHIStructuredBuffer& getInstanceOrderBuffer() const { return _instanceOrder; }
        /**
         * @brief 컬링 뷰 @p view 의 LOD 전환 상태를 이번 컬링에서 비워야 하면 true 를 반환하고 비운 것으로 기록합니다(상태 버퍼를 새로 만들었다).
         */
        bool takeLODStateReset( uint32 cullViewIndex );
        /** @brief 컬링 뷰 @p view 에 LOD 전환 상태 버퍼가 있으면 true 입니다(LOD 그룹이 있고 버퍼를 만들었다). */
        bool hasLODState( uint32 cullViewIndex ) const
        {
            return cullViewIndex < _cullLayout._slotCount && _cullLayout._lodStatePerSlot > 0 && _cullLODState._uav != kInvalidDescriptorIndex &&
                   _cullLODState._capacityElements >= _cullLayout.getLODStateCount();
        }
        /** @brief LOD 단계 전환의 크로스페이드 시간(초)입니다. 0 이면 크로스페이드가 없다(`GPUSceneSnapshot::_lodCrossfade`). */
        Duration getLODCrossfadeSeconds() const { return _snapshot._lodCrossfade; }
        /** @brief 불투명 배치에 있는 강조 방식 비트의 합입니다(`GPUSceneSnapshot::_highlightStyleMask`). 강조 패스가 자기 비트가 없으면 렌더 패스를 열지 않는다. */
        uint8 getHighlightStyleMask() const { return _snapshot._highlightStyleMask; }
        /** @brief 가시 목록의 칸 수입니다(`GPUSceneSnapshot::getVisibleSlotCount`). */
        uint32 getVisibleSlotCount() const { return _snapshot.getVisibleSlotCount(); }
        /**
         * @brief GPU 회전을 요청한(시드가 0이 아닌) 인스턴스 수입니다.
         * @details 0이면 애니메이션 디스패치를 통째로 건너뛴다. 그러지 않으면 회전을 쓰지 않는 씬도 매 프레임
         *          인스턴스당 96바이트를 읽고 아무 일도 하지 않는다.
         */
        uint32 getSpinInstanceCount() const { return _snapshot._spinInstanceCount; }
        /** @brief 이번 프레임 스킨드 메시마다의 팔레트 구간입니다. */
        const vector<GPUSkinPalette>& getSkinPalettes() const { return _snapshot._listSkinPalette; }
        /** @brief 이번 프레임 스킨 팔레트 행입니다. 없으면 nullptr 입니다. */
        const vector<float4>* findSkinPaletteRows() const { return _snapshot._pListSkinPaletteRow.get(); }
        /** @brief 이번 프레임 모프 가중치입니다. 없으면 nullptr 입니다. */
        const vector<float32>* findMorphWeights() const { return _snapshot._pListMorphWeight.get(); }
        /** @brief 모든 배치(불투명 다음 투명)를 반환합니다. 간접 슬롯 순서와 같으며, 모프 풀 구성이 이 목록을 봅니다. */
        const vector<GPUMeshBatch>& getAllBatches() const { return _snapshot.getAllBatches(); }
        /** @brief 불투명 배치 구간(모든 배치의 앞쪽)을 반환합니다. */
        vector_reference<const GPUMeshBatch> getOpaqueBatches() const { return _snapshot.getOpaqueBatches(); }
        /** @brief 투명 배치 구간(모든 배치의 뒤쪽)을 반환합니다. */
        vector_reference<const GPUMeshBatch> getTransparentBatches() const { return _snapshot.getTransparentBatches(); }
        /** @brief 모든 배치의 렌더 쪽 값(`GPUMeshBatchBinding`)입니다. `getAllBatches` 와 같은 번호 · 같은 길이입니다. */
        const vector<GPUMeshBatchBinding>& getBatchBindings() const { return _listBatchBinding; }
        /** @brief 불투명 배치 구간의 렌더 쪽 값입니다(`getOpaqueBatches` 와 같은 구간). */
        vector_reference<const GPUMeshBatchBinding> getOpaqueBatchBindings() const
        {
            return vector_reference<const GPUMeshBatchBinding>( _listBatchBinding ).first( _snapshot.getOpaqueBatchCount() );
        }
        /** @brief 투명 배치 구간의 렌더 쪽 값입니다(`getTransparentBatches` 와 같은 구간). */
        vector_reference<const GPUMeshBatchBinding> getTransparentBatchBindings() const
        {
            return vector_reference<const GPUMeshBatchBinding>( _listBatchBinding ).subspan( _snapshot.getOpaqueBatchCount() );
        }
        /** @brief 방출기마다의 입자 그리기(주 시점에서 먼 것부터)를 반환합니다. */
        const vector<GPUParticleBatch>& getParticleBatches() const { return _snapshot._particles._listBatch; }
        /** @brief GPU 로 시뮬레이션하는 메시 방출기들(인스턴스 칸 목록)을 반환합니다. */
        const vector<GPUVFXMeshEmitter>& getVFXMeshEmitters() const { return _snapshot._particles._listMeshEmitter; }
        /** @brief 주 시점에서 입자 그리기의 순서와 메시 투명 배치 사이의 자리를 반환합니다(`GPUSceneSnapshot::Particles::_listSlot`). */
        const vector<GPUTransparentParticleSlot>& getParticleSlots() const { return _snapshot._particles._listSlot; }
        /** @brief 방출기 안 입자의 그리는 순서 목록입니다(`GPUSceneSnapshot::Particles::_listOrder` — 자리의 `_order` 구간이 가리킨다). */
        const vector<uint32>& getParticleOrder() const { return _snapshot._particles._listOrder; }
        /** @brief GPU 방출기의 정렬 일입니다(`GPUSceneSnapshot::Particles::_listGPUSort`). */
        const vector<VFXGPUParticleSortJob>& getGPUParticleSortJobs() const { return _snapshot._particles._listGPUSort; }
        /** @brief GPU 순서 버퍼가 담아야 할 칸 수입니다. */
        uint32 getGPUParticleOrderCount() const { return _snapshot._particles._gpuOrderCount; }
        /** @brief 이 추가 뷰의 투명 순서(스냅샷이 싣고 온 것)입니다. 없으면 nullptr 입니다. */
        const GPUViewTransparentOrder* findViewTransparentOrder( uint64 viewID ) const;
        /** @brief 셰이더 타입별 머티리얼 데이터 그룹(CPU 스냅샷)을 반환합니다. */
        const vector<GPUMaterialGroup>& getMaterialGroups() const { return _snapshot.getMaterialGroups(); }
        /** @brief 퍼뮤테이션 하나를 얻습니다. 인덱스가 없으면 nullptr 입니다. */
        const GPUShaderPermutation* findShaderPermutation( uint32 index ) const
        {
            const vector<GPUShaderPermutation>* pList = _snapshot._pListShaderPermutation.get();
            return ( pList != nullptr && index < pList->size() ) ? &( *pList )[index] : nullptr;
        }
        /**
         * @brief 배치마다 모프 풀 구간을 기록합니다(RT 전용).
         * @details GT 는 GPU 풀을 모른다(스냅샷 소유 규칙). 그래서 RT 가 프레임마다 채운다.
         *          세 목록(불투명, 투명, 전체)이 같은 배치를 따로 가지고 있으므로 모두 채워야 한다.
         */
        void assignMorphBases( const GPUDeformPool& pool );
        /** @brief 배치마다 정점 애니메이션(VAT) 테이블의 첫 원소를 기록합니다. `assignMorphBases` 와 같은 방식으로 세 목록 모두에 적용합니다. */
        void assignVertexAnimationBases( const GPUVertexAnimationPool& pool );
        /** @brief 이번 프레임 VAT 시계(초)입니다. 스냅샷에 실려 온 게임 스레드의 군중 시계입니다. */
        float32 getVertexAnimationTime() const { return _snapshot._vertexAnimationTime; }
        /** @brief 셰이더로 보내는 시간을 접는 주기(초)입니다. 스냅샷에 실려 온 설정 값입니다(`GPUSceneSnapshot::_shaderTimeRolloverSeconds`). */
        float64 getShaderTimeRolloverSeconds() const { return _snapshot._shaderTimeRolloverSeconds; }
        /** @brief 정적 그림자 세대입니다(`GPUSceneSnapshot::_staticShadowGeneration`). 그림자 캐시가 캐시 층을 다시 그릴지 정한다. */
        uint64 getStaticShadowGeneration() const { return _snapshot._staticShadowGeneration; }

        /**
         * @brief 칸 순 인스턴스 구조 버퍼입니다(핸들 · SRV · 크기). 프레임 그래프 표가 크기와 함께 등록한다(`RenderGraphImportedResourceTable::registerBuffer`).
         * @details `_uav` 는 instance_animation.hlsl 이 월드 행렬에 회전을 더하는 경로다. 백엔드가 구조 버퍼 UAV 를 만들지 못하면
         *          kInvalidDescriptorIndex 이고, 그러면 애니메이션 패스가 통째로 생략된다(그리기는 그대로).
         */
        const RHIStructuredBuffer& getInstanceBuffer() const { return _instances; }
        /** @brief 컬링 슬롯들의 구간입니다. 뷰 번호 n 의 시점이 슬롯 2n, 그림자가 2n + 1 이다(`kCullSlotsPerView`, 주 시점이 뷰 0 번). */
        const GPUCullLayout& getCullLayout() const { return _cullLayout; }
        /** @brief 모든 슬롯의 간접 인자입니다(원시 버퍼, 원소 `RHIDrawIndexedIndirectCommand`, 슬롯 구간 `GPUCullLayout::getArgsBase`). */
        const RHIStructuredBuffer& getCullArgs() const { return _cullArgs; }
        /** @brief 모든 슬롯의 가시 목록입니다(원소 `uint32`, 슬롯 구간 `GPUCullLayout::getVisibleBase`). */
        const RHIStructuredBuffer& getCullVisibleInstances() const { return _cullVisible; }
        /** @brief 모든 슬롯의 LOD 전환 상태입니다(`gpu_cull.hlsl` `g_LODState`, 슬롯 구간 `GPUCullLayout::getLODStateBase`). LOD 그룹이 있을 때만 만든다. */
        const RHIStructuredBuffer& getCullLODState() const { return _cullLODState; }
        /** @brief 슬롯 @p cullViewIndex 의 구간이 지금 버퍼 안에 있어 컬링 · 그리기가 쓸 수 있으면 true 입니다. 슬롯 수를 늘린 뒤 다음 업로드 전에는 false 다. */
        bool isCullSlotReady( uint32 cullViewIndex ) const
        {
            return cullViewIndex < _cullLayout._slotCount && _cullArgs._uav != kInvalidDescriptorIndex && _cullVisible._uav != kInvalidDescriptorIndex &&
                   _cullArgs._capacityElements >= _cullLayout.getArgsCount() && _cullVisible._capacityElements >= _cullLayout.getVisibleCount();
        }
        /**
         * @brief 이번 프레임의 컬링 슬롯을 정합니다. 슬롯 수는 @p listSlot 의 길이이고(주 시점 두 칸 이상), 원소가 그 슬롯이 그리는 패스와 보는 레이어입니다. 업로드 전에 RT 가 부릅니다.
         * @details 슬롯마다 간접 인자와 가시 목록이 따로 있어야 한다. 컬링은 개수를 0에서 세므로 두 뷰가 한 슬롯을 나눠 쓰면 앞 뷰의 개수 위에 뒤 뷰가 더한다.
         *          수와 값을 한 목록으로 받아 값을 정하지 않은 슬롯이나 슬롯 밖에 정한 값이 생기지 않는다. 늘면 다음 업로드가 새 슬롯의 구간을 만든다.
         *          GPU 컬링은 디스패치할 때 값을 읽고, 컬링이 없는 길은 값이 바뀐 업로드에서 슬롯 목록을 다시 거른다(`CPUFilteredSlots::refresh`).
         */
        void setCullSlots( const vector<GPUCullSlotVisibility>& listSlot );
        /** @brief 슬롯 @p cullViewIndex 의 패스 · 레이어입니다. 슬롯 밖이면 범위 검사가 멈춘다(`setCullSlots` 로 정한 슬롯만 읽는다). */
        const GPUCullSlotVisibility& getCullSlotVisibility( uint32 cullViewIndex ) const;
        /**
         * @brief 컬링이 없는 길에서 가시 목록 자리(`g_SwVisibleInstanceIDs`)에 거는 버퍼입니다. 거르는 슬롯이 있으면 슬롯별 목록, 없으면 차례 → 칸 목록(`getInstanceOrderBuffer`)이다.
         */
        const RHIStructuredBuffer& getCPUFilteredInstanceList() const { return _cpuFiltered.getEntries().empty() ? _instanceOrder : _cpuFiltered.getBuffer(); }
        /** @brief `getCPUFilteredInstanceList` 의 원소 수입니다. */
        uint32 getCPUFilteredInstanceListCount() const { return _cpuFiltered.getEntries().empty() ? getInstanceOrderCount() : static_cast<uint32>( _cpuFiltered.getEntries().size() ); }
        /** @brief 배치 테이블 구조 버퍼입니다. SRV 는 컬링 컴퓨트 t1 · 그래픽스 t9 g_SwBatches 가 읽는다. */
        const RHIStructuredBuffer& getBatchInfoBuffer() const { return _batchInfo; }
        /** @brief 배치 [@p first, +@p count) 를 압축 구간 여럿으로 빈틈없이 나눌 수 있으면 true 입니다 — 아니면 원래 인자로 그린다. */
        static bool isCompactSegmentSpan( const vector<uint32>& listSegmentCount, uint32 first, uint32 count );
        /** @brief 이번 프레임의 간접 인자가 압축 구간을 가지면(컬링이 개수를 만들고 구간이 하나라도 있다) true 입니다. */
        bool hasCompactSegments() const { return _bGPUFillsIndirectCounts != SW_FALSE && _bHasCompactSegments != SW_FALSE; }
        /** @brief 배치마다의 압축 구간 배치 수입니다(`collectCompactSegments`). */
        const vector<uint32>& getCompactSegmentCounts() const { return _listCompactSegmentCount; }
        /** @brief 구간 머리 @p head 의 모은 인자가 시작하는 원소 번호입니다(간접 인자 버퍼). */
        uint32 getCompactArgsElement( uint32 head ) const { return _indirectCommandCount + head; }
        /** @brief 구간 머리 @p head 의 개수가 적힌 원소 번호입니다(원소의 첫 칸). */
        uint32 getCompactCountElement( uint32 head ) const { return 2u * _indirectCommandCount + head; }
        /** @brief 다단 정렬이 필요한 투명 배치(`GPUBatchSortMode::MultiPass`)입니다(배치 번호 오름차순, 보통 비어 있다). */
        const vector<MultiPassSortBatch>& getMultiPassSortBatches() const { return _listMultiPassSortBatch; }
        /**
         * @brief 인스턴스 @p count 개짜리 배치를 정렬하는 단계를 차례로 적습니다(블록 정렬 → 블록을 두 배씩 합치기 → 차례를 칸으로). 앞 내용은 지운다.
         * @details 비교가 모두 오름차순인 바이토닉이라 개수 뒤의 칸을 무한대로 보고 건너뛰면 된다. 단계 사이에는 가시 목록의 UAV 배리어가 필요하다.
         */
        static void collectSortStages( uint32 count, vector<GPUSortStep>& outListStage );
        /** @brief 인스턴스 슬롯 스트림 정점 버퍼(슬롯 1)를 반환합니다. 0이면 아직 없습니다. */
        RHIBufferHandle getInstanceSlotStream() const { return _instanceSlotStream._buffer; }
        /**
         * @brief 정점 풀을 쓸지 정합니다(기본 켬). 끄면 배치가 자기 정점 버퍼로 그립니다(startVertex 0). 진단과 A/B 비교용입니다.
         * @details 풀을 켠 이미지와 끈 이미지는 같아야 한다. 다르면 백엔드가 간접 인자의 startVertex 나 SV_VertexID 를 다르게
         *          처리하는 것이다(binding.hlsli MorphPool::computeElement 의 API 차이 참고).
         */
        void setVertexPoolEnabled( bool bEnabled );
        /** @brief meshlet 컬링을 쓸지 정합니다(설정 `gv_meshletCulling`). 일은 GPU 가 개수를 만들고 개수 버퍼 간접 드로우가 있을 때만 생깁니다. */
        void setMeshletCulling( bool bEnabled );
        /** @brief 이번 배치 표의 meshlet 컬링 일입니다. 일이 있는 배치는 `GPUMeshBatchBinding::_meshletJob` 이 그 번호를 가리킨다. */
        const GPUMeshletCulling& getMeshletCulling() const { return _meshletCulling; }
        /** @brief 모은 meshlet 구조 버퍼입니다(`meshlet_cull.hlsl` `g_Meshlets`). */
        const RHIStructuredBuffer& getMeshletBuffer() const { return _meshletBuffer; }
        /** @brief 간접 인자 버퍼에서 meshlet 뷰 @p meshletView 의 인자 구간이 시작하는 원소입니다(모든 슬롯 구간 뒤에 뷰 차례로 붙는다 — `GPUMeshletCulling::kViewCount`). */
        uint32 getMeshletArgsBase( uint32 meshletView ) const { return _cullLayout.getArgsCount() + meshletView * _meshletCulling.getArgsCount(); }
        /**
         * @brief 간접 인자의 인스턴스 개수를 CPU 가 채울지, 컴퓨트가 만들지 정합니다.
         * @details true 면 배치 표가 바뀐 업로드에서 개수를 0으로 올리고, 그 뒤 프레임마다의 0 되돌리기는 컬링 앞의 GPU 커널이 한다(CPU 는 올리지 않는다).
         *          컬링 컴퓨트가 InterlockedAdd 로 채우기 때문이다. 컬링이 없으면 CPU 가 채운 개수 그대로 그려야 하므로 false 여야 한다.
         *          FrameRenderer 가 매 프레임 실제 컬링 가능 여부를 보고 정한다.
         */
        void setIndirectCountsFilledByGPU( bool bByGPU );
        /**
         * @brief 마지막 upload 가 실제로 개수를 컴퓨트에 맡겼는지 반환합니다.
         * @details "원한다" 와 "실제로 된다" 는 다르다. 가시 목록이나 배치 구간 버퍼를 만들지 못했으면
         *          개수를 0으로 올리지 않는다. 컬링 디스패치와 가시 목록 바인딩은 이 값을 따라야
         *          한다. 둘이 어긋나면 개수 0짜리 인자로 그리거나(빈 화면), 갱신되지 않은 목록을 읽는다.
         */
        bool isIndirectCountGPUFilled() const { return _bGPUFillsIndirectCounts != SW_FALSE; }
        /** @brief 간접 커맨드 개수를 반환합니다. */
        uint32 getIndirectCommandCount() const { return _indirectCommandCount; }
        /** @brief 인스턴스 버퍼가 GPU 에 올라갔는지 반환합니다. */
        bool isUploaded() const { return _instances._buffer != nullptr; }
        /**
         * @brief 인스턴스마다의 지난 월드 행렬 버퍼(g_SwPreviousInstanceWorlds, t15 — 인스턴스 번호 순서, 원소 `float4x4`)입니다. 화면 속도의 지난 위치를 만든다.
         * @details 기록이 없는 칸은 모두 0(`GPUInstanceMotionHistory::isNoHistory`)이고 셰이더가 이번 행렬로 읽는다. 버퍼가 없으면 0 입니다.
         */
        const RHIStructuredBuffer& getPreviousInstanceWorldBuffer() const { return _previousInstanceWorlds; }
        /** @brief 지난 월드 행렬 버퍼의 원소 수(인스턴스 수)입니다. */
        uint32 getPreviousInstanceWorldCount() const { return _previousInstanceWorldCount; }
        /** @brief 지금 스냅샷(`applyCPUSnapshot`)에서 기록이 있는 물체가 하나라도 움직였으면 true 입니다. 카메라가 서 있어도 모션 블러를 끄지 않는 근거다(`FrameViewResources::applyViewPassSelection`). 움직임 계산이 돌고 있으면 기다립니다. */
        bool hasObjectMotion() const { return _motionHistory.hasObjectMotion(); }
        /**
         * @brief 배치 가운데 화면 왜곡 머티리얼(`kMaterialDistortionDefine`)이 있으면 true 입니다. 없으면 왜곡 누적 · 적용 패스가 비활성이다(쓰지 않을 때 비용이 없다).
         * @details 스냅샷을 적용할 때 정한다(`applyCPUSnapshot`) — 뷰 패스 고르기가 업로드보다 먼저 돌아, 업로드에서 정하면 왜곡이 처음 나타나는 프레임에 한 프레임 늦었다.
         */
        bool hasDistortionBatches() const { return _bDistortionBatches != SW_FALSE; }
        /** @brief 배치 가운데 굴절 머티리얼(`kMaterialRefractionDefine` — 물 · 유리)이 있으면 true 입니다. 없으면 반투명 패스가 장면 색 · 깊이 사본을 필요로 하지 않는다. `hasDistortionBatches` 와 같은 때 정한다. */
        bool hasRefractionBatches() const { return _bRefractionBatches != SW_FALSE; }
        /** @brief 배치 가운데 순서 무관 반투명 머티리얼(`kMaterialOrderIndependentDefine`)이 있으면 true 입니다. 없으면 가중 누적 · 합성이 돌지 않는다. `hasDistortionBatches` 와 같은 때 정한다. */
        bool hasOrderIndependentBatches() const { return _bOrderIndependentBatches != SW_FALSE; }
        /** @brief 배치 가운데 외곽선 머티리얼(`kMaterialOutlineDefine`)이 있으면 true 입니다. 없으면 메시 외곽선 패스(색 · 깊이)가 그릴 배치가 없다. `hasDistortionBatches` 와 같은 때 정한다. */
        bool hasOutlineBatches() const { return _bOutlineBatches != SW_FALSE; }
        /** @brief 투명 큐(메시 투명 배치 · 입자 자리)에 그릴 것이 있으면 true 입니다. 없으면 정렬 반투명 패스가 그릴 것이 없다(`FrameRecorder::drawTransparentQueue` 가 도는 두 목록이다). */
        bool hasTransparentQueue() const { return getTransparentBatches().empty() == false || getParticleSlots().empty() == false; }
        /**
         * @brief 굴절 · 왜곡 머티리얼 배치의 번호(`getAllBatches` 순서 = 간접 인자 번호)와 종류입니다. `hasDistortionBatches` 와 같은 때 정한다.
         * @details 주 시점 컬링이 그 배치를 그렸는지 몇 프레임 늦게 되읽어 보이지 않는 동안 그 패스를 뺀다(`PassVisibilityReadback`).
         */
        struct ScreenEffectBatch
        {
            uint32 _batchIndex{ 0 };
            uint8  _bRefraction{ SW_FALSE };
            uint8  _bDistortion{ SW_FALSE };
        };
        const vector<ScreenEffectBatch>& getScreenEffectBatches() const { return _listScreenEffectBatch; }
        /**
         * @brief 이번 프레임 GPU 컬링이 배치 @p batchIndex 를 그릴 수 있으면(인스턴스 하나라도 @p frustum 과 겹치면) true 입니다.
         * @details 컬링의 구 판정(`gpu_cull.hlsl` `isVisible`)과 같은 경계를 반지름을 조금 넓혀 본다. 틀리면 그리는 쪽으로 틀린다.
         *          CPU 가 경계를 모르는 배치(LOD 낮은 단계, GPU 메시 입자가 칸을 쓰는 불투명 배치, GPU 가 돌리는 인스턴스)는 true 다.
         */
        [[nodiscard]] bool mayDrawInFrustum( uint32 batchIndex, const Frustum& frustum ) const;
        /**
         * @brief 뷰마다 간접 인자 버퍼에서 컬링 통계를 적는 원소의 번호입니다 — 배치 구간(압축 구간이 있으면 세 구간) 바로 뒤 하나다.
         * @details 렌더 디버거가 켤 때만 컬링이 센다(gpu_cull.hlsl `g_CullStats` — `_indexCountPerInstance` 절두체 밖, `_instanceCount` 가림). 컴퓨트 쓰기 칸(u0..u3)이 모두 차서
         *          따로 버퍼를 걸 수 없어 이미 걸린 인자 버퍼 끝에 둔다.
         */
        uint32 getCullStatsArgumentIndex() const
        {
            const uint32 batchCount = static_cast<uint32>( _snapshot.getAllBatches().size() );
            return _bHasCompactSegments != SW_FALSE ? 3u * batchCount : batchCount;
        }

    private:
        /**
         * @class MaterialGroupBuffers
         * @brief 셰이더 타입(그룹)마다의 머티리얼 데이터 구조 버퍼입니다. 스냅샷을 넘어 재사용하고, 바뀐 원소만 올립니다.
         * @details 올린 바이트의 거울 · 올린 사본 · 올린 목록을 함께 들어, 올리기가 받아들여진 것만 "올렸다" 고 기록한다. 거절된 그룹은 다음 호출이 다시 낸다.
         */
        class MaterialGroupBuffers
        {
        public:
            /**
             * @brief 그룹마다 머티리얼 패킹 바이트를 원소 stride 로 이어 붙여 구조 버퍼에 올립니다(RT).
             * @details 그룹 목록이 지난번 올린 것과 같은 객체면(게임 스레드는 공유 중인 목록을 베껴 고친다) 아무것도 하지 않는다 — 정지한 머티리얼의 비용이 포인터 비교 하나다.
             *          목록이 바뀌었으면 사본이 바뀐 원소만 그 칸을 올린다(유니티 SRP Batcher 의 바뀐 머티리얼 CBUFFER 만 올리기). 버퍼를 새로 만들거나 stride · 원소 수가 바뀌면 그룹 전체를 올린다.
             */
            void upload( const RHIUploadPhase& phase, shared_ptr<const vector<GPUMaterialGroup>> pListGroup );
            /** @brief 그룹당 한 번 푼 버퍼와 SRV 를 배치에 기록합니다. @p listGroup 은 방금 올린 목록이다. */
            void bind( const vector<GPUMaterialGroup>& listGroup, const vector<GPUMeshBatch>& listBatch, vector<GPUMeshBatchBinding>& inoutListBinding );
            /** @brief 버퍼를 모두 놓습니다. 다음 업로드는 목록이 같아도 다시 올립니다. */
            void release( IRHIDevice* pDevice );

        private:
            /// @brief 그룹 하나의 GPU 버퍼입니다.
            struct GroupBuffer
            {
                RHIStructuredBuffer _slot;
                /** @brief 마지막으로 올린 바이트입니다(버퍼의 CPU 거울). 원소가 바뀌면 그 원소 칸만 고치고 그 구간만 올립니다. */
                vector<uint8> _lastBytes;
                /** @brief 원소마다 마지막으로 올린 사본입니다(`_lastBytes` 와 같은 번호). 사본은 바뀌면 새 객체라(`MaterialRenderBinding`) 포인터가 같으면 바이트도 같다 — 붙들어 두어 주소가 다시 쓰이지 않는다. */
                vector<shared_ptr<const MaterialRenderSnapshot>> _listUploadedData;
            };
            /// @brief 그룹에서 (버퍼, SRV, 원소 수)를 찾는 테이블입니다. 배치 루프가 조회 대신 읽습니다. 프레임마다 다시 채웁니다.
            struct ResolvedGroup
            {
                RHIBufferHandle   _buffer{ 0 };
                RHIBufferSRVIndex _srv{ kInvalidDescriptorIndex };
                uint32            _elementCount{ 0 };
            };

            /// @brief 그룹 버퍼를 처음 만들 때의 원소 수 하한입니다.
            static constexpr uint32 kMinElementCount = 16u;

            /**
             * @brief 그룹의 원소 stride 를 셰이더 리플렉션이 준 구조버퍼 원소 크기에서 구합니다. 그룹은 stride 별로 나뉘며, 핫 리로드로 어긋나면 가장 큰 것을 씁니다.
             * @return 올릴 원소가 없으면 0 입니다.
             */
            static uint32 computeStride( const GPUMaterialGroup& group );
            /**
             * @brief 그룹 하나의 머티리얼 바이트를 stride 로 이어 붙여 구조 버퍼에 올립니다(사본이 바뀐 원소만 — 버퍼 · stride · 원소 수가 바뀌면 전체).
             * @return 바뀐 것이 없으면 `Accepted`, 버퍼를 못 만들었으면 `Rejected`, 그 밖에는 업로드 결과입니다. `Accepted` 가 아니면 `upload` 가 다음 호출에 다시 낸다.
             */
            [[nodiscard]] RHISubmitResult uploadGroup( const RHIUploadPhase& phase, const GPUMaterialGroup& group );

        private:
            /// @brief 그룹 버퍼 열쇠(`GPUMaterialGroup::_bufferKey`)에서 버퍼를 찾는 맵입니다.
            unordered_map<uint64, GroupBuffer> _mapBuffer;
            vector<uint8>                      _listScratchByte;
            vector<RHIBufferCopyRegion>        _listScratchRegion;
            vector<ResolvedGroup>              _listScratchResolved;
            /// @brief 마지막으로 올린 그룹 목록입니다(공유 참조). 이번 목록과 같은 객체면 올릴 것이 없다.
            shared_ptr<const vector<GPUMaterialGroup>> _pListUploaded;
        };

        /** @brief 배치 메시를 정점 풀에 모으고(동적 메시 포함) 배치에 풀 버퍼와 시작 정점을 적습니다. 풀 밖 배치는 자기 정점 버퍼를 만듭니다. 풀이 바뀌면 배치 테이블을 더티로 둡니다. */
        void updateVertexPool( IRHIDevice* pDevice, uint32 meshPoolMaxVertices );
        /** @brief 칸 순 인스턴스 버퍼를 확보해 바뀐 칸만(처음 · 다시 만든 버퍼는 전체) 올리고, 차례 → 칸 목록과 뷰마다의 가시 인스턴스 ID 버퍼를 확보합니다. */
        void uploadInstanceAndVisibleBuffers( const RHIUploadPhase& phase );
        /** @brief 스냅샷의 바뀐 칸을 칸 순 사본에 받습니다(CPU 만 — 올리기는 `uploadInstanceAndVisibleBuffers`). 새 스냅샷마다 한 번 부른다. */
        void syncSlotInstances();
        /**
         * @brief 차례 → 칸 목록 버퍼를 확보하고, 목록이 바뀌었으면 바뀐 구간만(버퍼를 새로 만들었으면 전체) 올립니다.
         * @return 올릴 것이 없으면 `Accepted`, 버퍼를 못 만들었으면 `Rejected`, 그 밖에는 업로드 결과입니다.
         */
        [[nodiscard]] RHISubmitResult uploadInstanceOrder( const RHIUploadPhase& phase );
        /**
         * @brief 배치 표(인스턴스 시작 · 모프 · 정점 풀 · VAT 오프셋 · 정렬 방식)를 만들어 올립니다.
         * @return 버퍼를 못 만들었으면 `Rejected`, 아니면 업로드 결과입니다. `Accepted` 가 아니면 `upload` 가 표를 더티로 남긴다.
         */
        [[nodiscard]] RHISubmitResult uploadBatchTable( const RHIUploadPhase& phase, uint32 argsCount );
        /** @brief 배치마다의 간접 드로우 인자를 만듭니다(GPU 가 개수를 채우는 배치는 0 에서 시작). */
        void populateIndirectCommands( uint32 argsCount );
        /** @brief 뷰마다 LOD 전환 상태 버퍼(칸마다 하나)를 맞춥니다. LOD 그룹이 없으면 놓습니다(전환 상태는 그룹 인스턴스에만 쓴다). */
        void ensureLODStateBuffers( IRHIDevice* pDevice, uint32 slotCount );
        /** @brief 간접 인자의 시작 인스턴스입니다. 컬링이 가시 목록을 만드는 프레임은 가시 구간의 시작, 아니면 인스턴스 구간의 시작입니다. */
        uint32 computeStartInstance( const GPUMeshBatch& batch ) const;
        /** @brief 렌더 쪽 값을 배치 수만큼 기본값으로 다시 깝니다(스냅샷을 받거나 비울 때). */
        void resetBatchBindings();
        /** @brief 항등 인스턴스 슬롯 스트림을 가시 칸 수(@p slotCount) 이상으로 확보합니다. */
        void ensureInstanceSlotStream( IRHIDevice* pDevice, uint32 slotCount );
        /**
         * @brief 모든 슬롯의 간접 인자 버퍼를 확보해 올립니다.
         * @return 버퍼를 못 만들었으면 `Rejected`, 아니면 업로드 결과입니다. `Accepted` 가 아니면 `upload` 가 표를 더티로 남긴다.
         */
        [[nodiscard]] RHISubmitResult uploadIndirectArgs( const RHIUploadPhase& phase, uint32 argsCount );
        /**
         * @brief meshlet 컬링의 일을 지금 배치 표로 다시 정하고 meshlet 버퍼를 올립니다(배치 표를 올릴 때, 인자를 올리기 전).
         * @return 버퍼를 못 만들었으면 `Rejected`(일을 비운다), 아니면 업로드 결과입니다.
         */
        [[nodiscard]] RHISubmitResult rebuildMeshletJobs( const RHIUploadPhase& phase );
        /** @brief 배치 값에 일 번호를 다시 적습니다. 스냅샷마다 배치 값을 새로 깔므로 `upload` 마다 부른다. */
        void applyMeshletJobs();
        /** @brief 배치 @p batchIndex 를 meshlet 단위로 걸러도 되는지입니다(불투명 · 정적 · 머티리얼 define · 올라간 meshlet). */
        bool isMeshletBatch( uint32 batchIndex ) const;
        /** @brief 한 슬롯의 인자(`_listScratchIndirectCommand`)를 슬롯 수만큼 이어 `_listScratchSlotArgument` 에 깝니다. GPU 가 개수를 채우면 시작 인스턴스에 슬롯의 가시 구간 시작을 더한다. */
        void fillSlotArgs();
        /**
         * @brief 움직임 기록을 한 걸음 나아가게 합니다(CPU 만, 올리기는 `uploadMotionHistory`). 스냅샷마다 한 번 부른다(내용이 그대로여도). 멈춘 물체의 지난 행렬이 이번 것이 되어야 속도가 0 이 된다.
         */
        void advanceMotionHistory();
        /** @brief 지난 월드 행렬 버퍼를 올립니다. 내용이 지난번 올린 것과 같으면(모두 멈춘 씬의 두 번째 프레임부터) 올리지 않는다. */
        void uploadMotionHistory( const RHIUploadPhase& phase );
        /**
         * @brief 칸 순 버퍼 @p buffer 에 바뀐 칸(@p dirty)을 올리고 바뀐 칸을 비웁니다. 버퍼를 다시 만들었으면(세대가 @p generationBefore 와 다르다) @p count 칸 전체를
         *        올리고(그 밖의 부분 · 전체는 `RHIStructuredBuffer::uploadDirtyRegions` 가 고른다), 제출이 받아들여지지 않으면 다음 업로드가 전체를 올리게 둡니다.
         *        인스턴스 버퍼와 지난 월드 버퍼가 함께 쓴다.
         * @return 업로드 결과입니다. 다음 업로드를 부르는 것은 호출한 쪽의 몫이다.
         */
        [[nodiscard]] RHISubmitResult uploadDirtySlots( const RHIUploadPhase& phase, GPUSceneDirtySlots& dirty, RHIStructuredBuffer& buffer, const void* pData, uint32 stride, uint32 count, uint64 generationBefore );
        /** @brief 배치의 퍼뮤테이션에 화면 왜곡 · 굴절 · 순서 무관 · 외곽선 define 이 있는지 다시 봅니다(CPU 내용이 바뀐 스냅샷을 적용할 때). */
        void refreshScreenEffectBatches();
        /**
         * @brief GPU 가 개수를 맡지 못하게 된 업로드(컬링 뷰 버퍼를 다 갖추지 못함)에서 인자를 CPU 개수로 다시 올립니다.
         * @details GPU 가 개수를 맡는 동안의 프레임마다 되돌리기는 CPU 가 하지 않는다 — 컬링 앞의 GPU 커널(`IndirectArgsReset`)이 한다.
         * @return 올릴 것이 없으면 `Accepted`, 인자 버퍼가 없으면 `Rejected`, 그 밖에는 갱신 결과입니다. `Accepted` 가 아니면 `upload` 가 표를 더티로 남긴다.
         */
        [[nodiscard]] RHISubmitResult uploadCPUIndirectCounts( IRHIDevice* pDevice );

        /**
         * @brief 컬링이 이 업로드의 버퍼로 모든 슬롯을 돌 수 있는지 확인합니다. 없으면 GPU 개수를 쓰면 안 됩니다.
         * @details 슬롯 구간(인자 · 가시 목록의 크기와 UAV)과 컬링이 읽는 SRV(인스턴스 · 배치 표 · 차례 목록)를 모두 본다. 하나라도 빠진 채 GPU 개수 길에 들면
         *          그 프레임 컬링이 돌지 않아 인자에 지난 프레임 개수가 남는다(`FramePassRecorder::collectCullJobs`).
         */
        bool hasAllCullViewBuffers() const
        {
            return _cullArgs._buffer != nullptr && hasAllVisibleBuffers() && isCullSlotReady( 0u ) && _instances._srv != kInvalidDescriptorIndex &&
                   _batchInfo._srv != kInvalidDescriptorIndex && _instanceOrder._srv != kInvalidDescriptorIndex;
        }

        /** @brief 모든 컬링 슬롯의 가시 목록 구간이 버퍼 안에 있는지 확인합니다. 간접 인자는 이 검사 뒤에 만들어집니다. */
        bool hasAllVisibleBuffers() const { return _cullVisible._buffer != nullptr && _cullVisible._capacityElements >= _cullLayout.getVisibleCount(); }

        /**
         * @brief 이어 그리는 배치를 간접 인자 압축 구간으로 나눕니다 — 구간마다 컬링 뒤 살아남은 인자만 앞으로 모아 개수 버퍼로 그린다(gpu_cull.hlsl `SW_CULL_COMPACT_ARGS`).
         * @details 구간은 어느 패스에서도 함께 그리거나 함께 거르는 배치만 잇는다(같은 정점 버퍼 · 머티리얼 묶음 · 셰이더 변형 · 그림자 정적 여부, 불투명과 투명은 가른다). 패스가 더 잘게 나누면
         *          (머티리얼 상수 버퍼를 거는 셰이더 · 입자가 끼는 자리) 그 묶음은 원래 인자로 그린다(`isCompactSegmentSpan`) — 그림은 늘 같다.
         *          `kMaxCompactSegment` 에서 끊는다(커널이 구간을 다 훑는다). `kMinCompactSegment` 보다 짧으면 모아도 얻을 것이 없어 구간이 아니다.
         *          언리얼 `FInstanceCullingContext` 의 간접 인자 압축, Adria · Niagara 의 compact draw 자리다.
         * @param opaqueCount 앞쪽 불투명 배치 수입니다(뒤는 투명).
         * @param outListSegmentCount 배치마다 구간 머리면 배치 수, 아니면 0 입니다.
         */
        FUNCTION( TestCallable )
        static void collectCompactSegments( vector_reference<const GPUMeshBatch> listBatch, vector_reference<const GPUMeshBatchBinding> listBinding, uint32 opaqueCount,
                                            vector<uint32>& outListSegmentCount );

    private:
        /** @brief 패킷에서 받은 스냅샷입니다. 이 안의 것만 GT 가 만든 값입니다. */
        GPUSceneSnapshot          _snapshot;
        vector<ScreenEffectBatch> _listScreenEffectBatch; ///< 굴절 · 왜곡 배치(`getScreenEffectBatches`)
        /**
         * @brief 배치마다의 렌더 쪽 값입니다(`_snapshot` 의 배치와 같은 번호). 스냅샷을 받을 때마다 기본값으로 다시 깔고(`applyCPUSnapshot`) upload 가 채운다.
         * @details 예전에는 받은 배치 사본에 덧썼다 — 프레임마다 새 사본이 왔으므로 다시 까는 것이 같은 수명이다.
         */
        vector<GPUMeshBatchBinding>           _listBatchBinding;
        MaterialGroupBuffers                  _materialGroupBuffers; ///< 머티리얼 데이터 GPU 버퍼(RT 영속, 스냅샷 교체와 무관)
        vector<RHIDrawIndexedIndirectCommand> _listScratchIndirectCommand;
        vector<GPUBatchInfo>                  _listScratchBatchInfo;
        vector<uint32>                        _listCompactSegmentCount; ///< 배치마다 압축 구간 머리면 배치 수, 아니면 0(배치 표와 함께 정한다)
        vector<MultiPassSortBatch>            _listMultiPassSortBatch;  ///< `GPUBatchSortMode::MultiPass` 배치의 번호(배치 표와 함께 정한다)
        /// @brief 부분 인스턴스 업로드용 영역 목록입니다. 프레임마다 다시 채워 쓰며 할당을 반복하지 않습니다.
        vector<RHIBufferCopyRegion> _listScratchCopyRegion;
        /// @brief 바뀐 칸을 모은 구간입니다(스크래치).
        vector<GPUInstanceDirtyRange> _listScratchSlotRun;

        /**
         * @brief 칸 순 인스턴스 버퍼(`_instances`)의 CPU 사본과 바뀐 칸입니다. 원소 번호가 GPUScene 칸이고, 그리는 순서는 `_instanceOrder` 가 정한다.
         * @details 언리얼 GPUScene 의 인스턴스 데이터 버퍼처럼 칸이 고정이라, 배치를 다시 나눠 차례가 바뀐 프레임에도 내용이 바뀐 칸만 흩어 올린다.
         *          스냅샷이 칸 순 배열과 바뀐 칸 구간을 싣고, 이 사본은 그 구간만 비교해 받는다.
         */
        GPUSceneSlotBuffer _slotBuffer;
        /// @brief 차례 → 칸 목록 버퍼입니다(`getInstanceOrderBuffer`).
        RHIStructuredBuffer _instanceOrder;
        /// @brief 마지막으로 GPU 에 올린 차례 목록입니다(공유 목록의 포인터로 바뀌었는지 보고, 바뀐 구간만 올린다).
        shared_ptr<const vector<uint32>> _pUploadedInstanceOrder;
        /// @brief 차례 목록이 널인 스냅샷(차례가 곧 칸)에 올릴 항등 목록입니다(스크래치).
        vector<uint32> _listScratchIdentityOrder;
        /// @brief 차례 목록을 다시 올려야 하면 1 입니다(목록이 바뀌었다).
        uint8 _bInstanceOrderUploadPending{ SW_TRUE };
        /// @brief 마지막 인스턴스 · 차례 업로드가 `Busy` 였으면 1 입니다. 스냅샷이 그대로여도 다음 `upload` 가 다시 냅니다(`_snapshot` 은 받을 때마다 바뀐다).
        uint8 _bInstanceUploadRetry{ SW_FALSE };
        /// @brief 마지막으로 받은 스냅샷의 내보낸 차례(`GPUSceneSnapshot::_exportSerial`)입니다. 다음 스냅샷이 이 + 1 이 아니면 그 차분을 믿지 않는다.
        uint64 _appliedExportSerial{ 0 };

        RHIStructuredBuffer _instances;
        /**
         * @brief 뷰별 컬링 산출물입니다. 언리얼의 FInstanceCullingContext 가 뷰마다 있는 것과 같은 구조입니다.
         * @details 컬링 컴퓨트가 살아남은 인스턴스의 원본 인덱스를 배치 구간에 압축해 넣고, 정점 셰이더는
         *          입력 어셈블러가 준 인스턴스 슬롯(간접 인자의 startInstance + 인스턴스 서수)으로
         *          `g_SwVisibleInstanceIDs[슬롯]` 을 읽는다(binding.hlsli InstanceData::resolveID). 이것이 없으면 컬링이
         *          개수만 줄일 수 있어 뒤쪽 인스턴스가 통째로 사라진다(보이는 것을 고를 수 없기 때문이다).
         *          목록은 절두체에 종속이므로 메인 카메라, 그림자 라이트, 추가 뷰가 각자 가진다(슬롯 0과 1은 항상 있다).
         */
        GPUCullLayout       _cullLayout{ kCullSlotsPerView };
        RHIStructuredBuffer _cullArgs;     ///< 모든 슬롯의 간접 인자(`getCullArgs`)
        RHIStructuredBuffer _cullVisible;  ///< 모든 슬롯의 가시 목록(`getCullVisibleInstances`)
        RHIStructuredBuffer _cullLODState; ///< 모든 슬롯의 LOD 전환 상태(`getCullLODState`). 뷰마다 보는 거리와 갱신 주기가 달라 전환 진행이 슬롯마다 다르다
        /// @brief 슬롯마다 LOD 전환 상태 구간의 내용이 정해지지 않았으면 1 입니다(버퍼를 새로 만들었거나 구간이 옮겨졌다). 다음 컬링이 비운다(`takeLODStateReset`).
        ///        칸을 다른 물체가 받은 것은 상태에 함께 적은 차례(`GPUInstance::_slotSerial`)로 컬링이 알아채므로 배치를 다시 나눠도 비우지 않는다.
        vector<uint8>                         _listLODStateUndefined = vector<uint8>( static_cast<size_t>( kCullSlotsPerView ), SW_TRUE );
        vector<RHIDrawIndexedIndirectCommand> _listScratchSlotArgument;                                                                        ///< 모든 슬롯의 간접 인자(스크래치, `uploadIndirectArgs`)
        vector<GPUCullSlotVisibility>         _listSlotVisibility = vector<GPUCullSlotVisibility>( static_cast<size_t>( kCullSlotsPerView ) ); ///< 슬롯마다의 패스 · 레이어(`setCullSlots`, 길이가 슬롯 수)
        CPUFilteredSlots                      _cpuFiltered;                                                                                    ///< 컬링이 없는 길의 슬롯별 목록과 버퍼(`getCPUFilteredInstanceList`)
        RHIStructuredBuffer                   _batchInfo;
        GPUMeshletCulling                     _meshletCulling; ///< `rebuildMeshletJobs`
        RHIStructuredBuffer                   _meshletBuffer;  ///< `_meshletCulling.getMeshlets` 를 올린 버퍼
        uint8                                 _bMeshletCulling{ SW_FALSE };
        /// @brief meshlet 을 아직 못 올린 대상 배치가 있으면 1 입니다(업로드 큐가 올리는 중). 다음 `upload` 가 배치 표를 다시 짓는다.
        uint8 _bMeshletPending{ SW_FALSE };
        /// @brief setVertexPoolEnabled 의 값입니다. 0이면 풀을 비우고 배치가 자기 정점 버퍼로 그립니다.
        uint8  _bVertexPoolEnabled{ SW_TRUE };
        uint32 _instanceSlotStreamCapacity{ 0 };
        /**
         * @brief 씬 메시 정점을 모은 풀입니다(RT 소유) — 정점 형식마다 하나(속성 원소 크기가 다르다). 배치는 자기 형식의 풀 버퍼와 자기 시작 오프셋으로 그립니다.
         * @details 메시 집합이 바뀔 때만 다시 만든다. 풀에 들어가지 못한 메시는 자기 정점 버퍼로 그린다(멀티 드로우로는 묶이지 않는다).
         */
        GPUMeshVertexPool _arrVertexPool[kEnumCount<MeshVertexFormat>]{ GPUMeshVertexPool{ MeshVertexFormat::Packed }, GPUMeshVertexPool{ MeshVertexFormat::HighPrecision } };
        /// @brief 풀에 넣을 메시 목록의 스크래치입니다. 프레임마다 할당하지 않습니다.
        vector<Mesh*> _listScratchPoolMesh;
        /**
         * @brief 인스턴스 슬롯 스트림입니다. `0,1,2,…` 를 담은 정점 버퍼(슬롯 1, 인스턴스 스텝)이며 RT 가 소유합니다.
         * @details 간접 인자의 startInstance 가 배치 시작이므로 입력 어셈블러가 인스턴스마다 `startInstance + i` 를 준다. 그것이
         *          곧 가시 목록 슬롯이다. 인스턴스 수만큼 커지면 다시 만든다(내용은 항등이라 그대로 늘리기만 한다).
         */
        RHIGeometryBuffer _instanceSlotStream;
        /**
         * @brief 배치 테이블과 간접 인자를 다시 올려야 하는지 나타냅니다. 스냅샷은 그대로인데 풀 오프셋(정점, 모프)이 바뀌었을 때 켜집니다.
         * @details 스냅샷 dirty 와는 별개다. 모프 풀은 메시가 모프를 켜고 끌 때, 정점 풀은 메시 집합이 바뀔 때 다시 만들어지는데
         *          둘 다 씬(스냅샷)이 그대로인 채로 일어날 수 있다.
         */
        uint8 _bBatchTablesDirty{ SW_TRUE };
        /// @brief 호출하는 쪽이 원한 값입니다(setIndirectCountsFilledByGPU).
        uint8 _bGPUIndirectCountsRequested{ SW_FALSE };
        /// @brief 마지막 upload 가 실제로 그렇게 했는지 나타냅니다. 버퍼가 모두 있을 때만 1입니다.
        uint8 _bGPUFillsIndirectCounts{ SW_FALSE };
        uint8 _bHasCompactSegments{ SW_FALSE }; ///< 압축 구간이 하나라도 있다 — 간접 인자 버퍼가 세 구간(원래 · 모은 인자 · 개수)이다
        /// @brief 마지막 upload() 가 올린 간접 인자 개수입니다. 스냅샷에 없으므로 GT 가 덮어쓸 수 없습니다.
        uint32 _indirectCommandCount{ 0 };
        /// @brief 열쇠 → 지난번 그린 월드 행렬의 기록입니다(RT 소유 — 패킷이 버려져도 실제로 그린 프레임 기준이다).
        GPUInstanceMotionHistory _motionHistory;
        /// @brief 지난 월드 행렬 버퍼(t15)입니다.
        RHIStructuredBuffer _previousInstanceWorlds;
        /// @brief 지난 업로드 뒤 바뀐 칸입니다(스크래치 — `GPUSceneSlotBuffer::takeChangedSlots`).
        vector<uint32> _listScratchChangedSlot;
        /// @brief `_previousInstanceWorlds` 에 올려 둔 원소 수입니다(만들지 못했으면 0).
        uint32 _previousInstanceWorldCount{ 0 };
        /// @brief 배치에 화면 왜곡 머티리얼이 있는지입니다(`hasDistortionBatches`).
        uint8 _bDistortionBatches{ SW_FALSE };
        /// @brief 배치에 굴절 머티리얼이 있는지입니다(`hasRefractionBatches`).
        uint8 _bRefractionBatches{ SW_FALSE };
        /// @brief 배치에 순서 무관 반투명 머티리얼이 있는지입니다(`hasOrderIndependentBatches`).
        uint8 _bOrderIndependentBatches{ SW_FALSE };
        /// @brief 배치에 외곽선 머티리얼이 있는지입니다(`hasOutlineBatches`).
        uint8 _bOutlineBatches{ SW_FALSE };
    };
} // namespace sw
