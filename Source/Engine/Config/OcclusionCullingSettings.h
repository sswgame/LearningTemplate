/**
 * @file OcclusionCullingSettings.h
 * @brief GPU 컬링의 HZB 가림 판정 설정입니다. 값은 엔진 설정(`Config/Engine/EngineConfig.json` 의 `_render._occlusionCulling`)에 있고 이 헤더는 모양만 둡니다.
 * @details 렌더러 헤더(`FrameRenderState.h`)가 엔진 설정 전체를 끌어오지 않게 섹션 형식만 따로 둔다. 가림 판정을 켜고 끄는 것은 실행 인자 `-gv_occlusionCulling`(프레임 설정)이고,
 *          여기는 켜졌을 때의 모양(2 단계 · 문턱)이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct OcclusionCullingSettings
     * @brief HZB 가림 판정의 설정입니다(모든 칸이 필수). 범위 밖이면 엔진 설정 읽기가 칸 이름과 함께 실패한다(`PROPERTY( Min/Max )`, 기본값으로 대신하지 않는다).
     */
    REFLECT()
    struct SW_API OcclusionCullingSettings
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Two-phase occlusion: re-test the instances the last-frame HZB rejected against an HZB built from this frame's depth prepass, and draw the ones now visible" )
        bool _bTwoPhase{};
        // 상한 4 는 스레드 하나가 읽는 4 x 4 = 16 텍셀이다(gpu_cull.hlsl `kMaxHZBFootprint`).
        PROPERTY( Required, Min = 1, Max = 4, Tooltip = "HZB texels read per axis by one occlusion test, in [1, 4] - the mip is picked so the screen rect spans at most this many texels (2 reads 2 x 2)" )
        uint32 _footprintTexels{ 0 };
        PROPERTY( Required, Min = 0.0, Tooltip = "NDC depth bias, >= 0 - an instance is occluded only when its nearest depth is farther than the HZB max depth plus this" )
        float32 _depthBias{ -1.0f };
    };
} // namespace sw
