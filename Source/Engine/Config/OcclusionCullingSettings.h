/**
 * @file OcclusionCullingSettings.h
 * @brief GPU 컬링의 HZB 가림 판정 설정입니다. 값은 엔진 설정(`Config/Engine/EngineConfig.json` 의 `_render._occlusionCulling`)에 있고 이 헤더는 모양만 둡니다.
 * @details 렌더러 헤더(`FrameRenderState.h`)가 엔진 설정 전체를 끌어오지 않게 섹션 형식만 따로 둔다. 가림 판정을 켜고 끄는 것은 실행 인자 `-gv_occlusionCulling`(프레임 설정)이고,
 *          여기는 켜졌을 때의 모양(2 단계 · 문턱)이다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Reflection/ReflectionValidation.h"

namespace sw
{
    /**
     * @struct OcclusionCullingSettings
     * @brief HZB 가림 판정의 설정입니다(모든 칸이 필수). 맞지 않으면 `validate` 가 이유를 남기고 엔진 설정 읽기가 실패한다(기본값으로 대신하지 않는다).
     */
    REFLECT()
    struct SW_API OcclusionCullingSettings
    {
        REFLECT_BODY();

        /// 판정이 한 축에 읽는 HZB 텍셀 상한의 최댓값입니다. 스레드 하나가 최대 4 x 4 = 16 번 읽는다(gpu_cull.hlsl `kMaxHZBFootprint`).
        static constexpr uint32 kMaxFootprintTexels = 4;

        PROPERTY( Required, Tooltip = "Two-phase occlusion: re-test the instances the last-frame HZB rejected against an HZB built from this frame's depth prepass, and draw the ones now visible" )
        bool _bTwoPhase{};
        PROPERTY( Required, Tooltip = "HZB texels read per axis by one occlusion test, in [1, 4] - the mip is picked so the screen rect spans at most this many texels (2 reads 2 x 2)" )
        uint32 _footprintTexels{ 0 };
        PROPERTY( Required, Tooltip = "NDC depth bias, >= 0 - an instance is occluded only when its nearest depth is farther than the HZB max depth plus this" )
        float32 _depthBias{ -1.0f };

        /** @brief 칸의 범위를 봅니다(`EngineConfig::validate` 가 부른다). */
        void validate( ValidationContext& context ) const
        {
            if ( _footprintTexels < 1u || _footprintTexels > kMaxFootprintTexels )
            {
                context.addError( "OcclusionCullingSettings.Invalid", "_render._occlusionCulling._footprintTexels must be in [1, 4]" );
                return;
            }
            if ( _depthBias < 0.0f )
            {
                context.addError( "OcclusionCullingSettings.Invalid", "_render._occlusionCulling._depthBias must be >= 0" );
                return;
            }
            return;
        }
    };
} // namespace sw
