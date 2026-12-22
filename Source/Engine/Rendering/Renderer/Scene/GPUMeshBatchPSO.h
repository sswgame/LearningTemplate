/**
 * @file GPUMeshBatchPSO.h
 * @brief 메시 배치를 그릴 PSO 하나와 그 바인딩 레이아웃 · 만들기 상태입니다.
 */
#pragma once
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"

namespace sw
{
    class ShaderBindingLayout;

    /**
     * @struct GPUMeshBatchPSO
     * @brief 메시 배치를 그릴 PSO 하나입니다(같은 변형 조건의 배치가 나눠 쓴다).
     */
    struct GPUMeshBatchPSO
    {
        RHIPipelineStateHandle           _pso{ 0 };           ///< 그릴 PSO — 0 이면(만드는 중 · 실패 · 없음) 그 배치는 그리지 않는다. `_state` 가 `Building` 인데 0 이 아니면 직전 변형이나 기본 변형이다
        const ShaderBindingLayout*       _pLayout{ nullptr }; ///< `_pso` 의 바인딩 레이아웃
        RenderPSOCache::MaterialPSOState _state{ RenderPSOCache::MaterialPSOState::Absent };
        /// @brief `Building` 인데 기본 변형(`GPUShaderPermutation::_basePermutation`)으로 대신 그리면 1 입니다. 캡처는 이 묶음도 기다린다(`FrameRecorder::getPendingPSOBatchCount`) — 대신 그린 그림이 사진에 들지 않게.
        uint8 _bBaseFallback{ SW_FALSE };
    };
} // namespace sw
