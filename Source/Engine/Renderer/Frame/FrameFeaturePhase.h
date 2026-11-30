/**
 * @file FrameFeaturePhase.h
 * @brief 렌더러 기능 표(`FrameRenderer::FeatureHooks`, FrameFeatureTable.cpp)가 도는 단계입니다.
 * @details 단계 이름은 언리얼 `FSceneViewExtension` 의 단계(BeginRenderViewFamily · PreRenderViewFamily_RenderThread)와 Godot RenderingServer 의 frame_pre_draw 자리를 따른다.
 *          모듈 확장(`IRenderExtension` · `FrameExtensionHost`)은 모듈이 내려갈 수 있는 상자 안 계약(커맨드 리스트를 주지 않는다)이라 엔진 기능은 이 표를 쓴다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /**
     * @enum FrameFeaturePhase
     * @brief 기능 훅이 불리는 단계입니다. 렌더러는 단계마다 표를 차례대로 돈다.
     */
    enum class FrameFeaturePhase : uint8
    {
        CreateDeviceResources,  ///< 셋업 — 패스 PSO 를 만든 뒤(첫 셋업 · 백버퍼 형식 변경 · 셰이더 리로드). 기능 PSO 를 짓는다
        CollectWarmPSODescs,    ///< 셋업 — 처음 그리는 프레임에 만들 PSO 의 서술을 내어 셰이더를 한 묶음으로 데운다
        BeginRenderFrame,       ///< 프레임 — GPU 씬을 올린 뒤, PSO 준비 앞(라이트 버퍼 · 볼륨 안개 · 실시간 프로브)
        PreRenderFrame,         ///< 프레임 — 이번 프레임의 PSO 가 정해진 뒤, 기록 앞(캔버스 · 입자)
        ReleaseDeviceResources, ///< 디바이스 자원 해제(백엔드 교체 · 종료)
        DiscardHistory,         ///< 뷰 기록 버리기(`FrameRenderer::discardViewTargets`). 뷰 밖에서 프레임을 넘어 쌓는 시간 누적(실시간 GI)을 처음으로 되돌린다
    };
} // namespace sw
