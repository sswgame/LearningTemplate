/**
 * @file FrameRendererUtil.h
 * @brief FrameRenderer 의 번역 단위들이 함께 쓰는 상수와 헬퍼를 정의합니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Engine/Graphics/RenderState/RenderState.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Graphics/View/RenderViewSettings.h"
#include "Engine/Renderer/Frame/AttachmentNames.h"
#include "Engine/Renderer/Pipeline/RenderGraphPassDesc.h"

#include "scene_compute_params.hlsli"

namespace sw
{
    // GPU 장면 컴퓨트의 디스패치 상수는 셰이더와 함께 컴파일하는 선언 하나다(scene_compute_params.hlsli). 굽기 크기 표도 이 sizeof 를 쓴다.
    using shadermath::GPUAnimationParams;
    using shadermath::GPUCullParams;
    using shadermath::GPUCullView;
    using shadermath::GPUMorphParams;
    using shadermath::GPUSkinParams;
    using shadermath::GPUSortParams;

    /** @brief FrameRenderer 의 번역 단위들이 함께 쓰는 헬퍼입니다(이름 상수는 `RenderPassNames.h`). */
    struct FrameRendererUtil
    {
        static constexpr uint32 kDefaultTransientSize = 1280;

        // 첨부의 클리어 색은 파이프라인 XML 의 선언이 기준이다 — 이름으로 짐작해 첨부를 만들 때 쓰던 색(SceneColor · 깊이 · 블룸)은 지웠다.
        static constexpr float4 kBlackClear = { 0.0f, 0.0f, 0.0f, 1.0f };

        /**
         * @brief 뷰의 내부 해상도 한 축(픽셀)을 냅니다. 정수 업스케일(`RenderViewSettings::_upscaleZoom`)이면 출력 사각형 픽셀 / 배율의 내림이고, 아니면
         *        출력 사각형 픽셀 × 해상도 배율의 반올림입니다. 1 보다 작아지지 않습니다.
         * @details 내림이어야 배율을 곱한 크기가 사각형 안에 들어가 Present 가 정수 배로 키울 수 있다(유니티 Pixel Perfect Camera 의 Upscale Render Texture).
         */
        static uint32 computeViewPoolExtent( float32 rectPixels, float32 resolutionScale, uint32 upscaleZoom )
        {
            if ( upscaleZoom > 0 )
                return MathUtil::max( 1u, static_cast<uint32>( rectPixels ) / upscaleZoom );
            return MathUtil::max( 1u, static_cast<uint32>( MathUtil::round( rectPixels * resolutionScale ) ) );
        }
        /** @brief 뷰 사각형 상수 둘입니다(PassCB `g_ViewRectScale` · `g_ViewRectSize`, binding.hlsli 1 절). */
        struct ViewRectConstants
        {
            float4 _scale; ///< xy 이번 사각형 / 풀 배율, zw 지난 프레임의 그 배율(지난 프레임 첨부 — TAA 히스토리)
            float4 _size;  ///< xy 사각형 픽셀, zw 1 / 풀 픽셀(셰이더가 가장자리 반 텍셀 안쪽 상한을 구한다)
        };
        /**
         * @brief 첨부 풀(@p poolWidth × @p poolHeight) 안에서 뷰가 그리는 사각형(원점 0,0)의 셰이더 상수를 냅니다. 사각형이 풀을 다 덮으면 배율이 정확히 1 이라 그림이 같습니다.
         * @details 언리얼 `FViewInfo::ViewRect` 와 `BufferUVMax`, 유니티 HDRP `_RTHandleScale` 자리다. 자동 렌더 배율은 풀을 다시 만들지 않고 이 사각형만 줄인다(RS-4).
         *          사각형은 풀보다 클 수 없다(풀은 최대 크기로 잡는다) — 넘으면 풀 크기로 자른다. 풀이 비었으면 배율 1, 크기 0 이다.
         */
        static ViewRectConstants makeViewRectConstants( uint32 rectWidth, uint32 rectHeight, uint32 poolWidth, uint32 poolHeight, const float2& previousScale )
        {
            ViewRectConstants constants{};
            const uint32      width  = MathUtil::min( rectWidth, poolWidth );
            const uint32      height = MathUtil::min( rectHeight, poolHeight );
            const float32     scaleX = poolWidth > 0 ? static_cast<float32>( width ) / static_cast<float32>( poolWidth ) : 1.0f;
            const float32     scaleY = poolHeight > 0 ? static_cast<float32>( height ) / static_cast<float32>( poolHeight ) : 1.0f;
            constants._scale         = float4{ scaleX, scaleY, previousScale._x, previousScale._y };
            constants._size          = float4{ static_cast<float32>( width ), static_cast<float32>( height ), poolWidth > 0 ? 1.0f / static_cast<float32>( poolWidth ) : 0.0f,
                                      poolHeight > 0 ? 1.0f / static_cast<float32>( poolHeight ) : 0.0f };
            return constants;
        }
        /**
         * @brief 정수 업스케일 뷰를 출력 사각형 가운데에 놓는 한 축의 시작 픽셀입니다. 남는 픽셀은 양쪽에 반씩(왼쪽 · 위가 내림) 띠로 남습니다.
         */
        static uint32 computeUpscaleOffset( uint32 rectStartPixels, uint32 rectPixels, uint32 poolPixels, uint32 upscaleZoom )
        {
            const uint32 scaledPixels = poolPixels * upscaleZoom;
            return rectStartPixels + ( scaledPixels < rectPixels ? ( rectPixels - scaledPixels ) / 2u : 0u );
        }

        /**
         * @brief GPU 인스턴스 회전의 기준 각속도와 편차 폭(라디안/초)입니다.
         * @details 편차가 기준보다 커야 인스턴스마다 속도가 확연히 갈린다. 폭이 기준보다 작으면
         *          속도 차이가 눈에 띄지 않아 결국 "다 같은 속도" 로 보인다. 그것이 이 패스를 만든 이유다.
         *          instance_animation.hlsl 이 시드 해시로 [기준, 기준+폭) 에서 속도를 고르고 방향도 정한다.
         */
        static constexpr float32 kGPUSpinBaseSpeed  = 0.35f;
        static constexpr float32 kGPUSpinSpeedRange = 1.75f;

        /**
         * @brief GPU 메시 모프의 변형 크기(로컬 단위)와 공간 주파수입니다.
         * @details 도형이 모두 단위 크기(반지름 0.5)라 진폭이 0.5 에 가까우면 원점을 지나 뒤집힌다.
         *          주파수는 정점마다 위상을 어긋나게 하는 값이다. 0 이면 도형이 통째로 커졌다 작아질 뿐
         *          형태가 변하지 않아, 모프가 실제로 적용되었는지 이미지로 구분할 수 없다.
         */
        static constexpr float32 kMeshMorphAmplitude = 0.12f;
        static constexpr float32 kMeshMorphFrequency = 6.0f;

        /**
         * @brief 디스패치 한 번이 거르는 슬롯 수의 상한입니다. 뷰 표(`GPUCullParams::_views`, scene_compute_params.hlsli)가 상수 버퍼라 GL 의 UBO 최소 상한(16 KB) 안에 든다.
         *        그림자 캐스케이드 · 점광 타일 · 비 가림이 보통 이 안에 든다. 넘으면 디스패치를 하나 더 낸다(`FramePassRecorder::dispatchCullAndSort`).
         */
        static constexpr uint32 kMaxCullViewsPerDispatch = SW_MAX_CULL_VIEWS;
        /// @brief 컬링 단계(gpu_cull.hlsl `GPUCullView::_cullPhase.x`) — 한 단계, 2 단계 가림의 앞(가려진 차례를 적는다) · 뒤(적힌 차례만 다시 판정한다).
        static constexpr uint32 kCullPhaseSingle = SW_CULL_PHASE_SINGLE;
        static constexpr uint32 kCullPhaseEarly  = SW_CULL_PHASE_EARLY;
        static constexpr uint32 kCullPhaseLate   = SW_CULL_PHASE_LATE;
        /// @brief 가림 타일 한 변(px)입니다. 타일마다 지난 장면 깊이의 최대를 하나 둔다 — HZB 의 16 px 밉(`HZBLayout::kTileMip`, hzb_build.hlsl)이 쓴다.
        static constexpr uint32 kOcclusionTileSize = 16;

        /**
         * @brief IEEE half(16비트) 한 채널을 [0,1] 로 자른 8비트 값으로 바꿉니다.
         * @details HDR 첨부를 PPM 으로 덤프할 때만 쓴다. 톤매핑하지 않고 그냥 자른다. 이 덤프는
         *          이미지를 예쁘게 보려는 것이 아니라 그 단계에 무엇이 들어 있나 를 보려는 것이다.
         */
        static uint8 halfToUnorm8( uint16 bits )
        {
            const half value = half::fromBits( bits );
            if ( ( bits & 0x8000u ) != 0u )
                return 0; // 음수(-0 · 음의 NaN 포함)는 0으로 자른다.
            if ( value.isFinite() == false )
                return 255; // Inf 나 NaN 은 눈에 띄게 흰색으로 둔다. unorm8::fromFloat 는 NaN 을 0 으로 만들어 따로 가른다.
            return unorm8::fromFloat( value.toFloat() ).getRaw();
        }

        // 이름 목록에서 있는 첫 첨부를 고르던 도우미(`pickFirstExisting`)는 지웠다 — 선언 대신 이름으로 짐작하는 모양이라 다시 쓰지 못하게 했다.
    };
} // namespace sw
