/**
 * @file MaterialFallbackBufferManager.h
 * @brief 머티리얼이 없는 배치가 거는 폴백 머티리얼 버퍼입니다(바인딩 레이아웃마다 원소 하나 — 내용이 같은 원소는 버퍼 하나를 함께 쓴다).
 * @details DX12 에서 아무것도 바인딩하지 않은 t5 를 읽으면 GPU 폴트(디바이스 제거)가 난다. 어떤 드로우도 빈 슬롯으로 나가지 않도록 늘 유효한 버퍼를 건다
 *          (언리얼의 기본 머티리얼 · RDG 더미 버퍼 `CreateStructuredDesc( sizeof( FElement ), 1 )`). 원소를 레이아웃마다 두는 것은 셰이더의 `MaterialData` stride 와 맞추려는 것이다.
 *          PSO 저장소(`RenderPSOCache`)의 레이아웃을 따라 짓지만 PSO 가 아니라 배치가 거는 버퍼라 씬(`GPUScene`)이 쥔다(`GPUScene::ensureMaterialFallbackBuffers`).
 */
#pragma once
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/IdentityToken.h"

#include "Engine/Graphics/RHI/RHIStructuredBuffer.h"

namespace sw
{
    class IRHIDevice;
    class RenderPSOCache;
    class ShaderBindingLayout;

    /**
     * @class MaterialFallbackBufferManager
     * @brief 레이아웃 정체성마다의 폴백 머티리얼 버퍼입니다. 렌더 스레드에서만 부른다.
     */
    class MaterialFallbackBufferManager
    {
    public:
        /** @brief 저장소 @p cache 에 등록된 레이아웃마다 폴백 원소를 만듭니다. 이미 있는 레이아웃은 건너뛴다. */
        void ensure( IRHIDevice* pDevice, const RenderPSOCache& cache );
        /** @brief 저장소 @p cache 에 이 집합이 모르는 레이아웃이 등록됐으면 true 입니다(`ensure` 를 다시 부를 때). */
        [[nodiscard]] bool isStale( const RenderPSOCache& cache ) const;
        /** @brief 레이아웃 @p pLayout 의 폴백 버퍼입니다. 머티리얼 버퍼를 선언하지 않는 셰이더 · 모르는 레이아웃이면 nullptr 입니다. */
        [[nodiscard]] const RHIStructuredBuffer* find( const ShaderBindingLayout* pLayout ) const;
        /** @brief 버퍼를 모두 놓습니다. */
        void release( IRHIDevice* pDevice );

    private:
        /**
         * @brief 머티리얼이 없는 배치에 바인딩하는 원소 하나짜리 구조 버퍼입니다. 내용이 다른 원소마다 하나씩 있습니다.
         * @details DX12 에서 아무것도 바인딩하지 않은 t5 를 읽으면 GPU 폴트(디바이스 제거)가 난다. 어떤 드로우도 빈 슬롯으로 나가지 않도록 항상 유효한 버퍼를 바인딩한다
         *          (언리얼의 기본 머티리얼 · RDG 더미 버퍼 `CreateStructuredDesc( sizeof( FElement ), 1 )`). 원소 하나를 모든 셰이더에 공용으로 걸면 셰이더의 `MaterialData`
         *          stride 와 어긋나 DX11 디버그 레이어가 드로우마다 경고를 낸다. 원소는 0 이지만 텍스처 인덱스 필드만 `kInvalidDescriptorIndex` 다(`MaterialPacking::makeFallbackElement`).
         */
        struct MaterialFallback
        {
            vector<uint8>       _bytes;
            RHIStructuredBuffer _buffer;
        };
        vector<MaterialFallback> _listFallback;
        /// @brief 바인딩 레이아웃 정체성(`ShaderBindingLayout::getIdentity`) → `_listFallback` 순번입니다. 주소가 아니라 정체성이라 핫 리로드가 같은 자리에 다시 지은 레이아웃은 옛 폴백을 집지 않는다.
        unordered_map<IdentityToken, uint32> _mapLayoutFallback;
        uint64                               _layoutSerial{ 0 }; ///< 폴백을 맞춘 저장소의 레이아웃 번호(`RenderPSOCache::getLayoutSerial`)
    };
} // namespace sw
