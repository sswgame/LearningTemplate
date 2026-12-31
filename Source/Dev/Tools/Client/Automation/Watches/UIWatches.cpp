/**
 * @file UIWatches.cpp
 * @brief 자동화 시나리오의 UI 감시 값과 `UILayoutDump`(위젯 사각형을 파일에 쓴다) 단계를 정의합니다.
 *        감시 값: 활성 화면 · 포커스 위젯 · 메뉴 스택 깊이 · 목록 항목 수 · 입력 칸의 글과 조합 · 액션 글리프 · 입력 장치 글리프 종류 · 글 넘침 수 · 글 위젯 수 ·게임 시간 정지,
 *        화면 마커 · 미룬 글리프 · 뷰포트(안전 영역 · 크기 · 터치 칸) · 자막 · HUD 숨김.
 * @details UI 단언은 `<Expect watch="UI.ActiveScreen" isAsset="guid:…"/>` · `<Expect watch="UI.FocusedWidget" is="이름"/>` 처럼 감시 값 단계 하나로 한다
 *          (언리얼 Automation Spec 의 `TestEqual( What, Actual, Expected )` 처럼 읽을 값과 연산을 인자로 받는다).
 *          단계 · 감시 값은 등록(`AutomationStepRegistry` · `AutomationWatchRegistry`)으로만 닿고 이름으로 부르는 곳이 없어 헤더를 두지 않는다.
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Automation/Interface/AutomationScenario.h"
#include "Dev/Tools/Automation/Interface/AutomationStepParams.h"
#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Automation/Interface/IAutomationStepContext.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Accessibility/UIAccessibilityActions.h"
#include "Engine/UI/Accessibility/UIAccessibilitySnapshot.h"
#include "Engine/UI/Accessibility/UIAccessibilitySubsystem.h"
#include "Engine/UI/Input/UIClipboardSubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/UI/Overlay/UINotificationSubsystem.h"
#include "Engine/UI/Overlay/UISubtitleSubsystem.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/Style/WidgetStyle.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/BorderPanel.h"
#include "Engine/UI/Widget/ListViewWidget.h"
#include "Engine/UI/Widget/TextInputWidget.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/UIFocusManager.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/World/WidgetComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kUIWatchField{};
        template <>
        constexpr PrivateField<&TextInputWidget::_composition> kUIWatchField<struct Composition>{};
        template <>
        constexpr PrivateField<&UISubsystem::_actionGlyphs> kUIWatchField<struct ActionGlyphs>{};
        template <>
        constexpr PrivateField<&UINotificationSubsystem::_screen> kUIWatchField<struct NotificationScreen>{};
        template <>
        constexpr PrivateField<&UISubtitleSubsystem::_screen> kUIWatchField<struct SubtitleScreen>{};
        template <>
        constexpr PrivateField<&UISubtitleSubsystem::_listSlotName> kUIWatchField<struct SubtitleWidgetNames>{};
        template <>
        constexpr PrivateField<&FontSubsystem::_catalog> kUIWatchField<struct FontCatalog>{};

        struct UIWatchesInternal
        {
            static constexpr utf8 kNone[] = "none";

            /** @brief 포커스 위젯입니다(없으면 nullptr). */
            static const Widget* findFocusedWidget( const UISubsystem& ui )
            {
                const UIFocusManager& focus = ui.getInputRouter().getFocusManager();
                const WidgetTree*     pTree = focus.findFocusedTree();
                return pTree != nullptr ? pTree->findWidgetByID( focus.getFocusedWidget() ) : nullptr;
            }

            /** @brief 글 보기를 돌려줍니다(대기 프레임마다 읽혀 string 을 짓지 않는다). 위젯 · 화면이 소유하고 바로 `setText` 가 복사한다. */
            static string_view describeFocus( const UISubsystem& ui )
            {
                const Widget* const pWidget = findFocusedWidget( ui );
                if ( pWidget == nullptr )
                    return kNone;
                return pWidget->getName().empty() ? string_view( "(unnamed)" ) : string_view( pWidget->getName().c_str() );
            }

            static string_view describeActiveScreen( const UISubsystem& ui )
            {
                const UIScreen* pScreen = ui.getScreenStack().getActiveScreen();
                if ( pScreen == nullptr || pScreen->getDocumentPath().empty() )
                    return kNone;
                return pScreen->getDocumentPath();
            }

            /** @brief 초기화된 UI 시스템입니다(없거나 초기화 전이면 nullptr). 이 파일의 UI 감시 값이 모두 이것으로 고른다. */
            static const UISubsystem* findReadyUI()
            {
                const UISubsystem* pUISystem = engine::EngineScopeUtil::findSubsystem<UISubsystem>();
                return pUISystem != nullptr && pUISystem->isInitialized() ? pUISystem : nullptr;
            }

            /** @brief `findReadyUI` 에 더해, 없으면 @p outValue 에 까닭을 적습니다. */
            static const UISubsystem* findReadyUI( AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI();
                if ( pUISystem == nullptr )
                    outValue.setText( "no UI system" );
                return pUISystem;
            }

            /** @brief 감시 값 `UI.ActiveScreen` 입니다. 활성 화면(입력과 포커스를 받는 맨 위 화면)의 문서 경로이고, 코드 화면이거나 없으면 `none` 입니다. 문서는 `isAsset` 으로 견준다. */
            [[nodiscard]] static bool tryGetActiveScreen( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                outValue.setText( describeActiveScreen( *pUISystem ) );
                return true;
            }

            /** @brief 감시 값 `UI.FocusedWidget` 입니다. 포커스 위젯 이름(조각 안이면 `조각.이름`)이고 없으면 `none` 입니다. */
            [[nodiscard]] static bool tryGetFocusedWidget( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                outValue.setText( describeFocus( *pUISystem ) );
                return true;
            }

            /**
             * @brief 감시 값 `UI.MenuStackDepth` 입니다. 닫는 중이 아니고 포커스를 받을 수 있는 화면(`UIScreen::canTakeFocus`, HUD · Overlay 제외) 수입니다.
             * @details HUD · 알림 · 로딩 뒤 검은 페이드(Overlay)와 닫기 애니메이션 중인 화면을 세면 값이 게임 · 프레임 타이밍에 달린다(일시정지 → 옵션이 2 가 아니라 3 이었다).
             */
            [[nodiscard]] static bool tryGetMenuStackDepth( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                uint32 depth = 0;
                for ( const unique_ptr<UIScreen>& screen : pUISystem->getScreenStack().getScreens() )
                {
                    depth += screen->isClosing() == false && screen->canTakeFocus() ? 1u : 0u;
                }
                outValue.setNumber( depth );
                return true;
            }

            /** @brief 포커스 위젯이 입력 칸이면 그것입니다. 아니면 @p outValue 에 까닭을 적고 nullptr 입니다. */
            static const TextInputWidget* findFocusedTextInput( AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return nullptr;
                const TextInputWidget* pInput = TypeCastUtil::castTo<TextInputWidget>( findFocusedWidget( *pUISystem ) );
                if ( pInput == nullptr )
                    outValue.setText( "the focused widget is not a text input" );
                return pInput;
            }

            /** @brief 감시 값 `UI.FocusedText` 입니다. 포커스를 가진 입력 칸의 확정 글입니다. */
            [[nodiscard]] static bool tryGetFocusedText( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const TextInputWidget* pInput = findFocusedTextInput( outValue );
                if ( pInput == nullptr )
                    return false;
                outValue.setText( pInput->getText() );
                return true;
            }

            /** @brief 감시 값 `UI.FocusedComposition` 입니다. 포커스를 가진 입력 칸의 IME 조합 글(확정 전)이고, 조합이 없으면 빈 글입니다. */
            [[nodiscard]] static bool tryGetFocusedComposition( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const TextInputWidget* pInput = findFocusedTextInput( outValue );
                if ( pInput == nullptr )
                    return false;
                outValue.setText( kUIWatchField<Composition>.read( *pInput ) );
                return true;
            }

            /** @brief 감시 값 `UI.ActionGlyph`(key = 액션 이름)입니다. 지금 입력 장치로 그 액션을 그리는 글리프 글입니다(리치 텍스트 `[action=…]` 이 보이는 것과 같다). */
            [[nodiscard]] static bool tryGetActionGlyph( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                outValue.setText( kUIWatchField<ActionGlyphs>.read( *pUISystem ).findGlyph( query._key ) );
                return true;
            }

            /** @brief @p widget 아래(자기 포함)에 원문(키 · 현지화 메시지)에 @p key 가 든 글 위젯이 있으면 true 입니다. */
            static bool hasTextContaining( const Widget& widget, string_view key )
            {
                const TextWidget* pText = TypeCastUtil::castTo<TextWidget>( &widget );
                if ( pText != nullptr && StringUtil::contains( pText->getText(), key ) )
                    return true;
                for ( const unique_ptr<Widget>& child : widget.getChildren() )
                {
                    if ( hasTextContaining( *child, key ) )
                        return true;
                }
                return false;
            }

            /** @brief 감시 값 `UI.NotificationShown`(key = 현지화 키)입니다. 알림 화면에 그 키의 알림이 떠 있으면 1 입니다(기다리는 알림은 아직 위젯이 없어 0). */
            [[nodiscard]] static bool tryGetNotificationShown( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                const UINotificationSubsystem* pNotifications = engine::EngineScopeUtil::findSubsystem<UINotificationSubsystem>();
                if ( pNotifications == nullptr )
                {
                    outValue.setText( "no notification service" );
                    return false;
                }
                UIScreen*     pScreen = pUISystem->getScreenStack().findOpenScreen( kUIWatchField<NotificationScreen>.read( *pNotifications ).getHandle() );
                const Widget* pRoot   = pScreen != nullptr ? pScreen->getTree().getRoot() : nullptr;
                outValue.setNumber( pRoot != nullptr && hasTextContaining( *pRoot, query._key ) );
                return true;
            }

            /** @brief 감시 값 `Input.GlyphStyle` 입니다. 버튼 표시의 장치 종류(0 키보드 · 마우스, 1 Xbox, 2 PlayStation, 3 Switch — `InputGlyphStyle`)이며 마지막으로 쓴 장치를 따릅니다. */
            [[nodiscard]] static bool tryGetGlyphStyle( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                outValue.setEnum( kUIWatchField<ActionGlyphs>.read( *pUISystem ).getStyle() );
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
                const TextWidget* pText = TypeCastUtil::castTo<TextWidget>( &widget );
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

            /** @brief @p widget 아래(자기 포함)의 글 위젯을 셉니다. 스크롤 밖 · 숨긴 것도 셉니다. */
            static uint32 countTextWidgets( const Widget& widget )
            {
                uint32 count = TypeCastUtil::castTo<TextWidget>( &widget ) != nullptr ? 1u : 0u;
                for ( const unique_ptr<Widget>& child : widget.getChildren() )
                {
                    count += countTextWidgets( *child );
                }
                return count;
            }

            /**
             * @brief 게임 화면(개발 겹치기 · 닫는 중 · 레이어로 숨긴 화면 제외)마다 뿌리 위젯을 @p kCount 로 세어 더하는 감시 값입니다.
             * @details `UI.TextOverflowCount` 는 안전 영역 · 글자 배율 · 의사 현지화(`qps-ploc` — 글이 30~40 % 길어진다)를 걸고 0 을 단언한다. 언리얼 위젯 리플렉터의 잘림 표시 · 유니티 UI Toolkit 의 넘침 검사 자리다.
             *          `UI.TextWidgetCount` 는 위젯 부하가 요청한 수만큼 섰는지 본다.
             */
            template <uint32 ( *kCount )( const Widget& )>
            [[nodiscard]] static bool tryGetGameScreenCount( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                uint32 count = 0;
                for ( const unique_ptr<UIScreen>& screen : pUISystem->getScreenStack().getScreens() )
                {
                    const bool bSkipped = screen->isClosing() || screen->isHiddenByLayer() || screen->getTree().getRoot() == nullptr;
                    if ( bSkipped == false )
                        count += kCount( *screen->getTree().getRoot() );
                }
                outValue.setNumber( count );
                return true;
            }

            /** @brief 감시 값 `Time.Paused` 입니다. 게임 시간 정지 요청(일시정지 메뉴 · 로딩 화면 — `GameTimeScaleSubsystem::addPauseRequest`)이 하나라도 걸려 있으면 1 입니다. */
            [[nodiscard]] static bool tryGetTimePaused( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                outValue.setNumber( engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().isPaused() );
                return true;
            }

            /**
             * @brief 위젯과 자손을 문서 순서로 한 줄씩 씁니다. 한 줄은 `<깊이 × 공백 둘><이름> <x> <y> <w> <h>` 이고 소수 둘째 자리까지, 렌더 변환 전의 레이아웃 사각형입니다.
             * @details 이름이 없는 위젯은 리플렉션 타입 이름을 쓴다. Collapsed 위젯은 `<이름> collapsed` 한 줄이고 자식은 쓰지 않는다. @p physicalScale 이 UI 배율이면 물리 픽셀 사각형이다.
             */
            static void appendLayoutDump( const Widget& widget, uint32 depth, float32 physicalScale, StringBuilder<constant::buffer::kMax4096>& inoutText )
            {
                for ( uint32 level = 0; level < depth; ++level )
                {
                    inoutText.append( "  " );
                }
                const TypeInfo* pType = widget.getTypeInfo();
                inoutText.append( widget.getName().empty() == false ? string_view( widget.getName().c_str() ) : ( pType != nullptr ? string_view( pType->_name.c_str() ) : string_view( "Widget" ) ) );
                if ( widget.getVisibility() == WidgetVisibility::Collapsed )
                {
                    inoutText.append( " collapsed\n" );
                    return;
                }
                const WidgetGeometry& geometry = widget.getGeometry();
                inoutText.appendFormat( " %.2f %.2f %.2f %.2f\n", geometry._position._x * physicalScale, geometry._position._y * physicalScale, geometry._size._x * physicalScale,
                                        geometry._size._y * physicalScale );
                for ( const unique_ptr<Widget>& child : widget.getChildren() )
                {
                    appendLayoutDump( *child, depth + 1, physicalScale, inoutText );
                }
            }

            /**
             * @brief 스택의 화면마다 레이아웃 덤프(물리 픽셀)를 그리기 순서로 이어 씁니다. 화면마다 첫 줄은 `## <문서 경로 또는 (code)>` 입니다.
             * @details 위젯 이름으로 스크린샷 안의 사각형을 찾는 데 쓴다.
             */
            static string makeLayoutDump( const UISubsystem& ui )
            {
                StringBuilder<constant::buffer::kMax4096> text;
                for ( const unique_ptr<UIScreen>& screen : ui.getScreenStack().getScreens() )
                {
                    text.appendFormat( "## %#\n", screen->getDocumentPath().empty() ? string_view( "(code)" ) : string_view( screen->getDocumentPath() ) );
                    if ( screen->getTree().getRoot() != nullptr )
                        appendLayoutDump( *screen->getTree().getRoot(), 0, ui.getViewport()._uiScale, text );
                }
                return text.toString();
            }

            /** @brief 상대 경로면 시나리오 산출물 폴더(`Automation/<이름>/`) 아래에 둡니다. 스크린샷과 같은 위치입니다. */
            static bool runLayoutDump( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const string       file = step.readValidatedProperties<AutomationFileStepParams>()._file;
                const AbsolutePath path = runner.resolveOutputPath( file );
                if ( FileUtil::writeFile( path, makeLayoutDump( engine::EngineScopeUtil::getSubsystem<UISubsystem>() ) ).has_value() == false )
                    runner.recordFailureFormat( step, "could not write %#", path.str() );
                return true;
            }

            /**
             * @brief 로딩 화면이 떠 있으면 게임 입력이 막혀 있고 그림이 덮여 있습니다. `ScenePlaying` 시나리오는 로딩 화면이 사라질 때까지 시작하지 않고, 화면 캡처도 미뤄집니다.
             * @details 화면 UI 를 막은 동안(멈춘 에디터, `isOnScreenSuppressed`)은 로딩 화면이 그려지지도 입력을 막지도 않는다 — 그동안 닫을 게임 update 가 돌지 않아 남아 있을 뿐이다.
             */
            static AutomationReadiness getLoadingScreenReadiness()
            {
                const UISubsystem* pUISystem = findReadyUI();
                if ( pUISystem == nullptr )
                    return AutomationReadiness::notApplicable();
                const bool bCovering = pUISystem->isOnScreenSuppressed() == false && pUISystem->getScreenStack().isLoadingScreenShown();
                return bCovering ? AutomationReadiness::waiting( 0, "the loading screen is shown" ) : AutomationReadiness::ready();
            }

            /**
             * @brief 감시 값 `UI.MarkerVisible` 입니다. 대상 오브젝트의 위젯 컴포넌트(목표 마커 포함)가 화면 마커로 지금 보이면 1 입니다.
             * @details 보임은 마커 내용 위젯의 가시성이다(`applyPlacement` 가 숨길 때 접는다) — 카메라 밖 · 최대 거리 밖 · 코드가 숨김 · 목표가 닫힘이 모두 0 이다.
             *          Screen 공간만 뜻이 있다(World 위젯은 마커가 아니라 0 이다). 마커는 UI 갱신이 놓으므로 단언은 그 갱신이 지난 프레임에 둔다.
             */
            [[nodiscard]] static bool tryGetWidgetMarkerVisible( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const WidgetComponent* pWidget = query.findTargetComponent<WidgetComponent>( outValue );
                if ( pWidget == nullptr )
                    return false;
                const Widget* pContent = pWidget->getSpace() == WidgetSpace::Screen ? pWidget->getContent() : nullptr;
                outValue.setNumber( pContent != nullptr && pContent->getVisibility() != WidgetVisibility::Collapsed );
                return true;
            }

            /**
             * @brief 감시 값 `UI.DeferredGlyphs` 입니다. 지난 UI 그리기가 글리프 래스터화 예산 때문에 미룬 글리프 수이며 0 이면 화면의 글자가 다 그려졌다.
             * @details 예산이 다음 프레임에 살아나지 않거나 미룬 위젯이 다시 칠해지지 않으면 이 값이 0 이 되지 않아 `WaitUntil` 이 시한으로 지고, 글자가 빈 화면이 통과하지 못한다.
             */
            [[nodiscard]] static bool tryGetDeferredGlyphs( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UISubsystem* pUI = findReadyUI();
                outValue               = pUI != nullptr ? static_cast<float64>( pUI->getPaintState().getDeferredGlyphCount() ) : 0.0;
                return pUI != nullptr;
            }

            /**
             * @brief 지금 UI 뷰포트의 칸 하나(멤버 포인터 사슬 @p kPath)를 읽는 감시 값입니다. 초기화 전이면 false 입니다.
             * @details `UI.SafeInsetTop` · `UI.SafeInsetBottom`(안전 영역 위 · 아래, 노치 · 시스템 바가 SafeZonePanel 에 닿는지), `UI.ViewportWidth` · `UI.ViewportHeight`(회전 · 크기 변경 뒤 배치가 따라왔는지),
             *          `UI.TouchTargetSize`(손가락 조작의 가장 작은 상자, 데이터 `ui_scale.xml`)가 쓴다. 모두 UI 단위다.
             */
            template <auto... kPath>
            [[nodiscard]] static bool tryGetViewportValue( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UISubsystem* pUI = findReadyUI();
                if ( pUI == nullptr )
                    return false;
                outValue = static_cast<float64>( ( pUI->getViewport().*....*kPath ) );
                return true;
            }

            /** @brief 지금 보이는 자막 줄의 배치 결과입니다. 마지막 UI 배치 기준입니다. */
            struct SubtitleLayoutReport
            {
                string  _newestTextFontFamily{};     ///< 가장 최근 줄의 본문을 그리는 글꼴 패밀리(테마 시트가 정한 것). 화면이 없거나 카탈로그 기본 패밀리면 빈 글
                float32 _newestTextFontSize{ 0.0f }; ///< 가장 최근 줄의 본문 글 크기(크기 설정을 곱한 값). 화면이 없으면 0
                uint32  _maxWrappedLineCount{ 0 };   ///< 보이는 줄 가운데 가장 많이 접힌 본문의 줄 수
                bool    _bOverflow{ false };         ///< 본문이 잘렸거나(`TextLayoutResult::_bTruncated`) 자기 칸 · 화면 폭을 넘었다
            };

            /** @brief 자막 본문이 배치 폭을 넘었다고 보는 여유(UI 단위)입니다. 글리프 가장자리의 반올림을 넘침으로 세지 않는다. */
            static constexpr float32 kSubtitleOverflowSlack = 0.5f;

            /** @brief 보이는 자막 줄의 마지막 배치 결과(글 크기 · 접힌 줄 수 · 넘침)입니다. 화면이 없으면 빈 결과입니다. */
            static SubtitleLayoutReport makeSubtitleLayoutReport( const UISubtitleSubsystem& subtitles )
            {
                SubtitleLayoutReport report;
                const UIScreen*      pScreen = kUIWatchField<SubtitleScreen>.read( subtitles ).find();
                if ( pScreen == nullptr )
                    return report;
                const WidgetTree&            tree           = pScreen->getTree();
                const UIViewport&            viewport       = engine::EngineScopeUtil::getSubsystem<UISubsystem>().getViewport();
                const uint32                 maxLineCount   = subtitles.getConfig()._maxVisibleLineCount;
                const uint32                 visibleCount   = MathUtil::min( subtitles.getActiveLineCount(), maxLineCount );
                const vector<hashed_string>& listWidgetName = kUIWatchField<SubtitleWidgetNames>.read( subtitles ); // 줄마다 바탕 · 화자 · 글 차례다
                const size_t                 namesPerLine   = maxLineCount > 0 ? listWidgetName.size() / maxLineCount : 0;
                for ( size_t line = 0; line < visibleCount; ++line )
                {
                    const BorderPanel* pBack = tree.findWidget<BorderPanel>( listWidgetName[line * namesPerLine] );
                    const TextWidget*  pText = tree.findWidget<TextWidget>( listWidgetName[line * namesPerLine + 2] );
                    if ( pBack == nullptr || pText == nullptr )
                        continue;
                    const TextLayoutResult& layout  = pText->getLastLayout();
                    const WidgetGeometry&   textBox = pText->getGeometry();
                    const WidgetGeometry&   lineBox = pBack->getGeometry();
                    // 텍스트는 픽셀 맞춤 여유(물리 픽셀 하나)만큼 상자를 넘어 놓일 수 있다(TextWidget::computeSnapSlack) — 그만큼은 넘침이 아니다.
                    const float32 textSlack     = kSubtitleOverflowSlack + TextWidget::computeSnapSlack( textBox._size._x, viewport._uiScale );
                    const bool    bTextWider    = layout._size._x > textBox._size._x + textSlack;
                    const bool    bOffScreen    = lineBox._position._x < -kSubtitleOverflowSlack || lineBox._position._x + lineBox._size._x > viewport._size._x + kSubtitleOverflowSlack;
                    report._bOverflow           = report._bOverflow || layout._bTruncated == SW_TRUE || bTextWider || bOffScreen;
                    report._maxWrappedLineCount = MathUtil::max( report._maxWrappedLineCount, static_cast<uint32>( layout._listLine.size() ) );
                    report._newestTextFontSize  = pText->getTextStyle()._fontSize;
                    // 위젯 자기 값에는 시트가 정한 글꼴이 없다 — 칠하기와 같은 규칙으로 고른다.
                    report._newestTextFontFamily = UIComputedStyle::pick<&WidgetStyle::_font>( pText->getComputedStyle(), pText->getTextStyle()._font )._family;
                }
                return report;
            }

            /** @brief 자막 서비스입니다. 없으면(UI 없는 실행) 까닭을 적고 nullptr 입니다. */
            static const UISubtitleSubsystem* findSubtitles( AutomationWatchValue& outValue )
            {
                const UISubtitleSubsystem* pSubtitles = engine::EngineScopeUtil::findSubsystem<UISubtitleSubsystem>();
                if ( pSubtitles == nullptr )
                    outValue.setText( "no subtitle service" );
                return pSubtitles;
            }

            /** @brief 감시 값 `UI.SubtitleSpeaker` 입니다 — 가장 최근에 보이기 시작한 자막 줄의 화자(현지화한 글)이고, 보이는 줄이 없으면 `none` 입니다. 시퀀서 자막 · 대화가 화자를 바인딩 표시 이름으로 냈는지 본다. */
            [[nodiscard]] static bool tryGetSubtitleSpeaker( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubtitleSubsystem* pSubtitles = findSubtitles( outValue );
                if ( pSubtitles == nullptr )
                    return false;
                const uint32 count = pSubtitles->getActiveLineCount();
                outValue.setText( count > 0 ? LocalizedText::resolveNow( pSubtitles->getActiveLine( count - 1 )._speaker ) : string( kNone ) );
                return true;
            }

            /** @brief 감시 값 `UI.SubtitleMasked` 입니다 — 가장 최근 줄의 푼 글에 가린 글자(`*`)가 있으면 1. 문화권과 무관하게 욕설 가리기를 본다. */
            [[nodiscard]] static bool tryGetSubtitleMasked( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubtitleSubsystem* pSubtitles = findSubtitles( outValue );
                if ( pSubtitles == nullptr )
                    return false;
                const uint32 count   = pSubtitles->getActiveLineCount();
                const bool   bMasked = count > 0 && LocalizedText::resolveNow( pSubtitles->getActiveLine( count - 1 )._text ).find( '*' ) != string::npos;
                outValue.setNumber( bMasked );
                return true;
            }

            /** @brief 감시 값 `UI.SubtitleLineCount` 입니다 — 지금 보이는(시간이 흐르는) 자막 줄 수. 설정으로 화면을 꺼도 센다. */
            [[nodiscard]] static bool tryGetSubtitleLineCount( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubtitleSubsystem* pSubtitles = findSubtitles( outValue );
                if ( pSubtitles == nullptr )
                    return false;
                outValue.setNumber( pSubtitles->getActiveLineCount() );
                return true;
            }

            /** @brief 감시 값 `UI.SubtitleShown` 입니다 — 자막 화면이 열려 있으면 1(사용자 설정 `accessibility.subtitles` 를 끄면 줄이 있어도 0). */
            [[nodiscard]] static bool tryGetSubtitleShown( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubtitleSubsystem* pSubtitles = findSubtitles( outValue );
                if ( pSubtitles == nullptr )
                    return false;
                outValue.setNumber( kUIWatchField<SubtitleScreen>.read( *pSubtitles ).getHandle() != kInvalidUIScreenHandle );
                return true;
            }

            /** @brief 감시 값 `UI.SubtitleTextSize` 입니다 — 가장 최근 줄의 본문 글 크기(문서 크기 × 크기 설정 배율, UI 단위). 화면이 없으면 0. */
            [[nodiscard]] static bool tryGetSubtitleTextSize( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubtitleSubsystem* pSubtitles = findSubtitles( outValue );
                if ( pSubtitles == nullptr )
                    return false;
                outValue.setNumber( makeSubtitleLayoutReport( *pSubtitles )._newestTextFontSize );
                return true;
            }

            /** @brief 감시 값 `UI.SubtitleFont` 입니다 — 가장 최근 줄의 본문을 그리는 글꼴 패밀리(테마가 정하지 않으면 카탈로그 기본 패밀리). 화면이 없으면 `none` 입니다. */
            [[nodiscard]] static bool tryGetSubtitleFont( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubtitleSubsystem* pSubtitles = findSubtitles( outValue );
                if ( pSubtitles == nullptr )
                    return false;
                string family( kNone );
                if ( kUIWatchField<SubtitleScreen>.read( *pSubtitles ).getHandle() != kInvalidUIScreenHandle )
                {
                    family = makeSubtitleLayoutReport( *pSubtitles )._newestTextFontFamily;
                    if ( family.empty() )
                        family = kUIWatchField<FontCatalog>.read( engine::EngineScopeUtil::getSubsystem<FontSubsystem>() )._defaultFamily;
                }
                outValue.setText( family );
                return true;
            }

            /** @brief 감시 값 `UI.SubtitleWrappedLines` 입니다 — 보이는 줄 가운데 가장 많이 접힌 본문의 줄 수(긴 언어가 최대 폭에서 접히는지). */
            [[nodiscard]] static bool tryGetSubtitleWrappedLines( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubtitleSubsystem* pSubtitles = findSubtitles( outValue );
                if ( pSubtitles == nullptr )
                    return false;
                outValue.setNumber( makeSubtitleLayoutReport( *pSubtitles )._maxWrappedLineCount );
                return true;
            }

            /** @brief 감시 값 `UI.SubtitleOverflow` 입니다 — 보이는 본문이 잘렸거나 자기 칸 · 화면 폭을 넘었으면 1(의사 문화권 qps-ploc 처럼 길어지는 언어). */
            [[nodiscard]] static bool tryGetSubtitleOverflow( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubtitleSubsystem* pSubtitles = findSubtitles( outValue );
                if ( pSubtitles == nullptr )
                    return false;
                outValue.setNumber( makeSubtitleLayoutReport( *pSubtitles )._bOverflow );
                return true;
            }

            /** @brief 감시 값 `UI.HUDHidden` 입니다 — 레이어 숨김 요청이 HUD 레이어에 걸려 있으면 1 입니다(컷씬 `_bHideHUD` · 포토 모드). */
            [[nodiscard]] static bool tryGetHUDHidden( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const UISubsystem* pUI = findReadyUI();
                if ( pUI == nullptr )
                    return false;
                outValue = IUILayerVisibility::hasUILayer( pUI->getScreenStack().getHiddenLayers(), UILayer::HUD ) ? 1.0 : 0.0;
                return true;
            }

            /** @brief 스크린 리더가 읽을 노드를 새로 뽑습니다(브리지가 없어도 같은 트리다). */
            static UIAccessibilitySnapshot makeAccessibleSnapshot( const UISubsystem& ui )
            {
                UIAccessibilitySnapshot snapshot;
                UIAccessibilitySubsystem::populateSnapshot( ui, snapshot );
                return snapshot;
            }

            /** @brief 이름이 @p widgetName 인 위젯의 접근성 노드입니다(읽는 순서의 첫째). 없으면 nullptr 입니다. */
            static const UIAccessibilitySnapshot::AccessibleNode* findAccessibleNode( const UISubsystem& ui, const UIAccessibilitySnapshot& snapshot, string_view widgetName )
            {
                for ( const UIAccessibilitySnapshot::AccessibleNode& node : snapshot._listNode )
                {
                    const UIScreen* pScreen = ui.getScreenStack().findScreen( UIScreenHandle{ node._screen } );
                    const Widget*   pWidget = pScreen != nullptr ? pScreen->getTree().findWidgetByID( node._widget ) : nullptr;
                    if ( pWidget != nullptr && string_view( pWidget->getName().c_str() ) == widgetName )
                        return &node;
                }
                return nullptr;
            }

            /** @brief 감시 값 `UI.AccessibleNodeCount` 입니다. */
            [[nodiscard]] static bool tryGetAccessibleNodeCount( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                outValue.setNumber( static_cast<uint32>( makeAccessibleSnapshot( *pUISystem )._listNode.size() ) );
                return true;
            }

            /** @brief 감시 값 `UI.AccessibleUnnamedCount` 입니다. 포커스를 받는데 읽을 이름이 없는 노드 수 — 스크린 리더가 "단추" 라고만 읽는 자리다. */
            [[nodiscard]] static bool tryGetAccessibleUnnamedCount( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                uint32 count = 0;
                for ( const UIAccessibilitySnapshot::AccessibleNode& node : makeAccessibleSnapshot( *pUISystem )._listNode )
                {
                    const bool bFocusable = EnumUtil::hasAnyFlag( node._info._states, AccessibleState::Focusable );
                    count += bFocusable && node._info._name.empty() ? 1u : 0u;
                }
                outValue.setNumber( count );
                return true;
            }

            /** @brief 감시 값 `UI.AccessibleName`(key = 위젯 이름)입니다. 스크린 리더가 그 위젯을 읽는 이름입니다. */
            [[nodiscard]] static bool tryGetAccessibleName( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                const UIAccessibilitySnapshot                        snapshot = makeAccessibleSnapshot( *pUISystem );
                const UIAccessibilitySnapshot::AccessibleNode* const pNode    = findAccessibleNode( *pUISystem, snapshot, query._key );
                if ( pNode == nullptr )
                {
                    outValue.setText( "no accessible node with that widget name" );
                    return false;
                }
                outValue.setText( pNode->_info._name );
                return true;
            }

            /** @brief 감시 값 `UI.ListItemCount`(key = 목록 위젯 이름)입니다. 활성 화면 가상 목록의 항목 수입니다(줄 위젯 수가 아니다). */
            [[nodiscard]] static bool tryGetListItemCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const UISubsystem* pUISystem = findReadyUI( outValue );
                if ( pUISystem == nullptr )
                    return false;
                const UIScreen* const       pScreen = pUISystem->getScreenStack().getActiveScreen();
                const ListViewWidget* const pList   = pScreen != nullptr ? pScreen->getTree().findWidget<ListViewWidget>( hashed_string( query._key ) ) : nullptr;
                if ( pList == nullptr )
                {
                    outValue.setText( "no list view with that widget name on the active screen" );
                    return false;
                }
                outValue.setNumber( pList->getItemCount() );
                return true;
            }

            /** @brief 감시 값 `UI.ClipboardText` 입니다. 비었으면 빈 글입니다. */
            [[nodiscard]] static bool tryGetClipboardText( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const UIClipboardSubsystem* const pClipboard = engine::EngineScopeUtil::findSubsystem<UIClipboardSubsystem>();
                if ( pClipboard == nullptr )
                {
                    outValue.setText( "no clipboard" );
                    return false;
                }
                string text;
                if ( pClipboard->tryGetText( text ) == false )
                    text.clear();
                outValue.setText( text );
                return true;
            }

            /** @brief `accessibility.press <위젯>` — 스크린 리더의 "누르기" 와 같은 길로 그 위젯을 누릅니다. */
            static DevCommandResult runAccessiblePress( const vector<string>& listArgument )
            {
                UISubsystem* const pUISystem = engine::EngineScopeUtil::findSubsystem<UISubsystem>();
                if ( pUISystem == nullptr || pUISystem->isInitialized() == false )
                    return DevCommandFailure::make( "no UI system" );
                const UIAccessibilitySnapshot                        snapshot = makeAccessibleSnapshot( *pUISystem );
                const UIAccessibilitySnapshot::AccessibleNode* const pNode    = findAccessibleNode( *pUISystem, snapshot, listArgument[0] );
                if ( pNode == nullptr )
                    return DevCommandFailure::makeFormat( "no accessible node for widget %#", listArgument[0] );
                if ( UIAccessibilityActions::invoke( *pUISystem, pNode->_screen, pNode->_widget ) == false )
                    return DevCommandFailure::makeFormat( "nothing handled the press on %#", listArgument[0] );
                return DevCommandReply::okFormat( "pressed %#", listArgument[0] );
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( uiActiveScreen, "UI.ActiveScreen", "Document path of the active UI screen (the top screen taking input and focus); none for a code screen or no screen",
                               &UIWatchesInternal::tryGetActiveScreen, false, false, HostFrame );
    SW_AUTOMATION_QUERY_WATCH( uiFocusedWidget, "UI.FocusedWidget", "Name of the focused UI widget; none without focus", &UIWatchesInternal::tryGetFocusedWidget, false, false, HostFrame );
    SW_AUTOMATION_QUERY_WATCH( uiListItemCount, "UI.ListItemCount", "Items of the list view named by key on the active screen", &UIWatchesInternal::tryGetListItemCount, false, true,
                               HostFrame );
    SW_AUTOMATION_QUERY_WATCH( uiMenuStackDepth, "UI.MenuStackDepth", "Open screens taking focus (HUD, overlays and closing screens are not counted)", &UIWatchesInternal::tryGetMenuStackDepth,
                               false, false, HostFrame );
    SW_AUTOMATION_QUERY_WATCH( uiFocusedText, "UI.FocusedText", "Committed text of the focused text input", &UIWatchesInternal::tryGetFocusedText, false, false, HostFrame );
    SW_AUTOMATION_QUERY_WATCH( uiFocusedComposition, "UI.FocusedComposition", "IME composition (not yet committed) of the focused text input; empty without one",
                               &UIWatchesInternal::tryGetFocusedComposition, false, false, HostFrame );
    SW_AUTOMATION_QUERY_WATCH( uiActionGlyph, "UI.ActionGlyph", "Glyph text of the action named by key for the device in use (the [action=] rich text)", &UIWatchesInternal::tryGetActionGlyph,
                               false, true, HostFrame );
    SW_AUTOMATION_QUERY_WATCH( uiNotificationShown, "UI.NotificationShown", "1 while a shown notification carries the localization key named by key", &UIWatchesInternal::tryGetNotificationShown, false,
                               true, HostFrame );
    SW_AUTOMATION_QUERY_WATCH( inputGlyphStyle, "Input.GlyphStyle", "InputGlyphStyle name of the button glyphs (follows the last used device)",
                               &UIWatchesInternal::tryGetGlyphStyle, false, false, HostFrame );
    SW_AUTOMATION_QUERY_WATCH( uiTextOverflowCount, "UI.TextOverflowCount", "Text widgets on game screens whose desired size is larger than their arranged size",
                               &UIWatchesInternal::tryGetGameScreenCount<&UIWatchesInternal::countTextOverflow>, false, false, DrawnFrame );
    SW_AUTOMATION_QUERY_WATCH( uiTextWidgetCount, "UI.TextWidgetCount", "Text widgets on game screens, including scrolled-out and hidden ones",
                               &UIWatchesInternal::tryGetGameScreenCount<&UIWatchesInternal::countTextWidgets>, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( timePaused, "Time.Paused", "1 while a game time pause request is held (pause menu, loading screen)", &UIWatchesInternal::tryGetTimePaused, false, false, Simulation );
    SW_STATIC_REGISTRATION( AutomationBlocker, uiLoadingScreen, "UILoadingScreen", &UIWatchesInternal::getLoadingScreenReadiness, AutomationBlockScope::Start );
    SW_AUTOMATION_STEP( uiLayoutDump, "UILayoutDump", &UIWatchesInternal::runLayoutDump, AutomationStepSchema::of<AutomationFileStepParams>(), AutomationStepDesc{}.withReadOnly(), Render );
    SW_AUTOMATION_WATCH( uiHUDHidden, "UI.HUDHidden", "1 while a layer hide request covers the HUD layer (cutscene Hide HUD, photo mode)", &UIWatchesInternal::tryGetHUDHidden, HostFrame );
    SW_AUTOMATION_WATCH( uiSafeInsetTop, "UI.SafeInsetTop", "Top safe-area inset of the UI viewport in UI units (notch or status bar, or the debug safe zone)",
                         (&UIWatchesInternal::tryGetViewportValue<&UIViewport::_safeInsets, &float4::_y>), HostFrame );
    SW_AUTOMATION_WATCH( uiSafeInsetBottom, "UI.SafeInsetBottom", "Bottom safe-area inset of the UI viewport in UI units (gesture bar or the debug safe zone)",
                         (&UIWatchesInternal::tryGetViewportValue<&UIViewport::_safeInsets, &float4::_w>), HostFrame );
    SW_AUTOMATION_WATCH( uiViewportWidth, "UI.ViewportWidth", "UI viewport width in UI units (follows resize and rotation)", (&UIWatchesInternal::tryGetViewportValue<&UIViewport::_size, &float2::_x>),
                         HostFrame );
    SW_AUTOMATION_WATCH( uiViewportHeight, "UI.ViewportHeight", "UI viewport height in UI units (follows resize and rotation)", (&UIWatchesInternal::tryGetViewportValue<&UIViewport::_size, &float2::_y>),
                         HostFrame );
    SW_AUTOMATION_WATCH( uiTouchTargetSize, "UI.TouchTargetSize", "Smallest touch target in UI units (ui_scale.xml _minTouchTargetSize)", &UIWatchesInternal::tryGetViewportValue<&UIViewport::_touchTargetSize>,
                         HostFrame );
    SW_AUTOMATION_WATCH( uiDeferredGlyphs, "UI.DeferredGlyphs", "Glyphs the last UI paint left for the next frame because the glyph raster budget ran out (0: all text is drawn)",
                         &UIWatchesInternal::tryGetDeferredGlyphs, DrawnFrame );
    SW_AUTOMATION_QUERY_WATCH( widgetMarkerVisible, "UI.MarkerVisible", "1 while the target object's screen-space widget marker is shown (0: collapsed, world space or no content)",
                               &UIWatchesInternal::tryGetWidgetMarkerVisible, true, false, DrawnFrame );
    SW_AUTOMATION_QUERY_WATCH( uiSubtitleSpeaker, "UI.SubtitleSpeaker", "Speaker of the newest visible subtitle line (none: no line is shown)", &UIWatchesInternal::tryGetSubtitleSpeaker, false, false,
                               HostFrame );
    SW_AUTOMATION_QUERY_WATCH( uiSubtitleMasked, "UI.SubtitleMasked", "1 when the newest visible subtitle text has masked characters", &UIWatchesInternal::tryGetSubtitleMasked, false, false, DrawnFrame );
    SW_AUTOMATION_QUERY_WATCH( uiSubtitleLineCount, "UI.SubtitleLineCount", "Subtitle lines on screen whose time runs (counted even while the subtitles setting is off)",
                               &UIWatchesInternal::tryGetSubtitleLineCount, false, false, DrawnFrame );
    SW_AUTOMATION_QUERY_WATCH( uiSubtitleShown, "UI.SubtitleShown", "1 while the subtitle screen is open (0 when the subtitles setting is off, even with lines)", &UIWatchesInternal::tryGetSubtitleShown,
                               false, false, HostFrame );
    SW_AUTOMATION_QUERY_WATCH( uiSubtitleTextSize, "UI.SubtitleTextSize", "Body font size of the newest subtitle line (document size times the size setting scale; 0 without the screen)",
                               &UIWatchesInternal::tryGetSubtitleTextSize, false, false, DrawnFrame );
    SW_AUTOMATION_QUERY_WATCH( uiSubtitleFont, "UI.SubtitleFont", "Font family drawing the newest subtitle line (none: no subtitle screen)", &UIWatchesInternal::tryGetSubtitleFont,
                               false, false, DrawnFrame );
    SW_AUTOMATION_QUERY_WATCH( uiSubtitleWrappedLines, "UI.SubtitleWrappedLines", "Most wrapped text lines among the visible subtitle lines (last UI layout)", &UIWatchesInternal::tryGetSubtitleWrappedLines,
                               false, false, DrawnFrame );
    SW_AUTOMATION_QUERY_WATCH( uiSubtitleOverflow, "UI.SubtitleOverflow", "1 when a visible subtitle body is truncated or wider than its box or the screen (long languages such as qps-ploc)",
                               &UIWatchesInternal::tryGetSubtitleOverflow, false, false, DrawnFrame );
    SW_AUTOMATION_QUERY_WATCH( uiAccessibleNodeCount, "UI.AccessibleNodeCount", "Nodes a screen reader would read on the open screens", &UIWatchesInternal::tryGetAccessibleNodeCount, false, false,
                               Simulation );
    SW_AUTOMATION_QUERY_WATCH( uiAccessibleUnnamedCount, "UI.AccessibleUnnamedCount", "Focusable screen reader nodes without a name to read", &UIWatchesInternal::tryGetAccessibleUnnamedCount, false,
                               false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( uiAccessibleName, "UI.AccessibleName", "Name a screen reader reads for the widget named by key", &UIWatchesInternal::tryGetAccessibleName, false, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( uiClipboardText, "UI.ClipboardText", "Text on the clipboard (unattended runs keep it inside the engine)", &UIWatchesInternal::tryGetClipboardText, false, false, Simulation );

    SW_DEV_COMMAND( AccessibilityPress, "accessibility.press", "accessibility.press <widget>", "Press a widget the way a screen reader does (UIAccessibilityActions)",
                    &UIWatchesInternal::runAccessiblePress );
} // namespace sw
