/**
 * @file UIWatches.cpp
 * @brief 자동화 시나리오의 UI 감시 값과 `UILayoutDump`(위젯 사각형을 파일에 쓴다) 단계를 정의합니다.
 *        감시 값: 활성 화면 · 포커스 위젯 · 메뉴 스택 깊이 · 입력 칸의 글과 조합 · 액션 글리프 · 입력 장치 글리프 종류 · 글 넘침 수 · 게임 시간 정지.
 * @details UI 단언은 `<Expect watch="UI.ActiveScreen" isAsset="guid:…"/>` · `<Expect watch="UI.FocusedWidget" is="이름"/>` 처럼 감시 값 단계 하나로 한다
 *          (언리얼 Automation Spec 의 `TestEqual( What, Actual, Expected )` 처럼 읽을 값과 연산을 인자로 받는다).
 *          단계 · 감시 값은 등록(`AutomationStepRegistry` · `AutomationWatchRegistry`)으로만 닿고 이름으로 부르는 곳이 없어 헤더를 두지 않는다.
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationStepParams.h"
#include "Dev/Engine/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Automation/IAutomationStepContext.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/GameTimeScaleSubsystem.h"
#include "Engine/Input/IInputDevice.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/UIFocusManager.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/TextInputWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    namespace
    {
        struct UIWatchesInternal
        {
            static constexpr utf8 kNone[] = "none";

            static string describeFocus( const UISubsystem& ui )
            {
                const UIFocusManager& focus   = ui.getInputRouter().getFocusManager();
                const WidgetTree*     pTree   = focus.getFocusedTree();
                const Widget*         pWidget = pTree != nullptr ? pTree->findWidgetByID( focus.getFocusedWidget() ) : nullptr;
                if ( pWidget == nullptr )
                    return kNone;
                return pWidget->getName().empty() ? string( "(unnamed)" ) : string( pWidget->getName().c_str() );
            }

            static string describeActiveScreen( const UISubsystem& ui )
            {
                const UIScreen* pScreen = ui.getActiveScreen();
                if ( pScreen == nullptr || pScreen->getDocumentPath().empty() )
                    return kNone;
                return pScreen->getDocumentPath();
            }

            /** @brief 감시 값 `UI.ActiveScreen` 입니다. 활성 화면(입력과 포커스를 받는 맨 위 화면)의 문서 경로이고, 코드 화면이거나 없으면 `none` 입니다. 문서는 `isAsset` 으로 견준다. */
            [[nodiscard]] static bool tryGetActiveScreen( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                (void)query;
                const UISubsystem* pUISystem = engine::findSubsystem<UISubsystem>();
                if ( pUISystem == nullptr || pUISystem->isInitialized() == false )
                {
                    outValue.setText( "no UI system" );
                    return false;
                }
                outValue.setText( describeActiveScreen( *pUISystem ) );
                return true;
            }

            /** @brief 초기화된 UI 시스템입니다. 없으면 @p outValue 에 까닭을 적고 nullptr 입니다. */
            static const UISubsystem* findReadyUI( AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = engine::findSubsystem<UISubsystem>();
                if ( pUISystem == nullptr || pUISystem->isInitialized() == false )
                {
                    outValue.setText( "no UI system" );
                    return nullptr;
                }
                return pUISystem;
            }

            /** @brief 포커스 위젯입니다(없으면 nullptr). */
            static const Widget* findFocusedWidget( const UISubsystem& ui )
            {
                const UIFocusManager& focus = ui.getInputRouter().getFocusManager();
                const WidgetTree*     pTree = focus.getFocusedTree();
                return pTree != nullptr ? pTree->findWidgetByID( focus.getFocusedWidget() ) : nullptr;
            }

            /** @brief 감시 값 `UI.FocusedWidget` 입니다. 포커스 위젯 이름(조각 안이면 `조각.이름`)이고 없으면 `none` 입니다. */
            [[nodiscard]] static bool tryGetFocusedWidget( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                (void)query;
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                outValue.setText( describeFocus( *pUISystem ) );
                return true;
            }

            /** @brief 감시 값 `UI.MenuStackDepth` 입니다. 포커스를 받는 열린 화면 수(`UISubsystem::getMenuStackDepth` — HUD · Overlay · 닫는 중 제외)입니다. */
            [[nodiscard]] static bool tryGetMenuStackDepth( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                (void)query;
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pUISystem->getMenuStackDepth() ) );
                return true;
            }

            /** @brief 포커스 위젯이 입력 칸이면 그것입니다. 아니면 @p outValue 에 까닭을 적고 nullptr 입니다. */
            static const TextInputWidget* findFocusedTextInput( AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return nullptr;
                const TextInputWidget* pInput = castTo<TextInputWidget>( findFocusedWidget( *pUISystem ) );
                if ( pInput == nullptr )
                    outValue.setText( "the focused widget is not a text input" );
                return pInput;
            }

            /** @brief 감시 값 `UI.FocusedText` 입니다. 포커스를 가진 입력 칸의 확정 글입니다. */
            [[nodiscard]] static bool tryGetFocusedText( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                (void)query;
                const TextInputWidget* pInput = findFocusedTextInput( outValue );
                if ( pInput == nullptr )
                    return false;
                outValue.setText( pInput->getText() );
                return true;
            }

            /** @brief 감시 값 `UI.FocusedComposition` 입니다. 포커스를 가진 입력 칸의 IME 조합 글(확정 전)이고, 조합이 없으면 빈 글입니다. */
            [[nodiscard]] static bool tryGetFocusedComposition( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                (void)query;
                const TextInputWidget* pInput = findFocusedTextInput( outValue );
                if ( pInput == nullptr )
                    return false;
                outValue.setText( pInput->getComposition() );
                return true;
            }

            /** @brief 감시 값 `UI.ActionGlyph`(key = 액션 이름)입니다. 지금 입력 장치로 그 액션을 그리는 글리프 글입니다(리치 텍스트 `[action=…]` 이 보이는 것과 같다). */
            [[nodiscard]] static bool tryGetActionGlyph( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                outValue.setText( pUISystem->getActionGlyphs().findGlyph( query._key ) );
                return true;
            }

            /** @brief 감시 값 `Input.GlyphStyle` 입니다. 버튼 표시의 장치 종류(0 키보드 · 마우스, 1 Xbox, 2 PlayStation, 3 Switch — `InputGlyphStyle`)이며 마지막으로 쓴 장치를 따릅니다. */
            [[nodiscard]] static bool tryGetGlyphStyle( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                (void)query;
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                outValue.setEnum( pUISystem->getActionGlyphs().getStyle() );
                return true;
            }

            /** @brief 글이 칸을 넘었다고 보는 여유(UI 단위)입니다 — 반올림 차이를 넘침으로 세지 않는다. */
            static constexpr float32 kOverflowSlack = 1.0f;

            /** @brief @p widget 아래(자기 포함)에서 보이는 글 위젯 가운데 원하는 크기가 배치 크기보다 큰 것을 셉니다. 접히거나 숨긴 가지는 건너뜁니다. */
            static uint32 countTextOverflow( const Widget& widget )
            {
                if ( widget.isVisible() == false )
                    return 0;
                uint32            count = 0;
                const TextWidget* pText = castTo<TextWidget>( &widget );
                if ( pText != nullptr )
                {
                    const float2& desired = pText->getDesiredSize();
                    const float2& size    = pText->getGeometry()._size;
                    count += ( desired._x > size._x + kOverflowSlack || desired._y > size._y + kOverflowSlack ) ? 1u : 0u;
                }
                for ( const unique_ptr<Widget>& child : widget.getChildren() )
                {
                    count += countTextOverflow( *child );
                }
                return count;
            }

            /**
             * @brief 감시 값 `UI.TextOverflowCount` 입니다. 게임 화면(개발 겹치기 · 닫는 중 · 레이어로 숨긴 화면 제외)에서 글이 제 칸을 넘은 글 위젯 수입니다.
             * @details 안전 영역 · 글자 배율 · 의사 현지화(`qps-ploc` — 글이 30~40 % 길어진다)를 걸고 0 을 단언한다. 언리얼 위젯 리플렉터의 잘림 표시 · 유니티 UI Toolkit 의 넘침 검사 자리다.
             */
            [[nodiscard]] static bool tryGetTextOverflowCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                (void)query;
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                uint32 count = 0;
                for ( const unique_ptr<UIScreen>& screen : pUISystem->getScreens() )
                {
                    const bool bSkipped = screen->isDevOverlay() || screen->isClosing() || screen->isHiddenByLayer() || screen->getTree().getRoot() == nullptr;
                    if ( bSkipped == false )
                        count += countTextOverflow( *screen->getTree().getRoot() );
                }
                outValue.setNumber( static_cast<float64>( count ) );
                return true;
            }

            /** @brief 감시 값 `Time.Paused` 입니다. 게임 시간 정지 요청(일시정지 메뉴 · 로딩 화면 — `GameTimeScaleSubsystem::addPauseRequest`)이 하나라도 걸려 있으면 1 입니다. */
            [[nodiscard]] static bool tryGetTimePaused( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                (void)query;
                outValue.setNumber( engine::getSubsystem<GameTimeScaleSubsystem>().isPaused() ? 1.0 : 0.0 );
                return true;
            }

            /** @brief 상대 경로면 시나리오 산출물 폴더(`Saved/Automation/<이름>/`) 아래에 둡니다. 스크린샷과 같은 위치입니다. */
            static bool runLayoutDump( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const string       file = step.readValidatedProperties<AutomationFileStepParams>()._file;
                const AbsolutePath path = runner.resolveOutputPath( file );
                if ( FileUtil::writeFile( path, engine::getSubsystem<UISubsystem>().makeLayoutDump() ).has_value() == false )
                {
                    fixed_string<constant::buffer::kMax512> message;
                    message.assignFormatTruncated( "could not write %#", path.str() );
                    runner.recordFailure( step, message );
                }
                return true;
            }

            /**
             * @brief 로딩 화면이 떠 있으면 게임 입력이 막혀 있고 그림이 덮여 있습니다. `ScenePlaying` 시나리오는 로딩 화면이 사라질 때까지 시작하지 않고, 화면 캡처도 미뤄집니다.
             * @details 화면 UI 를 막은 동안(멈춘 에디터, `isOnScreenSuppressed`)은 로딩 화면이 그려지지도 입력을 막지도 않는다 — 그동안 닫을 게임 update 가 돌지 않아 남아 있을 뿐이다.
             */
            static AutomationReadiness getLoadingScreenReadiness()
            {
                const UISubsystem* pUISystem = engine::findSubsystem<UISubsystem>();
                if ( pUISystem == nullptr || pUISystem->isInitialized() == false )
                    return AutomationReadiness::notApplicable();
                const bool bCovering = pUISystem->isOnScreenSuppressed() == false && pUISystem->isLoadingScreenShown();
                return bCovering ? AutomationReadiness::waiting( 0, "the loading screen is shown" ) : AutomationReadiness::ready();
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( uiActiveScreen, "UI.ActiveScreen", "Document path of the active UI screen (the top screen taking input and focus); none for a code screen or no screen",
                               &UIWatchesInternal::tryGetActiveScreen, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( uiFocusedWidget, "UI.FocusedWidget", "Name of the focused UI widget; none without focus", &UIWatchesInternal::tryGetFocusedWidget, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( uiMenuStackDepth, "UI.MenuStackDepth", "Open screens taking focus (HUD, overlays and closing screens are not counted)", &UIWatchesInternal::tryGetMenuStackDepth,
                               false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( uiFocusedText, "UI.FocusedText", "Committed text of the focused text input", &UIWatchesInternal::tryGetFocusedText, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( uiFocusedComposition, "UI.FocusedComposition", "IME composition (not yet committed) of the focused text input; empty without one",
                               &UIWatchesInternal::tryGetFocusedComposition, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( uiActionGlyph, "UI.ActionGlyph", "Glyph text of the action named by key for the device in use (the [action=] rich text)", &UIWatchesInternal::tryGetActionGlyph,
                               false, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( inputGlyphStyle, "Input.GlyphStyle", "InputGlyphStyle name of the button glyphs (follows the last used device)",
                               &UIWatchesInternal::tryGetGlyphStyle, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( uiTextOverflowCount, "UI.TextOverflowCount", "Text widgets on game screens whose desired size is larger than their arranged size",
                               &UIWatchesInternal::tryGetTextOverflowCount, false, false, Render );
    SW_AUTOMATION_QUERY_WATCH( timePaused, "Time.Paused", "1 while a game time pause request is held (pause menu, loading screen)", &UIWatchesInternal::tryGetTimePaused, false, false, Simulation );
    SW_AUTOMATION_BLOCKER( uiLoadingScreen, "UILoadingScreen", &UIWatchesInternal::getLoadingScreenReadiness, Start );
    SW_AUTOMATION_STEP( uiLayoutDump, "UILayoutDump", &UIWatchesInternal::runLayoutDump, &AutomationStep::validateProperties<AutomationFileStepParams>, AutomationStepDesc{}, Render );
} // namespace sw
