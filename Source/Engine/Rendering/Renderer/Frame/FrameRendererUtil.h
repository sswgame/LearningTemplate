/**
 * @file FrameRendererUtil.h
 * @brief GPU 장면 컴퓨트(컬링 · 변형 · 정렬)를 거는 번역 단위들이 함께 쓰는 디스패치 상수 이름과 컬링 상수입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "shared/scene/scene_compute_params.hlsli"

namespace sw
{
    // GPU 장면 컴퓨트의 디스패치 상수는 셰이더와 함께 컴파일하는 선언 하나다(scene_compute_params.hlsli). 굽기 크기 표도 이 sizeof 를 쓴다.
    using shadermath::GPUAnimationParams;
    using shadermath::GPUCullParams;
    using shadermath::GPUCullView;
    using shadermath::GPUMeshletCullParams;
    using shadermath::GPUMorphParams;
    using shadermath::GPUSkinParams;
    using shadermath::GPUSortParams;

    /** @brief GPU 컬링 디스패치의 상수입니다. 값은 셰이더와 같은 매크로 하나다. */
    struct FrameRendererUtil
    {
        /**
         * @brief 디스패치 한 번이 거르는 슬롯 수의 상한입니다. 뷰 표(`GPUCullParams::_views`, scene_compute_params.hlsli)가 상수 버퍼라 GL 의 UBO 최소 상한(16 KB) 안에 든다.
         *        그림자 캐스케이드 · 점광 타일 · 비 가림이 보통 이 안에 든다. 넘으면 디스패치를 하나 더 낸다(`FramePassRecorder::dispatchCullAndSort`).
         */
        static constexpr uint32 kMaxCullViewsPerDispatch = SW_MAX_CULL_VIEWS;
        /// @brief 컬링 단계(gpu_cull.hlsl `GPUCullView::_cullPhase.x`) — 한 단계, 2 단계 가림의 앞(가려진 차례를 적는다) · 뒤(적힌 차례만 다시 판정한다).
        static constexpr uint32 kCullPhaseSingle = SW_CULL_PHASE_SINGLE;
        static constexpr uint32 kCullPhaseEarly  = SW_CULL_PHASE_EARLY;
        static constexpr uint32 kCullPhaseLate   = SW_CULL_PHASE_LATE;
    };
} // namespace sw
