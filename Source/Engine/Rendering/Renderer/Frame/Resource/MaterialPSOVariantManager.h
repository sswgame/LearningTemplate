/**
 * @file MaterialPSOVariantManager.h
 * @brief 머티리얼 PSO 변형입니다 — 이번 프레임 배치의 변형 조건을 모으고, 패스 PSO 위에 머티리얼 · 보기 모드 · 컬 반전 변형을 만들며(비동기 빌더 줄 포함), 배치 PSO 표를 짓는다.
 * @details `FramePSOManager` 가 소유하고 같은 저장소(`RenderPSOCache`) · 패스 PSO 주인 목록을 참조로 읽는다. 엔진 패스 PSO · 출력 PSO 는 관리자가 쥔다.
 *          언리얼이 글로벌 셰이더 PSO 와 머티리얼 PSO(`FPipelineStateCache` · 프리캐싱)를 나누는 자리다.
 *          이 헤더는 FramePSOManager.cpp 하나만 include 한다 — pimpl 로 숨길 것이 없어 멤버를 그대로 둔다(CppStyle "설계" 의 pimpl 줄).
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/View/RenderViewMode.h"
#include "Engine/Rendering/Renderer/Frame/Resource/IMaterialPSODelayQueue.h"
#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

namespace sw
{
    class GPUScene;
    class IRHIDevice;
    class RenderPipelineAsset;
    struct MaterialPassFilter;
    struct RenderFrameSettings;
    struct RenderPassTypeInfo;

    /**
     * @class MaterialPSOVariantManager
     * @brief 머티리얼 PSO 변형과 배치 PSO 표입니다. 렌더 스레드에서만 부른다.
     */
    class MaterialPSOVariantManager
    {
    public:
        /**
         * @param pDevice  렌더러의 `_pDevice` 변수 참조입니다(nullptr 이면 아무것도 만들지 않는다).
         * @param pCache   찾고 넣는 저장소 포인터의 참조입니다 — 미리보기 렌더러가 저장소를 바꿔 끼운다(`FramePSOManager::shareCache`).
         * @param listPassPSOOwner 파이프라인 패스마다 그 PSO 를 가진 패스의 이름입니다(`FramePSOManager::createPassPSOs` 가 채운다).
         */
        MaterialPSOVariantManager( IRHIDevice* const& pDevice, RenderPSOCache* const& pCache, const RenderPipelineAsset& pipeline, const GPUScene& gpuScene,
                                   const RenderFrameSettings& frameSettings, const vector<hashed_string>& listPassPSOOwner );
        MaterialPSOVariantManager( const MaterialPSOVariantManager& )            = delete;
        MaterialPSOVariantManager& operator=( const MaterialPSOVariantManager& ) = delete;

        /** @brief 이번 프레임 배치가 쓰는 변형을 만듭니다(셰이더 컴파일이 낄 수 있는 변형은 빌더 줄에 넣는다). */
        void ensureMaterialPSOs( uint32 viewModeMask );
        /** @brief 머티리얼이 읽힐 때 그 변형 PSO 를 미리 짓습니다(언리얼 5 PSO 프리캐싱 자리). */
        void warmPinnedMaterialPSOs( MaterialCache& pinnedMaterials, uint32 viewModeMask );
        /** @brief 빌더가 끝낸 변형 · 코드 PSO 를 저장소에 합칩니다. */
        void pollMaterialPSOBuilds();
        /** @brief 결정적 실행이면 지금까지 청한 것을 기다려 모두 끝냅니다. 평소 실행은 아무것도 하지 않는다. */
        void finishFrameBuilds();
        /** @brief 처음 보는 코드 PSO 의 생성을 변형과 같은 빌더 줄에 넣습니다(셰이더는 로드 워커가 나눠 얻는다). */
        void requestGlobalPSO( const RHIPipelineStateDesc& desc, uint64 descHash, const utf8* pPurpose );
        /** @brief 이번 프레임의 (배치 변형 조건, 패스 PSO, 보기 모드) → PSO 표를 짓습니다. */
        void populateBatchPSOTable( uint32 viewModeMask );
        /** @brief 패스 PSO · 반투명 여부 · 보기 모드의 배치 PSO 줄을 찾습니다. */
        [[nodiscard]] bool tryGetBatchPSORow( RHIPipelineStateHandle passPSO, bool bTransparentBatch, RenderViewMode viewMode, const GPUMeshBatchPSO*& pOutPSO,
                                              span<const uint32>& outListVariant ) const;

    private:
        /** @brief 이번 프레임 배치가 쓰는 PSO 변형 하나의 조건(퍼뮤테이션, 컬 반전)입니다. 퍼뮤테이션이 없으면 kInvalidShaderPermutation 입니다. */
        struct MaterialPSORequest
        {
            uint32           _shaderPermutation{ kInvalidShaderPermutation };
            uint8            _bReverseCulling{ SW_FALSE };
            MeshVertexFormat _vertexFormat{ MeshVertexFormat::Packed }; ///< 배치 메시의 정점 형식(입력 레이아웃이 다른 변형)
        };
        /// @brief 배치 PSO 표의 한 줄이 시작하는 자리입니다(줄의 길이는 그 줄의 변형 조건 수).
        struct BatchPSORowRange
        {
            RHIPipelineStateHandle _passPSO{ 0 };
            uint32                 _first{ 0 };
            RenderViewMode         _viewMode{ RenderViewMode::Lit };
            uint8                  _bAppliesViewMode  : 1; ///< 0 이면 보기 모드와 상관없는 패스다(어느 모드로 물어도 이 줄)
            uint8                  _bTransparentBatch : 1;

            BatchPSORowRange()
                : _bAppliesViewMode{ SW_FALSE }
                , _bTransparentBatch{ SW_FALSE }
            {
            }
        };
        /** @brief 패스 PSO 를 그대로 쓰는 조합(퍼뮤테이션 없음 · Lit · 거울 아님 · 기본 정점 형식)이면 true 입니다. 이 조합은 변형을 만들지도 찾지도 않는다. */
        static bool usesPassPSOAsIs( const MaterialPSORequest& request, RenderViewMode viewMode );
        /** @brief 보기 모드를 적용하지 않는 패스(그림자 · 깊이)는 Lit 한 벌만 둔다. */
        static uint32 getPassViewModeMask( const RenderPassTypeInfo& passInfo, uint32 viewModeMask );

        /** @brief 서술의 스테이지를 셰이더 로드 워커에 미리 청합니다. 결정적 실행은 청하지 않는다 — 작업 풀이 앞단을 나눠 짓는 동안 같은 셰이더를 두 줄이 다툰다. */
        void requestShaders( const RHIPipelineStateDesc& desc ) const;
        /** @brief 씬 메시를 그리는 패스 PSO 마다 @p fn( passPSO, passType, filter ) 를 부른다(앞 패스와 PSO 를 함께 쓰는 패스는 한 번). */
        template <typename TFunction>
        void forEachSceneMeshPassPSO( TFunction&& fn ) const;
        /** @brief 변형의 서술을 정해 @p outDeferredDesc 에 담고 `Pending` 을 돌려준다. 바꿀 것이 없으면 패스 PSO 그대로, 만들 근거가 없으면 `Failed` 다. */
        RenderPSOCache::MaterialPSOEntry createMaterialPSOVariant( RHIPipelineStateHandle passPSO, const hashed_string& passType, const GPUShaderPermutation* pPermutation,
                                                                   RenderViewMode viewMode, bool bReverseCulling, MeshVertexFormat vertexFormat,
                                                                   RHIPipelineStateDesc& outDeferredDesc ) const;
        void                             collectMaterialPSORequests( vector_reference<const GPUMeshBatch> listBatch, vector<MaterialPSORequest>& outListRequest, vector<uint32>& outListVariant );
        /**
         * @brief 요청의 퍼뮤테이션을 찾아 @p pOutPermutation 에 담습니다. 퍼뮤테이션이 없는 배치(머티리얼 없는 메시)는 true 이고 nullptr 입니다.
         * @details 번호가 이번 스냅샷의 목록 밖이면 false 다 — 그 배치는 그리지 않는다(패스 PSO 로 대신 그리면 머티리얼 스위치가 빠진 그림이 오류 없이 나온다).
         *          만드는 쪽(`ensureRequestMaterialPSOs`)과 읽는 쪽(`resolveBatchPSO`)이 이것과 `usesPassPSOAsIs` 만 본다.
         */
        [[nodiscard]] bool tryGetRequestPermutation( const MaterialPSORequest& request, const GPUShaderPermutation*& pOutPermutation ) const;
        /** @param passViewModeMask 이 패스가 그리는 보기 모드 집합입니다(`getPassViewModeMask` 의 값). */
        void ensureRequestMaterialPSOs( RHIPipelineStateHandle passPSO, const hashed_string& passType, const MaterialPassFilter& filter, const MaterialPSORequest& request,
                                        uint32 passViewModeMask );
        void ensureBaseMaterialPSOVariant( RHIPipelineStateHandle passPSO, const hashed_string& passType, const MaterialPassFilter& filter, const GPUShaderPermutation& permutation,
                                           bool bReverseCulling, RenderViewMode viewMode, MeshVertexFormat vertexFormat );
        /** @param pBaseFilter 있으면 이 변형 키를 처음 올릴 때 그 기본 변형(`ensureBaseMaterialPSOVariant`)을 먼저 급한 줄에 넣는다. 이 패스의 머티리얼 거르기다. */
        void                ensureMaterialPSOVariant( RHIPipelineStateHandle passPSO, const hashed_string& passType, const GPUShaderPermutation* pPermutation, uint64 permutationHash,
                                                      bool bReverseCulling, RenderViewMode viewMode, MeshVertexFormat vertexFormat, Priority priority = Priority::High, bool bBaseVariant = false,
                                                      const MaterialPassFilter* pBaseFilter = nullptr );
        TaskExecutionThread getMaterialPSOBuildPlacement() const;
        /** @brief 개발 확장점(`_pDelay`)이 붙잡은 요청 가운데 때가 된 것을 빌더 줄에 넣습니다. 확장점이 없으면 아무것도 하지 않는다. */
        void submitHeldPSORequests();
        /** @brief 확장점이 같은 키를 붙잡고 있으면 지금 바로 빌더 줄에 넣습니다(기본 변형이 같은 키를 물었다). */
        void            releaseHeldPSORequest( const MaterialPSOKey& key );
        GPUMeshBatchPSO resolveBatchPSO( RHIPipelineStateHandle passPSO, const MaterialPSORequest& request, RenderViewMode viewMode ) const;
        /**
         * @brief 배치 PSO 표가 읽는 입력을 한 줄로 접어 @p outListKey 에 담습니다(보기 모드 집합 · 저장소 · 변경 번호 · 패스 PSO · 요청과 그 퍼뮤테이션 해시).
         * @details 앞 프레임의 값과 같으면 표의 답도 같다 — 조회가 칸마다 공유 잠금을 잡으므로 같을 때는 표를 다시 짓지 않는다(`populateBatchPSOTable`).
         */
        void collectBatchTableKey( uint32 viewModeMask, vector<uint64>& outListKey ) const;
        /** @brief 변형을 빌더 스레드에서 만드는지 반환합니다. */
        [[nodiscard]] bool usesAsyncMaterialPSOBuilder() const;

    private:
        /// @brief `ensureMaterialPSOs` 가 이번 프레임 배치에서 모으는 변형 조건입니다. 중복이 없고, 프레임마다 다시 채웁니다.
        vector<MaterialPSORequest> _listOpaquePSORequestScratch;
        vector<MaterialPSORequest> _listTransparentPSORequestScratch;
        /// @brief 배치 번호 → 변형 조건 번호입니다(위 두 목록의 순번).
        vector<uint32> _listOpaqueVariant;
        vector<uint32> _listTransparentVariant;
        /// @brief 조건을 모으는 동안의 중복 찾기 표입니다(조건을 접은 값 → 순번). 프레임마다 비운다(저장소는 남는다).
        unordered_map<uint64, uint32> _mapRequestIndexScratch;
        vector<BatchPSORowRange>      _listBatchPSORow;
        vector<GPUMeshBatchPSO>       _listBatchPSO;
        /// @brief 위 표를 지은 입력(`collectBatchTableKey`)입니다. 다음 프레임의 입력이 같으면 표를 그대로 쓴다. 비어 있으면 표가 없다.
        vector<uint64> _listBatchTableKey;
        vector<uint64> _listBatchTableKeyScratch;
        /// @brief 변형을 마지막으로 다 올린 입력입니다(`ensureMaterialPSOs` 가 올리기 앞에서 접는다). 같으면 다시 올리지 않는다.
        vector<uint64> _listEnsureKey;
        /// @brief `warmPinnedMaterialPSOs` 가 줄에서 꺼낸 미리 만들기 값입니다(게임 스레드가 머티리얼에서 읽었다). 프레임마다 비운다(저장소만 재사용한다).
        vector<MaterialPSOWarmEntry> _listPSOWarmEntryScratch;
        /// @brief 개발 도구가 건 요청 붙잡기(`-gv_psoVariantDelayFrames`)입니다. 배포 · 전용 서버는 nullptr 입니다.
        unique_ptr<IMaterialPSODelayQueue> _pDelay;
        IRHIDevice* const&                 _pDevice;
        RenderPSOCache* const&             _pCache;
        const RenderPipelineAsset&         _pipeline;
        const GPUScene&                    _gpuScene;
        const RenderFrameSettings&         _frameSettings;
        const vector<hashed_string>&       _listPassPSOOwner;
    };
} // namespace sw
