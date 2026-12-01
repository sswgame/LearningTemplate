/**
 * @file MaterialPSOVariantManager.h
 * @brief 머티리얼 PSO 변형입니다 — 이번 프레임 배치의 변형 조건을 모으고, 패스 PSO 위에 머티리얼 · 보기 모드 · 컬 반전 변형을 만들며(비동기 빌더 줄 포함), 배치 PSO 표를 짓는다.
 * @details `FramePSOManager` 가 소유하고 같은 저장소(`RenderPSOCache`) · 패스 PSO 주인 목록을 참조로 읽는다. 엔진 패스 PSO · 출력 PSO 는 관리자가, 머티리얼 폴백 버퍼는
 *          씬(`GPUScene` 의 `MaterialFallbackBufferManager`)이 쥔다 — 언리얼이 글로벌 셰이더 PSO 와 머티리얼 PSO(`FPipelineStateCache` · 프리캐싱)를 나누는 자리다.
 */
#pragma once
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Graphics/RHI/RHIHandle.h"
#include "Engine/Graphics/View/RenderViewMode.h"

namespace sw
{
    class GPUScene;
    class IRHIDevice;
    class MaterialCache;
    class RenderPipelineAsset;
    class RenderPSOCache;
    struct GPUMeshBatchPSO;
    struct RenderFrameSettings;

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
        ~MaterialPSOVariantManager();
        MaterialPSOVariantManager( const MaterialPSOVariantManager& )            = delete;
        MaterialPSOVariantManager& operator=( const MaterialPSOVariantManager& ) = delete;

        /** @brief 이번 프레임 배치가 쓰는 변형을 만듭니다(셰이더 컴파일이 낄 수 있는 변형은 빌더 줄에 넣는다). */
        void ensureMaterialPSOs( uint32 viewModeMask );
        /** @brief 머티리얼이 읽힐 때 그 변형 PSO 를 미리 짓습니다(언리얼 5 PSO 프리캐싱 자리). */
        void warmPinnedMaterialPSOs( MaterialCache& pinnedMaterials, uint32 viewModeMask );
        /** @brief 변형을 빌더 스레드에서 만드는지 반환합니다. */
        [[nodiscard]] bool usesAsyncMaterialPSOBuilder() const;
        /** @brief 빌더가 끝낸 변형을 저장소에 합칩니다. */
        void pollMaterialPSOBuilds();
        /** @brief 이번 프레임의 (배치 변형 조건, 패스 PSO, 보기 모드) → PSO 표를 짓습니다. */
        void buildBatchPSOTable( uint32 viewModeMask );
        /** @brief 패스 PSO · 반투명 여부 · 보기 모드의 배치 PSO 줄을 찾습니다. */
        [[nodiscard]] bool findBatchPSORow( RHIPipelineStateHandle passPSO, bool bTransparentBatch, RenderViewMode viewMode, const GPUMeshBatchPSO*& outPSO,
                                            span<const uint32>& outListVariant ) const;

    private:
        struct Impl;
        unique_ptr<Impl> _impl; ///< 변형 조건 · 배치 표 · 미리 만들기 줄(이 파일만 안다)
    };
} // namespace sw
