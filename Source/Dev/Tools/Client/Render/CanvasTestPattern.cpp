/**
 * @file CanvasTestPattern.cpp
 * @brief 캔버스 개발 테스트 이미지입니다. 위젯(UI 단계)이 생기기 전에 Canvas 패스, 셰이더, 아틀라스를 네 백엔드에서 눈으로 확인하는 경로입니다(`-gv_canvasTestPattern=1`).
 * @details 개발 도구의 캔버스 겹치기(`CanvasOverlayRegistration`)로 붙는다 — 예전에는 엔진 `Graphics/Canvas` 에 있어 패킷 채우기가 스위치를 직접 읽었다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/VectorMath.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Client/DebugDraw/DebugDrawCanvasOverlay.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasOverlays.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/Text/FontSubsystem.h"

namespace sw
{
    /**
     * @brief `-gv_canvasTestPattern=1`: 주 출력에 캔버스 테스트 그림(둥근 · 테두리 · 반투명 겹침 · 가위 · 둥근 자르기 · 그림자 · 글자)을 그립니다.
     * @details 위젯(UI 단계)이 생기기 전에 Canvas 패스 · canvas.hlsl · 글리프 아틀라스를 네 백엔드에서 눈으로 보는 길이다(스크린샷에도 들어간다).
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_canvasTestPattern, false, "주 출력에 캔버스(화면 2D) 테스트 그림을 그린다 — 사각형 · 자르기 · 그림자 · 글자" );

    namespace
    {
        /** @brief 캔버스 테스트 그림입니다. 파일의 주 형식이라 Internal 을 따로 두지 않는다. */
        struct CanvasTestPattern
        {
            static constexpr float2  kPanelPosition{ 24.0f, 24.0f }; ///< 그림의 자리 · 크기 · 색(물리 픽셀)입니다. 골든 사진이 이 값으로 찍힌다
            static constexpr float2  kPanelSize{ 520.0f, 300.0f };
            static constexpr float4  kPanelCornerRadius{ 16.0f, 16.0f, 16.0f, 16.0f };
            static constexpr float4  kPanelColor{ 0.08f, 0.09f, 0.12f, 0.85f };
            static constexpr float4  kPanelBorderColor{ 0.95f, 0.75f, 0.2f, 1.0f };
            static constexpr float32 kPanelBorderWidth = 3.0f;
            static constexpr float4  kShadowColor{ 0.0f, 0.0f, 0.0f, 0.6f };
            static constexpr float32 kShadowBlur = 10.0f;
            static constexpr float2  kShadowOffset{ 6.0f, 8.0f };
            static constexpr float2  kRedPosition{ 48.0f, 48.0f };
            static constexpr float2  kRedSize{ 160.0f, 100.0f };
            static constexpr float4  kRedCornerRadius{ 12.0f, 12.0f, 12.0f, 12.0f };
            static constexpr float2  kBluePosition{ 160.0f, 80.0f }; ///< 빨강과 겹친다
            static constexpr float2  kBlueSize{ 120.0f, 100.0f };
            static constexpr float4  kBlueColor{ 0.0f, 0.3f, 1.0f, 0.5f };
            static constexpr float2  kGreenPosition{ 300.0f, 48.0f };
            static constexpr float2  kGreenSize{ 160.0f, 100.0f };
            static constexpr float2  kScissorSize{ 80.0f, 100.0f }; ///< 초록의 왼쪽 절반만 남긴다
            static constexpr float4  kGreenColor{ 0.1f, 0.9f, 0.2f, 1.0f };
            static constexpr float2  kWhitePosition{ 400.0f, 48.0f };
            static constexpr float2  kWhiteSize{ 100.0f, 100.0f };
            static constexpr float32 kWhiteClipRadius = 50.0f; ///< 정사각형의 절반 — 원으로 자른다
            static constexpr float32 kTitleFontSize   = 40.0f;
            static constexpr float2  kTitlePosition{ 48.0f, 230.0f };
            static constexpr float32 kOutlinedFontSize = 32.0f;
            static constexpr float4  kOutlinedColor{ 1.0f, 0.85f, 0.3f, 1.0f };
            static constexpr float2  kOutlinedPosition{ 48.0f, 290.0f };

            /** @brief 캔버스 겹치기: 켜져 있으면 테스트 그림을 칠한다. 내용 번호가 없어 늘 올린다. */
            static void paintOverlay( const CanvasOverlayContext& context, CanvasOverlayTarget& target )
            {
                if ( gv_canvasTestPattern == false )
                    return;
                target.markContentChanged();
                paint( target.getOrCreateDrawList(), context._targetSize, context._pFontSubsystem, context._glyphFrameIndex );
            }

            /**
             * @brief 둥근 사각형, 테두리, 반투명 겹침(프리멀티플라이), 가위 자르기, 둥근 자르기, 그림자, 글자를 칠합니다(물리 픽셀 = UI 단위). 텍스처 이미지는 쓰지 않아 에셋 없이 동작합니다.
             * @details 글꼴 시스템이 있으면 기본 가족과 문화권 대체 체인으로 글을 씁니다(한글은 시스템 글꼴).
             * @param targetSize 대상 픽셀 크기(가위를 그 안으로 자른다)
             */
            static void paint( CanvasDrawList& outCanvas, const float2& targetSize, FontSubsystem* pFontSubsystem, uint64 frameIndex )
            {
                outCanvas._targetSize = targetSize;
                CanvasPainter painter( outCanvas, 1.0f );

                // 그림자 위의 패널(둥근 모서리, 테두리).
                painter.drawShadow( kPanelPosition, kPanelSize, kPanelCornerRadius, kShadowColor, kShadowBlur, kShadowOffset );
                CanvasBrush panel{};
                panel._color        = kPanelColor;
                panel._borderColor  = kPanelBorderColor;
                panel._cornerRadius = kPanelCornerRadius;
                panel._borderWidth  = kPanelBorderWidth;
                painter.fillRect( kPanelPosition, kPanelSize, panel );

                // 빨간 둥근 사각형과 반투명 파랑 겹침(겹친 곳은 프리멀티플라이로 보라).
                CanvasBrush red{};
                red._color        = float4{ 1.0f, 0.0f, 0.0f, 1.0f };
                red._cornerRadius = kRedCornerRadius;
                painter.fillRect( kRedPosition, kRedSize, red );
                CanvasBrush blue{};
                blue._color = kBlueColor;
                painter.fillRect( kBluePosition, kBlueSize, blue );

                // 가위 자르기(오른쪽 절반이 잘린다)와 둥근 자르기(원 안만).
                painter.pushClip( kGreenPosition, kScissorSize, 0.0f );
                CanvasBrush green{};
                green._color = kGreenColor;
                painter.fillRect( kGreenPosition, kGreenSize, green );
                painter.popClip();
                painter.pushClip( kWhitePosition, kWhiteSize, kWhiteClipRadius );
                CanvasBrush white{};
                white._color = float4{ 1.0f, 1.0f, 1.0f, 1.0f };
                painter.fillRect( kWhitePosition, kWhiteSize, white );
                painter.popClip();

                if ( pFontSubsystem == nullptr || pFontSubsystem->isInitialized() == false )
                    return;
                CanvasPainter::GlyphStyle title{};
                title._fontSize = kTitleFontSize;
                title._color    = float4{ 1.0f, 1.0f, 1.0f, 1.0f };
                DebugDrawCanvasOverlay::drawTextLine( painter, *pFontSubsystem, "Canvas AaBb 0123", kTitlePosition, title, frameIndex );
                CanvasPainter::GlyphStyle outlined{};
                outlined._fontSize     = kOutlinedFontSize;
                outlined._color        = kOutlinedColor;
                outlined._outlineColor = float4{ 0.0f, 0.0f, 0.0f, 1.0f };
                outlined._outlineWidth = 2.0f;
                // 저장소 글꼴(라틴)에는 한글이 없으므로 문화권별 대체 글꼴 체인의 시스템 글꼴을 쓴다. 시스템 글꼴도 없으면 빈 네모(두부)로 나온다.
                DebugDrawCanvasOverlay::drawTextLine( painter, *pFontSubsystem, "UI 가나다 SDF", kOutlinedPosition, outlined, frameIndex );
            }
        };
    } // namespace

    // 주 출력 층 — 이 그림은 Canvas 패스 자체를 보는 확인 대상이라 사진 캡처 · 골든에 들어야 한다(개발 그림의 기본 층은 개발 겹치기다).
    SW_STATIC_REGISTRATION( CanvasOverlayRegistration, CanvasTestPattern, "CanvasTestPattern", 1, CanvasOverlayLayer::MainOutput, &CanvasTestPattern::paintOverlay );
} // namespace sw
