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

        const float32 height  = maxPosition._y - minPosition._y;
        const float32 centerX = minPosition._x + ( maxPosition._x - minPosition._x ) * 0.5f;
        const float32 centerY = minPosition._y + height * 0.5f;
        const float32 startX  = centerX - kTotalWidth * 0.5f;
        for ( int32 barIndex = 0; barIndex < kBarCount; ++barIndex )
        {
            const float32 barX      = startX + static_cast<float32>( barIndex ) * ( kBarWidth + kBarGap );
            const float32 barHeight = height * 0.45f * kArrBarHeight[barIndex];
            pDrawList->AddRectFilled( ImVec2( barX, centerY - barHeight * 0.5f ), ImVec2( barX + kBarWidth, centerY + barHeight * 0.5f ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Audio" ) ), 1.0f );
        }
        return true;
    }

    /** @brief 머티리얼 — 스페큘러 음영을 넣은 구. */
    bool EditorAssetThumbnailRenderer::drawMaterial( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition )
    {
        const float32 width   = maxPosition._x - minPosition._x;
        const float32 centerX = minPosition._x + width * 0.5f;
        const float32 centerY = minPosition._y + ( maxPosition._y - minPosition._y ) * 0.5f;
        const float32 radius  = width * 0.26f;
        pDrawList->AddCircleFilled( ImVec2( centerX, centerY ), radius, EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Material" ) ), 24 );
        pDrawList->AddCircleFilled( ImVec2( centerX - radius * 0.32f, centerY - radius * 0.32f ), radius * 0.35f, EditorColorUtil::toImU32( Color::lerp( SW_THEME_COLOR( "Asset", "Material" ), SW_THEME_COLOR( "Base", "Text" ), EditorAssetThumbnailRendererInternal::kHighlightTextMix ) ), 16 );
        pDrawList->AddCircleFilled( ImVec2( centerX - radius * 0.38f, centerY - radius * 0.38f ), radius * 0.15f, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Text" ) ), 12 );
        return true;
    }

    /** @brief 프리팹 — 등각 큐브. */
    bool EditorAssetThumbnailRenderer::drawPrefab( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition )
    {
        const float32 width     = maxPosition._x - minPosition._x;
        const float32 centerX   = minPosition._x + width * 0.5f;
        const float32 centerY   = minPosition._y + ( maxPosition._y - minPosition._y ) * 0.5f;
        const float32 size      = width * 0.22f;
        ImVec2        arrTop[4] = { ImVec2( centerX, centerY - size * 1.1f ), ImVec2( centerX + size * 0.9f, centerY - size * 0.55f ), ImVec2( centerX, centerY ),
                                    ImVec2( centerX - size * 0.9f, centerY - size * 0.55f ) };
        pDrawList->AddConvexPolyFilled( arrTop, 4, EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Prefab" ) ) );

        ImVec2 arrLeft[4] = { ImVec2( centerX - size * 0.9f, centerY - size * 0.55f ), ImVec2( centerX, centerY ), ImVec2( centerX, centerY + size * 0.9f ),
                              ImVec2( centerX - size * 0.9f, centerY + size * 0.35f ) };
        pDrawList->AddConvexPolyFilled( arrLeft, 4, EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Prefab" ).scaleBrightness( EditorAssetThumbnailRendererInternal::kPrefabLeftFaceBrightness ) ) );

        ImVec2 arrRight[4] = { ImVec2( centerX, centerY ), ImVec2( centerX + size * 0.9f, centerY - size * 0.55f ), ImVec2( centerX + size * 0.9f, centerY + size * 0.35f ),
                               ImVec2( centerX, centerY + size * 0.9f ) };
        pDrawList->AddConvexPolyFilled( arrRight, 4, EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Prefab" ).scaleBrightness( EditorAssetThumbnailRendererInternal::kPrefabRightFaceBrightness ) ) );
        return true;
    }

    /** @brief 씬 — 나침반. */
    bool EditorAssetThumbnailRenderer::drawScene( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition )
    {
        const float32 width   = maxPosition._x - minPosition._x;
        const float32 centerX = minPosition._x + width * 0.5f;
        const float32 centerY = minPosition._y + ( maxPosition._y - minPosition._y ) * 0.5f;
        pDrawList->AddCircle( ImVec2( centerX, centerY ), width * 0.26f, EditorColorUtil::toImU32( SW_THEME_COLOR( "Signal", "Success" ) ), 18, 1.5f );
        pDrawList->AddLine( ImVec2( centerX, centerY - width * 0.28f ), ImVec2( centerX, centerY + width * 0.28f ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "AxisX" ) ), 1.5f );
        pDrawList->AddLine( ImVec2( centerX - width * 0.28f, centerY ), ImVec2( centerX + width * 0.28f, centerY ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Viewport", "AxisZ" ) ), 1.5f );
        return true;
    }

    /** @brief 셰이더 — 다이아몬드(프리즘). */
    bool EditorAssetThumbnailRenderer::drawShader( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition )
    {
        const float32 width        = maxPosition._x - minPosition._x;
        const float32 centerX      = minPosition._x + width * 0.5f;
        const float32 centerY      = minPosition._y + ( maxPosition._y - minPosition._y ) * 0.5f;
        const float32 radius       = width * 0.24f;
        ImVec2        arrCorner[4] = { ImVec2( centerX, centerY - radius ), ImVec2( centerX + radius * 0.85f, centerY ), ImVec2( centerX, centerY + radius ), ImVec2( centerX - radius * 0.85f, centerY ) };
        pDrawList->AddConvexPolyFilled( arrCorner, 4, EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Shader" ) ) );
        pDrawList->AddPolyline( arrCorner, 4, EditorColorUtil::toImU32( Color::lerp( SW_THEME_COLOR( "Asset", "Shader" ), SW_THEME_COLOR( "Base", "Text" ), EditorAssetThumbnailRendererInternal::kHighlightTextMix ) ), ImDrawFlags_Closed, 1.5f );
        return true;
    }

    bool EditorAssetThumbnailRenderer::drawTexture( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition )
    {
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
        pDrawList->AddRect( ImVec2( minPosition._x + width * 0.16f, minPosition._y + height * 0.16f ), ImVec2( minPosition._x + width * 0.84f, minPosition._y + height * 0.84f ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Text" ) ),
                            2.0f );
        pDrawList->AddCircleFilled( ImVec2( centerX + width * 0.15f, centerY - height * 0.12f ), width * 0.08f, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Highlight" ) ) );
        ImVec2 arrTriangle[3] = { ImVec2( centerX - width * 0.22f, centerY + height * 0.22f ), ImVec2( centerX, centerY - height * 0.05f ), ImVec2( centerX + width * 0.22f, centerY + height * 0.22f ) };
        pDrawList->AddConvexPolyFilled( arrTriangle, 3, EditorColorUtil::toImU32( SW_THEME_COLOR( "Asset", "Texture" ) ) );
        return true;
    }
} // namespace sw::editor
