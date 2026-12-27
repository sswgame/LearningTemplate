// 에셋 종류별 카드 썸네일 그리기입니다(MVVM View). 종류의 등록 · 열기 · 뷰포트 놓기는 `AssetTypeActions/Model/<종류>AssetTypeActions.cpp` 다.
#include "pch.h"

#include "Editor/AssetTypeActions/EditorAssetThumbnailRenderer.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorAssetThumbnailRendererInternal final
        {
            static constexpr float32 kCheckerMargin = 4.0f;

            /** @brief 밝은 면(머티리얼 하이라이트 · 셰이더 윤곽)을 글자색 쪽으로 섞는 비율입니다. */
            static constexpr float32 kHighlightTextMix = 0.5f;
            /** @brief 프리팹 큐브 왼쪽 · 오른쪽 면의 밝기 배율입니다(윗면이 1). */
            static constexpr float32 kPrefabLeftFaceBrightness  = 0.8f;
            static constexpr float32 kPrefabRightFaceBrightness = 0.65f;
        };
    } // namespace

    /** @brief 오디오 — 이퀄라이저 막대. */
    bool EditorAssetThumbnailRenderer::drawAudio( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition )
    {
        constexpr int32   kBarCount                = 5;
        constexpr float32 kArrBarHeight[kBarCount] = { 0.25f, 0.55f, 0.95f, 0.65f, 0.35f };
        constexpr float32 kBarWidth                = 3.0f;
        constexpr float32 kBarGap                  = 3.0f;
        constexpr float32 kTotalWidth              = kBarCount * kBarWidth + ( kBarCount - 1 ) * kBarGap;
        constexpr float32 kMaxBarHeightRatio       = 0.45f; ///< 가장 긴 막대가 썸네일 높이에서 차지하는 비

        const float32 height  = maxPosition._y - minPosition._y;
        const float32 centerX = minPosition._x + ( maxPosition._x - minPosition._x ) * 0.5f;
        const float32 centerY = minPosition._y + height * 0.5f;
        const float32 startX  = centerX - kTotalWidth * 0.5f;
        for ( int32 barIndex = 0; barIndex < kBarCount; ++barIndex )
        {
            const float32 barX      = startX + static_cast<float32>( barIndex ) * ( kBarWidth + kBarGap );
            const float32 barHeight = height * kMaxBarHeightRatio * kArrBarHeight[barIndex];
            pDrawList->AddRectFilled( ImVec2( barX, centerY - barHeight * 0.5f ), ImVec2( barX + kBarWidth, centerY + barHeight * 0.5f ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Audio" ) ), 1.0f );
        }
        return true;
    }

    /** @brief 머티리얼 — 스페큘러 음영을 넣은 구. */
    bool EditorAssetThumbnailRenderer::drawMaterial( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition )
    {
        constexpr float32 kBallRadiusRatio       = 0.26f; ///< 썸네일 폭 대비 구의 반지름
        constexpr int32   kBallSegmentCount      = 24;
        constexpr float32 kHighlightOffsetRatio  = 0.32f; ///< 구 반지름 대비 — 왼쪽 위로 치우친 하이라이트
        constexpr float32 kHighlightRadiusRatio  = 0.35f;
        constexpr int32   kHighlightSegmentCount = 16;
        constexpr float32 kSpecularOffsetRatio   = 0.38f; ///< 하이라이트 안의 가장 밝은 점
        constexpr float32 kSpecularRadiusRatio   = 0.15f;
        constexpr int32   kSpecularSegmentCount  = 12;

        const float32 width   = maxPosition._x - minPosition._x;
        const float32 centerX = minPosition._x + width * 0.5f;
        const float32 centerY = minPosition._y + ( maxPosition._y - minPosition._y ) * 0.5f;
        const float32 radius  = width * kBallRadiusRatio;
        pDrawList->AddCircleFilled( ImVec2( centerX, centerY ), radius, EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Material" ) ), kBallSegmentCount );
        pDrawList->AddCircleFilled( ImVec2( centerX - radius * kHighlightOffsetRatio, centerY - radius * kHighlightOffsetRatio ), radius * kHighlightRadiusRatio, EditorColorUtil::toImU32( Color::lerp( SW_THEME_COLOR( "Asset", "Material" ), SW_THEME_COLOR( "Base", "Text" ), EditorAssetThumbnailRendererInternal::kHighlightTextMix ) ), kHighlightSegmentCount );
        pDrawList->AddCircleFilled( ImVec2( centerX - radius * kSpecularOffsetRatio, centerY - radius * kSpecularOffsetRatio ), radius * kSpecularRadiusRatio, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Text" ) ), kSpecularSegmentCount );
        return true;
    }

    /** @brief 프리팹 — 등각 큐브. */
    bool EditorAssetThumbnailRenderer::drawPrefab( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition )
    {
        constexpr float32 kCubeSizeRatio  = 0.22f; ///< 썸네일 폭 대비 큐브의 기준 길이(아래 비는 이 길이 대비)
        constexpr float32 kTopApexRise    = 1.1f;  ///< 윗면 뒤 꼭짓점의 높이
        constexpr float32 kSideReach      = 0.9f;  ///< 좌우 꼭짓점까지의 폭
        constexpr float32 kShoulderRise   = 0.55f; ///< 좌우 위 꼭짓점의 높이
        constexpr float32 kSideDrop       = 0.35f; ///< 좌우 아래 꼭짓점의 깊이
        constexpr float32 kBottomApexDrop = 0.9f;  ///< 앞 아래 꼭짓점의 깊이

        const float32 width     = maxPosition._x - minPosition._x;
        const float32 centerX   = minPosition._x + width * 0.5f;
        const float32 centerY   = minPosition._y + ( maxPosition._y - minPosition._y ) * 0.5f;
        const float32 size      = width * kCubeSizeRatio;
        ImVec2        arrTop[4] = { ImVec2( centerX, centerY - size * kTopApexRise ), ImVec2( centerX + size * kSideReach, centerY - size * kShoulderRise ), ImVec2( centerX, centerY ),
                                    ImVec2( centerX - size * kSideReach, centerY - size * kShoulderRise ) };
        pDrawList->AddConvexPolyFilled( arrTop, 4, EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Prefab" ) ) );

        ImVec2 arrLeft[4] = { ImVec2( centerX - size * kSideReach, centerY - size * kShoulderRise ), ImVec2( centerX, centerY ), ImVec2( centerX, centerY + size * kBottomApexDrop ),
                              ImVec2( centerX - size * kSideReach, centerY + size * kSideDrop ) };
        pDrawList->AddConvexPolyFilled( arrLeft, 4, EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Prefab" ).scaleBrightness( EditorAssetThumbnailRendererInternal::kPrefabLeftFaceBrightness ) ) );

        ImVec2 arrRight[4] = { ImVec2( centerX, centerY ), ImVec2( centerX + size * kSideReach, centerY - size * kShoulderRise ), ImVec2( centerX + size * kSideReach, centerY + size * kSideDrop ),
                               ImVec2( centerX, centerY + size * kBottomApexDrop ) };
        pDrawList->AddConvexPolyFilled( arrRight, 4, EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Prefab" ).scaleBrightness( EditorAssetThumbnailRendererInternal::kPrefabRightFaceBrightness ) ) );
        return true;
    }

    /** @brief 씬 — 나침반. */
    bool EditorAssetThumbnailRenderer::drawScene( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition )
    {
        constexpr float32 kRingRadiusRatio  = 0.26f; ///< 썸네일 폭 대비 나침반 테의 반지름
        constexpr int32   kRingSegmentCount = 18;
        constexpr float32 kNeedleReachRatio = 0.28f; ///< 테를 조금 넘는 십자 바늘의 반 길이
        constexpr float32 kStrokeWidth      = 1.5f;

        const float32 width   = maxPosition._x - minPosition._x;
        const float32 centerX = minPosition._x + width * 0.5f;
        const float32 centerY = minPosition._y + ( maxPosition._y - minPosition._y ) * 0.5f;
        pDrawList->AddCircle( ImVec2( centerX, centerY ), width * kRingRadiusRatio, EditorColorUtil::toImU32( SW_THEME_COLOR( "Signal", "Success" ) ), kRingSegmentCount, kStrokeWidth );
        pDrawList->AddLine( ImVec2( centerX, centerY - width * kNeedleReachRatio ), ImVec2( centerX, centerY + width * kNeedleReachRatio ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "AxisX" ) ), kStrokeWidth );
        pDrawList->AddLine( ImVec2( centerX - width * kNeedleReachRatio, centerY ), ImVec2( centerX + width * kNeedleReachRatio, centerY ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "AxisZ" ) ), kStrokeWidth );
        return true;
    }

    /** @brief 셰이더 — 다이아몬드(프리즘). */
    bool EditorAssetThumbnailRenderer::drawShader( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition )
    {
        constexpr float32 kDiamondRadiusRatio = 0.24f; ///< 썸네일 폭 대비 다이아몬드의 세로 반지름
        constexpr float32 kDiamondWidthRatio  = 0.85f; ///< 세로 반지름 대비 가로 반지름
        constexpr float32 kOutlineWidth       = 1.5f;

        const float32 width        = maxPosition._x - minPosition._x;
        const float32 centerX      = minPosition._x + width * 0.5f;
        const float32 centerY      = minPosition._y + ( maxPosition._y - minPosition._y ) * 0.5f;
        const float32 radius       = width * kDiamondRadiusRatio;
        ImVec2        arrCorner[4] = { ImVec2( centerX, centerY - radius ), ImVec2( centerX + radius * kDiamondWidthRatio, centerY ), ImVec2( centerX, centerY + radius ), ImVec2( centerX - radius * kDiamondWidthRatio, centerY ) };
        pDrawList->AddConvexPolyFilled( arrCorner, 4, EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Shader" ) ) );
        pDrawList->AddPolyline( arrCorner, 4, EditorColorUtil::toImU32( Color::lerp( SW_THEME_COLOR( "Asset", "Shader" ), SW_THEME_COLOR( "Base", "Text" ), EditorAssetThumbnailRendererInternal::kHighlightTextMix ) ), ImDrawFlags_Closed, kOutlineWidth );
        return true;
    }

    bool EditorAssetThumbnailRenderer::drawTexture( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition )
    {
        constexpr float32 kFrameNearRatio     = 0.16f; ///< 액자 테두리의 왼쪽 · 위(썸네일 크기 대비)
        constexpr float32 kFrameFarRatio      = 0.84f; ///< 액자 테두리의 오른쪽 · 아래
        constexpr float32 kSunOffsetXRatio    = 0.15f; ///< 가운데에서 오른쪽 위로 치우친 해
        constexpr float32 kSunOffsetYRatio    = 0.12f;
        constexpr float32 kSunRadiusRatio     = 0.08f;
        constexpr float32 kHillHalfWidthRatio = 0.22f; ///< 산(삼각형)의 밑변 반 폭
        constexpr float32 kHillBaseRatio      = 0.22f; ///< 가운데에서 밑변까지 내려간 깊이
        constexpr float32 kHillPeakRatio      = 0.05f; ///< 가운데에서 봉우리까지 올라간 높이

        const float32 width   = maxPosition._x - minPosition._x;
        const float32 height  = maxPosition._y - minPosition._y;
        const float32 centerX = minPosition._x + width * 0.5f;
        const float32 centerY = minPosition._y + height * 0.5f;

        // 체크무늬 배경. 격자는 정수 인덱스로 돈다 — 위치는 곱셈 한 번, 셀 색은 인덱스 합의 홀짝이다.
        constexpr float32 kCheckerSize = 6.0f;
        const float32     startX       = minPosition._x + EditorAssetThumbnailRendererInternal::kCheckerMargin;
        const float32     startY       = minPosition._y + EditorAssetThumbnailRendererInternal::kCheckerMargin;
        const int32       countX       = static_cast<int32>( MathUtil::max( ( maxPosition._x - EditorAssetThumbnailRendererInternal::kCheckerMargin - startX ) / kCheckerSize, 0.0f ) ) + 1;
        const int32       countY       = static_cast<int32>( MathUtil::max( ( maxPosition._y - EditorAssetThumbnailRendererInternal::kCheckerMargin - startY ) / kCheckerSize, 0.0f ) ) + 1;
        for ( int32 indexY = 0; indexY < countY; ++indexY )
        {
            const float32 y = startY + static_cast<float32>( indexY ) * kCheckerSize;
            if ( y >= maxPosition._y - EditorAssetThumbnailRendererInternal::kCheckerMargin )
                break;

            for ( int32 indexX = 0; indexX < countX; ++indexX )
            {
                const float32 x = startX + static_cast<float32>( indexX ) * kCheckerSize;
                if ( x >= maxPosition._x - EditorAssetThumbnailRendererInternal::kCheckerMargin )
                    break;

                const bool bDark = ( ( indexX + indexY ) % 2 ) == 0;
                pDrawList->AddRectFilled( ImVec2( x, y ), ImVec2( x + kCheckerSize, y + kCheckerSize ),
                                          bDark ? EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "FrameBg" ) ) : EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "HeaderBg" ) ) );
            }
        }
        // 액자 테두리 · 해 · 산
        pDrawList->AddRect( ImVec2( minPosition._x + width * kFrameNearRatio, minPosition._y + height * kFrameNearRatio ), ImVec2( minPosition._x + width * kFrameFarRatio, minPosition._y + height * kFrameFarRatio ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Text" ) ),
                            2.0f );
        pDrawList->AddCircleFilled( ImVec2( centerX + width * kSunOffsetXRatio, centerY - height * kSunOffsetYRatio ), width * kSunRadiusRatio, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Highlight" ) ) );
        ImVec2 arrTriangle[3] = { ImVec2( centerX - width * kHillHalfWidthRatio, centerY + height * kHillBaseRatio ), ImVec2( centerX, centerY - height * kHillPeakRatio ), ImVec2( centerX + width * kHillHalfWidthRatio, centerY + height * kHillBaseRatio ) };
        pDrawList->AddConvexPolyFilled( arrTriangle, 3, EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Texture" ) ) );
        return true;
    }
} // namespace sw::editor
