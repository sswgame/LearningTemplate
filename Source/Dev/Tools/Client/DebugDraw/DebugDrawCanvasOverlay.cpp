#include "pch.h"

#include "Dev/Tools/Client/DebugDraw/DebugDrawCanvasOverlay.h"

#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Client/DebugDraw/DebugDrawOcclusion.h"
#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasOverlays.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/Rendering/Graphics/View/SceneViewQuery.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/Text/IFontRasterizer.h"

namespace sw
{
    /**
     * @brief `-gv_debugDrawGameView=1`: 디버그 드로우 큐(선 · 구 · 상자 · 화살표 · 글자)를 게임 화면(App 창 · 에디터 게임 뷰) 위에 겹쳐 그립니다. 스크린샷 · 골든에는 들지 않습니다(개발 겹치기 층).
     * @details 에디터 게임 뷰 툴바의 단추가 켜고 끈다. 권위 고스트(`-gv_serverPoseOverlayPort`)처럼 큐에 그리는 디버그 도구를 게임 화면에서 본다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_debugDrawGameView, false, "디버그 드로우 큐를 게임 화면 위에 겹쳐 그린다 — 선 · 구 · 글자(캔버스)" );

    namespace
    {
        struct DebugDrawCanvasOverlayInternal
        {
            /** @brief 이보다 짧은(픽셀) 선분은 칠하지 않습니다. */
            static constexpr float32 kMinLengthPixels = 0.01f;
            /** @brief 글자 그림자 색입니다(밝은 배경에서도 읽히게 — 에디터 씬 뷰와 같은 값). */
            static constexpr float4 kTextShadow{ 0.0f, 0.0f, 0.0f, 0.78f };
            /** @brief 화면 고정 메시지의 왼쪽 여백(픽셀)입니다. */
            static constexpr float32 kScreenMessageLeft = 16.0f;
            /** @brief 첫 메시지의 높이(화면 높이의 비율)입니다. 모서리에는 디버그 HUD 패널이 선다. */
            static constexpr float32 kScreenMessageTopRatio = 0.25f;

            /** @brief 그림자를 깐 글 한 줄을 칠합니다. */
            static void paintShadowedText( CanvasPainter& painter, FontSubsystem& fontService, string_view text, const float2& origin, const float4& color, uint64 frameIndex )
            {
                CanvasPainter::GlyphStyle style{};
                style._fontSize = DebugDrawCanvasOverlay::kTextFontSize;
                style._color    = kTextShadow;
                DebugDrawCanvasOverlay::drawTextLine( painter, fontService, text, float2{ origin._x + 1.0f, origin._y + 1.0f }, style, frameIndex );
                style._color = color;
                DebugDrawCanvasOverlay::drawTextLine( painter, fontService, text, origin, style, frameIndex );
            }

            /** @brief 화면 선분 하나를 두께 있는 사각형으로 칠합니다 — 선 방향을 X 축으로 둔 변환 아래의 사각형이다. */
            static void fillSegment( CanvasPainter& painter, const float2& from, const float2& to, const float4& color )
            {
                const float2  delta  = to - from;
                const float32 length = MathUtil::sqrt( delta._x * delta._x + delta._y * delta._y );
                if ( length < kMinLengthPixels )
                    return;
                const float2    axisX = delta * ( 1.0f / length );
                CanvasTransform transform;
                transform._axisX       = axisX;
                transform._axisY       = float2{ -axisX._y, axisX._x };
                transform._translation = from;
                CanvasBrush brush{};
                brush._color = color;
                painter.pushTransform( transform );
                painter.fillRect( float2{ 0.0f, -DebugDrawCanvasOverlay::kLineWidthPixels * 0.5f }, float2{ length, DebugDrawCanvasOverlay::kLineWidthPixels }, brush );
                painter.popTransform();
            }

            /**
             * @brief 캔버스 겹치기: 화면 고정 메시지는 있으면 늘, 큐의 도형은 켜져 있고 주 시점이 카메라에서 왔을 때 칠한다. 칠한 것이 있으면 내용 번호 없이 올린다(도형은 프레임마다 바뀐다).
             */
            static void paintOverlay( const CanvasOverlayContext& context, CanvasOverlayTarget& target )
            {
                const DebugDrawQueueSubsystem& queue        = engine::EngineScopeUtil::getSubsystem<DebugDrawQueueSubsystem>();
                const bool                     bFontReady   = context._pFontSubsystem != nullptr && context._pFontSubsystem->isInitialized();
                uint32                         paintedCount = 0;
                if ( bFontReady && queue.getVisibleScreenMessages().empty() == false )
                    paintedCount += DebugDrawCanvasOverlay::paintScreenMessages( queue, context._targetSize, *context._pFontSubsystem, context._glyphFrameIndex, target.getOrCreateDrawList() );
                if ( gv_debugDrawGameView && context._pViewProj != nullptr )
                    paintedCount += DebugDrawCanvasOverlay::paint( queue, DebugDrawOcclusion( queue, DebugDrawOcclusion::findMainViewSnapshot() ), *context._pViewProj, context._targetSize, context._pFontSubsystem, context._glyphFrameIndex, target.getOrCreateDrawList() );
                if ( paintedCount > 0 )
                    target.markContentChanged();
            }
        };
    } // namespace

    // 개발 겹치기 층(디버그 HUD 위) — 사진 캡처 뒤에 화면에만 합친다. 개발 그림이 게임 출력 사진에 섞이지 않는다.
    SW_STATIC_REGISTRATION( CanvasOverlayRegistration, DebugDrawGameView, "DebugDraw", 0, CanvasOverlayLayer::DevOverlay, &DebugDrawCanvasOverlayInternal::paintOverlay );

    bool DebugDrawCanvasOverlay::isGameViewOverlayEnabled()
    {
        return gv_debugDrawGameView;
    }

    void DebugDrawCanvasOverlay::setGameViewOverlayEnabled( bool bEnabled )
    {
        gv_debugDrawGameView = bEnabled;
    }

    uint32 DebugDrawCanvasOverlay::paint( const DebugDrawQueueSubsystem& queue, const DebugDrawOcclusion& occlusion, const float4x4& viewProj, const float2& targetSize, FontSubsystem* pFontSubsystem, uint64 frameIndex,
                                          CanvasDrawList& outCanvas )
    {
        // 펼친 선분은 이 부름의 지역 값이다 — 개발 겹치기 한 장이라 프레임마다 잡아도 되고, 정적 재사용 버퍼(감춘 싱글턴)를 두지 않는다.
        vector<DebugLine> listLine;
        occlusion.appendVisibleSegments( ViewDimension::Scene3D, listLine ); // 게임 카메라는 3D 로 본다 — 구는 대원 셋
        CanvasPainter painter( outCanvas, 1.0f );
        uint32        paintedCount = 0;
        for ( const DebugLine& line : listLine )
        {
            float2 screenFrom;
            float2 screenTo;
            if ( SceneViewQuery::projectSegment( viewProj, line._from, line._to, float2{ 0.0f, 0.0f }, targetSize, screenFrom, screenTo ) == false )
                continue;
            DebugDrawCanvasOverlayInternal::fillSegment( painter, screenFrom, screenTo, line._color );
            ++paintedCount;
        }
        if ( pFontSubsystem == nullptr || pFontSubsystem->isInitialized() == false )
            return paintedCount;
        for ( const DebugDrawQueueSubsystem::Text& text : queue.getVisibleTexts() )
        {
            if ( occlusion.isOccluded( text._category, text._position ) )
                continue;
            float2 screen;
            if ( SceneViewQuery::projectWorldToScreen( viewProj, text._position, float2{ 0.0f, 0.0f }, targetSize, screen ) == false )
                continue;
            DebugDrawCanvasOverlayInternal::paintShadowedText( painter, *pFontSubsystem, text._text, screen, text._color, frameIndex );
            ++paintedCount;
        }
        return paintedCount;
    }

    uint32 DebugDrawCanvasOverlay::paintScreenMessages( const DebugDrawQueueSubsystem& queue, const float2& targetSize, FontSubsystem& fontService, uint64 frameIndex, CanvasDrawList& outCanvas )
    {
        CanvasPainter painter( outCanvas, 1.0f );
        float2        origin{ DebugDrawCanvasOverlayInternal::kScreenMessageLeft, targetSize._y * DebugDrawCanvasOverlayInternal::kScreenMessageTopRatio };
        for ( const DebugDrawQueueSubsystem::ScreenMessage& message : queue.getVisibleScreenMessages() )
        {
            DebugDrawCanvasOverlayInternal::paintShadowedText( painter, fontService, message._text, origin, message._color, frameIndex );
            origin._y += kScreenMessageLineHeight;
        }
        return static_cast<uint32>( queue.getVisibleScreenMessages().size() );
    }

    void DebugDrawCanvasOverlay::drawTextLine( CanvasPainter& painter, FontSubsystem& fontService, string_view text, const float2& origin, const CanvasPainter::GlyphStyle& style, uint64 frameIndex )
    {
        const FontFallbackChain   chain      = fontService.getOrCreateFallbackChain( FontDesc{} );
        CanvasPainter::GlyphStyle glyphStyle = style;
        float32                   penX       = origin._x;
        size_t                    offset     = 0;
        unordered_set<uint32>     uniqueReportedMissing; // 서비스가 코드 포인트마다 한 번만 알린다 — 이 줄 안의 되풀이만 거른다
        while ( offset < text.size() )
        {
            const uint32     codepoint  = StringUtil::decodeUTF8( text, offset );
            uint32           glyphIndex = 0;
            const FontFaceID face       = fontService.findFaceForCodepoint( chain, codepoint, glyphIndex, uniqueReportedMissing );
            if ( face == kInvalidFontFaceID )
                continue;
            glyphStyle._bFauxBold   = chain.getFauxBold( face );
            glyphStyle._bFauxItalic = chain.getFauxItalic( face );
            (void)painter.drawGlyph( float2{ penX, origin._y }, face, glyphIndex, glyphStyle, fontService.getGlyphCache(), frameIndex );
            GlyphMetrics metrics{};
            if ( fontService.getRasterizer().tryGetGlyphMetrics( face, glyphIndex, metrics ) )
                penX += metrics._advance * style._fontSize;
        }
    }
} // namespace sw
