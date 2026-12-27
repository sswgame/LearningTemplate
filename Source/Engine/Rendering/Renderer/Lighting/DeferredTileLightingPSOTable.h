/**
 * @file DeferredTileLightingPSOTable.h
 * @brief 디퍼드 조명 타일 종류마다의 PSO 입니다 — 조명 패스 PSO 의 서술 위에 그 종류의 define 과 타일 정점 진입점(deferred_lighting.hlsl `VSTile`)을 얹는다.
 * @details 서술은 이 기능이 짓고 PSO 관리자는 서술만 받는다(`FramePSOManager::getOrCreateGlobalPSO`) — 언리얼처럼 렌더 기능이 PSO 서술을 들고 PSO 캐시는 서술만 받는다.
 *          분류 컴퓨트와 같은 조건(네이티브 bindless · 간접 인자)에서만 만들고, 하나라도 없으면 조명은 풀스크린 한 장(모든 엽 — 같은 그림)이다(`executeTiledLighting`(LightingPassExecutor.cpp)).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

#include "shared/lighting/deferred_tile_class.hlsli"

namespace sw
{
    class FramePSOManager;
    class IRHIDevice;
    class RenderPipelineAsset;

    /**
     * @class DeferredTileLightingPSOTable
     * @brief 타일 종류마다의 PSO 서술체 지문입니다(PSO 는 관리자의 저장소에 있다). 렌더 스레드에서만 부른다.
     */
    class DeferredTileLightingPSOTable
    {
    public:
        /** @brief 조명 패스 PSO 를 만든 뒤(셋업) 타일 종류마다의 PSO 를 짓습니다. 셰이더는 워커가 한 번에 데우고 PSO 는 차례로 만든다. 분류를 못 쓰면 비운다. */
        void create( FramePSOManager& psoManager, const RenderPipelineAsset& pipeline, IRHIDevice& device );
        /** @brief 타일 종류 @p tileClass 의 PSO 입니다(조회만). 없으면 0 입니다. */
        [[nodiscard]] RHIPipelineStateHandle find( const FramePSOManager& psoManager, uint32 tileClass ) const;

    private:
        uint64 _arrDescHash[SW_DEFERRED_TILE_CLASS_COUNT]{}; ///< 종류마다의 서술체 지문 — 0 이면 그 종류의 PSO 가 없다
    };
} // namespace sw
