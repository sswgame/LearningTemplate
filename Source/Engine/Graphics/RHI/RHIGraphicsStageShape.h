/**
 * @file RHIGraphicsStageShape.h
 * @brief 그래픽스 PSO 하나의 스테이지 구성(붙는 스테이지 · 컬러 RT 수)입니다. 셰이더 요청(`RHIGraphicsShaderRequest`)이 서술체에서 한 번 판정하고 컴파일된 스테이지(`RHICompiledGraphicsStages`)는 컬러 RT 수만 옮겨 싣는다(스테이지가 붙었는지는 바이트코드가 답한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /** @brief 스테이지 구성 칸입니다. 셰이더 요청이 판정 한 번에 쓰는 기반이다(내보내는 형식의 바탕이라 C4275 를 피하려 함께 내보낸다). */
    struct SW_API RHIGraphicsStageShape
    {
        uint32                 _numRenderTargets;       ///< 파이프라인이 선언할 컬러 RT 수(뎁스 전용이면 0, 그 밖엔 1 이상)
        uint8                  _bHasPixelShader    : 1; ///< 픽셀 스테이지를 붙이는가
        uint8                  _bDepthOnly         : 1; ///< 뎁스만 쓰는 파이프라인인가(RT 0 개 + 뎁스 테스트)
        uint8                  _bHasGeometryShader : 1; ///< 지오메트리 스테이지를 붙이는가
        uint8                  _bHasTessellation   : 1; ///< 헐 · 도메인 스테이지를 붙이는가
        [[maybe_unused]] uint8 _reserved           : 4;

        RHIGraphicsStageShape() noexcept
            : _numRenderTargets{ 1 }
            , _bHasPixelShader{ SW_FALSE }
            , _bDepthOnly{ SW_FALSE }
            , _bHasGeometryShader{ SW_FALSE }
            , _bHasTessellation{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };
} // namespace sw
