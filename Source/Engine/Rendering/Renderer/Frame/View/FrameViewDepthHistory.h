/**
 * @file FrameViewDepthHistory.h
 * @brief 뷰 하나의 깊이 히스토리입니다 — 지난 장면 깊이의 사본과, 그 사본에서 짓는 HZB · 가림 타일. 셋은 장면 깊이 첨부의 크기를 따르고 함께 놓인다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/Core/RHISurfaceExtent.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"
#include "Engine/Rendering/Renderer/Frame/View/HZBLayout.h"

namespace sw
{
    class IRHIDevice;
    struct RenderView;

    /**
     * @struct HZBPyramid
     * @brief 방금 지은 HZB 피라미드 하나입니다 — 버퍼의 SRV · 배치 · 그 깊이를 그린 뷰-투영. 짓지 못했으면 비어 있다(`isValid`).
     * @details 짓는 쪽(`HZBOcclusion::record`)이 값으로 돌려준다. 뷰 그래프 패스는 자기가 지은 값을 바로 쓰고 뷰에 적지 않는다 — 두 패스가 다른 워커에서 함께 기록된다.
     */
    struct HZBPyramid
    {
        HZBLayout         _layout{};
        float4x4          _viewProj{};
        RHIBufferSRVIndex _srv{ kInvalidDescriptorIndex };

        /** @brief 지은 피라미드면 true 입니다. */
        bool isValid() const { return _layout._mipCount > 0; }
    };

    /**
     * @struct FrameViewDepthHistory
     * @brief 뷰가 프레임을 넘어 유지하는 깊이입니다. 크기를 정해 만드는 일은 `FrameViewResources` 가, 채우고 짓는 일은 깊이 히스토리 · HZB 패스가 한다.
     */
    struct FrameViewDepthHistory
    {
        /**
         * @brief 지난 프레임에 이 뷰가 남긴 장면 깊이의 R32 실수 사본(RT · RW 텍스처)입니다. GPU 입자의 깊이 충돌이 읽는다(`recordDepthHistories`).
         * @details 깊이 텍스처는 RW 텍스처가 될 수 없고 에뮬 백엔드의 컴퓨트는 샘플 텍스처를 못 읽어서, 프레임 처음에 풀스크린으로 옮겨 둔다.
         *          장면 깊이 첨부는 프레임 사이에 그대로 남아 있으므로 옮기는 때는 다음 프레임의 프레임 그래프다(복사본을 프레임 끝에 따로 만들지 않는다).
         */
        RHITextureSlot                            _copy;
        float4x4                                  _viewProj{}; ///< 장면 깊이를 그린 프레임의 뷰-투영(그 프레임 끝에 적는다)
        float3                                    _eye{};      ///< 그 프레임의 눈 위치
        RHIRejectedRequestCache<RHILogicalExtent> _hzbCreate;  ///< HZB · 가림 타일을 못 만든 깊이 크기. 같은 크기로는 다시 만들지 않는다(장치를 놓으면 지운다)
        /**
         * @brief HZB 피라미드 — 깊이 사본에서 지은 최소 · 최대 깊이 밉 사슬의 구조 버퍼(float2, SRV + UAV, 배치는 `HZBLayout`)입니다. 컬링의 가림 판정(t2)과 화면 공간 반사(t11)가 읽는다.
         * @details 풀(텍스처) 크기의 배치로 만든다(`FrameViewResources::ensureHZB`). 한 프레임에 여러 번 덮어 짓는다(`HZBOcclusion` 머리말) —
         *          `_framePyramid` 는 프레임 처음(프레임 패스 `HZBBuild`)에 지은 것이다(짓지 않은 프레임은 비어 있다). 뷰 그래프의 두 패스가 지은 것은 그 패스 안에만 있다.
         */
        RHIStructuredBuffer _hzb;
        HZBPyramid          _framePyramid{};
        /**
         * @brief 가림 타일 — HZB 의 16 px 밉(`HZBLayout::kTileMip`)의 최소 · 최대 깊이를 타일 격자(`HZBLayout::kOcclusionTileSize` px, 텍스처 크기 기준)로 옮긴 구조 버퍼(float2, SRV + UAV)입니다.
         * @details 주 시점의 것을 게임 스레드가 몇 프레임 늦게 되읽는다(`HZBOcclusion::requestReadback`). `_bOcclusionTilesThisFrame` 은 이번 프레임 처음 짓기에서 타일을 썼는지다.
         */
        RHIStructuredBuffer _occlusionTiles;
        uint32              _occlusionColumns{ 0 };
        uint32              _occlusionRows{ 0 };
        uint8               _bLastFrameDepthValid{ SW_FALSE }; ///< 장면 깊이 첨부에 이 뷰가 그린 깊이가 남아 있다(풀을 새로 만들면 내린다)
        uint8               _bOcclusionTilesThisFrame{ SW_FALSE };

        /** @brief HZB 와 가림 타일 버퍼가 모두 있으면 true 입니다(둘은 함께 만든다). */
        bool hasHZB() const { return _hzb.isValid() && _occlusionTiles.isValid(); }
        /** @brief 이번 프레임의 HZB · 가림 타일 표시를 비웁니다. 짓는 쪽이 다시 켠다 — 짓는 패스가 없는 파이프라인에서 지난 표시로 낡은 피라미드를 읽지 않게 한다. */
        void clearHZBState();
        /** @brief 이번 프레임에 장면 깊이를 그린 시점 @p renderView 를 적습니다 — 다음 프레임의 사본이 짝이 된다. 사본이 없는 뷰(2D)는 적지 않는다. */
        void rememberSceneDepth( const RenderView& renderView );
        /** @brief HZB 와 가림 타일 버퍼를 놓습니다. */
        void releaseHZB( IRHIDevice* pDevice );
        /** @brief 사본 · HZB · 가림 타일을 놓고 표시를 비웁니다. 디바이스가 없으면 핸들만 잊고, 못 만든 크기의 기록도 버린다. */
        void release( IRHIDevice* pDevice );
    };
} // namespace sw
