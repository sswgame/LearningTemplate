/**
 * @file LODView.h
 * @brief LOD 판정에 쓰는 뷰(뷰-투영 · 눈 위치 · 절두체)와 화면 크기 식입니다. 애니메이션 LOD 와 메시 LOD 가 같은 식을 씁니다.
 * @details 언리얼 `ComputeBoundsScreenSize` 처럼 화면 크기는 뷰의 일이라 그래픽스 층에 둔다 — 메시 LOD(오브젝트 층)가 애니메이션(기능 층)을 include 하지 않게.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Frustum.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /**
     * @struct LODView
     * @brief LOD 판정에 쓰는 뷰 하나입니다(뷰-투영 · 눈 위치 · 그 행렬에서 뽑은 절두체). `make` 로 만듭니다.
     */
    struct SW_API LODView
    {
        float4x4 _viewProj{};
        float3   _position{};
        Frustum  _frustum{};
        /**
         * @brief 어느 프레임에 어떤 시점으로 그릴지를 게임 걸음이 아니라 호스트가 정하는 뷰입니다(갱신 주기 · GPU 예산으로 고르는 CCTV · 거울 · 반사, 에디터 씬 뷰).
         * @details 실제 시간을 따라가므로 게임 판정에 닿는 LOD(`IAnimationLODClient::shouldUpdateBonesWhenNotRendered`)는 이 뷰를 세지 않고, 걸음마다 뷰를 바꿀 때(`RenderPacketBuilder::advanceLODViews`)는 지난 패킷의 것을 둔다.
         */
        uint8 _bHostDriven{ SW_FALSE };

        /** @brief 뷰-투영과 눈 위치로 만듭니다(절두체를 한 번 뽑아 둡니다). */
        static LODView make( const float4x4& viewProj, const float3& position )
        {
            LODView view{};
            view._viewProj = viewProj;
            view._position = position;
            view._frustum  = Frustum::fromViewProjection( viewProj );
            return view;
        }

        /**
         * @brief 경계 구가 뷰에 차지하는 화면 크기(지름 / 화면 높이)입니다. 절두체 밖이면 0 입니다.
         * @details 행벡터 규약이라 클립 y = dot( p, 열 1 ), w = dot( p, 열 3 ) 입니다. 강체 뷰 행렬이면 열 1 의 xyz 길이가 투영의 y 배율(cot( fov / 2 ))이고,
         *          화면 크기 = 반지름 × 배율 / w 입니다(직교 투영이면 w = 1). 눈이 구 안에 있으면 1 로 봅니다.
         */
        static float32 computeScreenSize( const LODView& view, const float3& center, float32 radius );
        /**
         * @brief 경계 구 자리에서 화면에 NDC 높이 @p errorNDC 만큼으로 보이는 월드 길이(그 자리의 허용 오차)입니다. 절두체 밖이면 `MathUtil::kMaxFloat`, 눈이 구 안이면 0 입니다.
         * @details 길이 L 은 화면에 L × 배율 / w 의 NDC 높이를 차지하므로 허용 길이 = errorNDC × w / 배율이다. 단계 오차 × 투영 / 깊이 <= 허용 픽셀 판정을 길이 쪽으로 옮긴 것으로,
         *          언리얼 Nanite · HLOD 의 화면 오차 판정과 같은 자리다. 구 중심이 카메라 뒤면(절두체에는 걸친 큰 구) w 대신 눈까지의 거리로 잰다. GPU 컬링(`gpu_cull.hlsl` `computeLODAllowedError`)이 같은 식을 쓴다.
         */
        static float32 computeAllowedError( const LODView& view, const float3& center, float32 radius, float32 errorNDC );
        /**
         * @brief 화면 크기 식(`computeScreenSize`)이 읽는 투영의 두 항입니다. GPU 컬링의 인스턴스 LOD 선택(`gpu_cull.hlsl`)이 같은 식을 쓰도록 한 곳에서 뽑는다.
         * @param outArrDepthRow 클립 w 를 만드는 열(m14, m24, m34, m44) — `w = dot( center, xyz ) + w`
         * @param outScaleY      투영의 y 배율(열 1 의 xyz 길이)
         */
        static void computeProjectionTerms( const float4x4& viewProj, float32 ( &outArrDepthRow )[4], float32& outScaleY );
    };

    /**
     * @struct LODViewSet
     * @brief LOD 를 잴 뷰 묶음입니다(이번 프레임 뷰들과 대기 뷰 — 컷 프리롤). 메시 LOD · 텍스처 스트리밍 · 애니메이션 LOD 가 같은 판정을 씁니다.
     * @details 대기 뷰에서 보일 것은 컷 전부터 그 크기로 판정한다 — 컷 첫 프레임에 낮은 LOD · 지난 포즈로 보이지 않게.
     */
    struct SW_API LODViewSet
    {
        vector<LODView>   _listView{};
        optional<LODView> _pendingView{};

        /**
         * @brief 잴 뷰가 하나라도 있으면 true 입니다.
         * @details 뷰가 0 개인 프레임(카메라를 지운 프레임 · 씬을 바꾸는 사이)은 "모른다" 이지 "멀다" 가 아니다 — 쓰는 쪽은 지난 단계 · 등급을 그대로 둔다. 화면 크기 0 으로 고르면 모두 가장 거친 단계로 간다.
         */
        bool hasViewToMeasure() const { return _listView.empty() == false || _pendingView.has_value(); }
        /** @brief 모든 뷰에서 본 가장 큰 화면 크기(`LODView::computeScreenSize`)입니다. 어느 뷰에도 없으면 0 입니다. */
        float32 computeScreenSize( const float3& center, float32 radius ) const;
        /**
         * @brief 화면 밖의 물체가 그림자를 화면에 드리우면 그 거리의 화면 크기, 아니면 0 입니다.
         * @details 물체 구(@p center · @p radius)와 그림자 끝 구(@p shadowEnd · @p endRadius — 지역 빛은 멀수록 넓어진다)를 감싸는 범위가 어느 뷰에 걸리는지 봅니다. 크기는 물체 자리의 거리로 잽니다(절두체 밖이라 투영 깊이를 못 쓴다).
         */
        float32 computeShadowScreenSize( const float3& center, float32 radius, const float3& shadowEnd, float32 endRadius ) const;
        /** @brief 모든 뷰에서 본 가장 작은 허용 오차(`LODView::computeAllowedError`)입니다. 어느 뷰에도 없으면 `MathUtil::kMaxFloat` 입니다. */
        float32 computeAllowedError( const float3& center, float32 radius, float32 errorNDC ) const;
    };
} // namespace sw
