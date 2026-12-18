#include "pch.h"

#include "Dev/Tools/Client/DebugHUD/DebugHUDSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Container/EnumArray.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Automation/IAutomationRuntime.h"
#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Console/DebugHUDSectionLines.h"
#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"
#include "Dev/Tools/DebugDraw/VisualLoggerSubsystem.h"
#include "Dev/Tools/Diagnostics/DevSceneIterationAccess.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Graphics/Canvas/CanvasPainter.h"
#include "Engine/Input/Map/InputMap.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widgets/BorderPanel.h"
#include "Engine/UI/Widgets/CheckBoxWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"
#include "Engine/UI/Widgets/UIBrush.h"
#include "Engine/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Window/MainWindowSubsystem.h"

#include "Foundation/Reflection/TypeRegistry.h"

#include <utility>

// HUD 는 Shipping 에 없는 개발 도구라 상태 변수도 테스트용이다(에디터 전역 변수 창 · 프리셋에서 빠진다).
// 이 변수를 대상으로 하는 설정 스키마(`debughud.settings.xml`)는 개발 도구 기동만 읽는다(`DevToolsHostSubsystem`).
SW_TEST_GLOBAL_VARIABLE( bool, gv_debugHUD, false, "디버그 HUD 표시 — 개발 도구, 단축키 Ctrl+F3 · 명령 hud (사용자 설정 debug.hud)" );
SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_debugHUDSections, "", "디버그 HUD 섹션 켬 · 끔 — 공백으로 나눈 '이름'(켬) · '-이름'(끔), 적지 않은 섹션은 기본 (사용자 설정 debug.hudSections)" );
SW_TEST_GLOBAL_VARIABLE( int32, gv_debugHUDCorner, 0, "디버그 HUD 모서리 0 왼위 1 오위 2 왼아래 3 오아래 (사용자 설정 debug.hudCorner)" );
SW_TEST_GLOBAL_VARIABLE_RANGE( float32, gv_debugHUDOpacity, 0.85f, "디버그 HUD 불투명도 0.2~1 (사용자 설정 debug.hudOpacity)", sw::DebugHUDSubsystem::kMinOpacity, sw::DebugHUDSubsystem::kMaxOpacity );
SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_debugHUDWatchSection, "", "자동화 감시 값 DebugHUDSubsystem.SectionShown 이 볼 디버그 HUD 섹션 이름" );
SW_TEST_GLOBAL_VARIABLE( bool, gv_debugHUDScenario, true, "창이 보이는 시나리오 실행에서 디버그 HUD 의 Scenario 섹션(이름 · 단계 · 판정 · 프레임)을 띄운다 — 사용자 설정에 쓰지 않는다" );

namespace sw
{
    namespace
    {
        struct DebugHUDInternal
        {
            /** @brief 기동 단계 범위의 HUD 입니다. 개발 명령 `hud` 와 감시 값이 찾는다. 엔진 밖이거나 HUD 가 없으면(UI 없는 실행) nullptr 입니다. */
            static DebugHUDSubsystem* findEngineHUD() { return engine::findSubsystem<DebugHUDSubsystem>(); }

            /** @brief 섹션 본문을 다시 부르는 간격입니다. 언리얼 `stat` 처럼 읽을 수 있는 빠르기(4 Hz)이며, 켜짐이나 목록이 바뀌면 바로 부릅니다. */
            static constexpr Duration kRefreshInterval = Duration::fromMilliseconds( 250 );
            /** @brief 화면 모서리에서 패널까지의 여백(UI 단위)입니다. */
            static constexpr float32 kPanelMargin = 16.0f;
            /** @brief 줄 이름 필드의 너비(UI 단위)입니다. */
            static constexpr float32 kLabelWidth = 150.0f;
            /** @brief 그래프 크기(UI 단위)입니다. */
            static constexpr float32 kGraphWidth    = 240.0f;
            static constexpr float32 kGraphHeight   = 40.0f;
            static constexpr float32 kTitleFontSize = 16.0f;
            static constexpr float32 kLineFontSize  = 14.0f;

            static constexpr const utf8* kSectionWidgetPrefix = "Section.";

            static constexpr float4 kPanelColor{ 0.04f, 0.05f, 0.07f, 0.82f };
            static constexpr float4 kTitleColor{ 1.0f, 0.82f, 0.3f, 1.0f };
            static constexpr float4 kLabelColor{ 0.7f, 0.74f, 0.8f, 1.0f };
            static constexpr float4 kValueColor{ 1.0f, 1.0f, 1.0f, 1.0f };
            /** @brief 실패 · 경고 상태 값의 색입니다(통과 · 진행은 중립 `kValueColor`). 마젠타는 엔진 전체의 오류 · 빠진 텍스처 표시라 쓰지 않는다. */
            static constexpr float4 kWarningColor{ 1.0f, 0.45f, 0.35f, 1.0f };
            static constexpr float4 kGraphColor{ 0.35f, 0.85f, 0.45f, 1.0f };
            static constexpr float4 kGraphBackground{ 0.0f, 0.0f, 0.0f, 0.45f };

            static constexpr auto kArrCornerName = makeKeyedEnumTable<UICorner, const utf8*>( {
                {    UICorner::TopLeft,     "topLeft"},
                {   UICorner::TopRight,    "topRight"},
                { UICorner::BottomLeft,  "bottomLeft"},
                {UICorner::BottomRight, "bottomRight"},
            } ); // 항목 수가 열거자 수와 다르면 컴파일이 멈춘다

            static const hashed_string& getShownSettingID()
            {
                static const hashed_string s_id( "debug.hud" );
                return s_id;
            }
            static const hashed_string& getSectionsSettingID()
            {
                static const hashed_string s_id( "debug.hudSections" );
                return s_id;
            }
            static const hashed_string& getCornerSettingID()
            {
                static const hashed_string s_id( "debug.hudCorner" );
                return s_id;
            }
            static const hashed_string& getOpacitySettingID()
            {
                static const hashed_string s_id( "debug.hudOpacity" );
                return s_id;
            }

            static unique_ptr<TextWidget> makeText( string_view text, float32 fontSize, const float4& color )
            {
                unique_ptr<TextWidget> widget = make_unique<TextWidget>();
                TextLayoutStyle        style  = widget->getTextStyle();
                style._fontSize               = fontSize;
                widget->setTextStyle( style );
                widget->setColor( color );
                widget->setLocalized( false ); // 개발 도구라 영어로 고정한다(README "함정" 참고)
                widget->setText( text );
                return widget;
            }

            static string makeSectionWidgetName( string_view sectionName )
            {
                string name( kSectionWidgetPrefix );
                name.append( sectionName.data(), sectionName.size() );
                return name;
            }

            /** @brief 모서리의 캔버스 슬롯입니다. 오른쪽과 아래 모서리는 앵커 1 과 음의 여백을 쓰고, 그쪽 변을 기준으로 커집니다. */
            static void applyCorner( Widget& panel, UICorner corner )
            {
                const bool       bRight  = corner == UICorner::TopRight || corner == UICorner::BottomRight;
                const bool       bBottom = corner == UICorner::BottomLeft || corner == UICorner::BottomRight;
                const float2     anchor{ bRight ? 1.0f : 0.0f, bBottom ? 1.0f : 0.0f };
                const float2     offset{ bRight ? -kPanelMargin : kPanelMargin, bBottom ? -kPanelMargin : kPanelMargin };
                WidgetLayoutSlot slot = panel.getLayoutSlot();
                slot._anchorMin       = anchor;
                slot._anchorMax       = anchor;
                slot._offsetMin       = offset;
                slot._offsetMax       = offset;
                slot._bAutoSize       = true;
                slot._growHorizontal  = bRight ? UIGrowDirection::Begin : UIGrowDirection::End;
                slot._growVertical    = bBottom ? UIGrowDirection::Begin : UIGrowDirection::End;
                panel.setLayoutSlot( slot );
            }

            static UICorner clampCorner( int32 value )
            {
                const bool bInRange = 0 <= value && value < static_cast<int32>( UICorner::Count );
                return bInRange ? static_cast<UICorner>( value ) : UICorner::TopLeft;
            }

            static string makeFloatText( float32 value )
            {
                fixed_string<constant::buffer::kMax32> text;
                text.assignFormat( "%.2f", value );
                return string( text.c_str() );
            }

            /** @brief 사용자가 켜고 끄는 섹션과 그 상태를 `fps on, memory off` 꼴로 늘어놓습니다. */
            static string makeSectionList()
            {
                string list;
                for ( const DebugHUDSectionRegistration* pRegistration : engine::getSubsystem<DebugHUDRegistrySubsystem>().getSections() )
                {
                    if ( pRegistration->isUserSection() == false )
                        continue; // 실행이 켜는 섹션 — 사용자가 켜고 끄지 않는다
                    if ( list.empty() == false )
                        list += ", ";
                    list += pRegistration->_pName;
                    list += DebugHUDSubsystem::isSectionShown( *pRegistration ) ? " on" : " off";
                }
                return list;
            }

            static DevCommandResult runSectionCommand( DebugHUDSubsystem& hud, const vector<string>& listArgument )
            {
                const DebugHUDSectionRegistration* pRegistration = engine::getSubsystem<DebugHUDRegistrySubsystem>().findSection( listArgument[0] );
                if ( pRegistration == nullptr || pRegistration->isUserSection() == false )
                {
                    StringBuilder<constant::buffer::kMax256> reply;
                    reply.appendFormat( "unknown section '%#' - sections: ", listArgument[0] );
                    string reason( reply.view() );
                    reason += makeSectionList();
                    return DevCommandFailure::make( reason );
                }
                bool bShown = DebugHUDSubsystem::isSectionShown( *pRegistration ) == false;
                if ( DevCommandRegistrySubsystem::readOptionalBoolArgument( listArgument, 1, bShown ) == false )
                    return DevCommandFailure::invalidArguments();
                (void)hud.setSectionShown( pRegistration->_pName, bShown ); // 방금 레지스트리에서 찾은 이름이다
                if ( bShown )
                    hud.setShown( true ); // 섹션을 켜면 HUD 도 보인다(언리얼 `stat fps` 와 같다)
                fixed_string<constant::buffer::kMax128> reply;
                reply.assignFormatTruncated( "debug HUD section %# %#", pRegistration->_pName, bShown ? "on" : "off" );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            static DevCommandResult runCommand( const vector<string>& listArgument )
            {
                DebugHUDSubsystem* pHUD = DebugHUDInternal::findEngineHUD();
                if ( pHUD == nullptr )
                    return DevCommandFailure::make( "no debug HUD in this run (no runtime UI)" );
                bool bShown = pHUD->isShown() == false;
                if ( DevCommandRegistrySubsystem::readOptionalBoolArgument( listArgument, 0, bShown ) ) // 인자가 없으면 뒤집고, 불리언이 아니면 아래 낱말(list · corner …)로 간다
                {
                    pHUD->setShown( bShown );
                    return DevCommandReply::ok( bShown ? "debug HUD on" : "debug HUD off" );
                }
                const string& word = listArgument[0];
                if ( StringUtil::equals( word, "list", TextCase::IgnoreCase ) )
                    return DevCommandReply::ok( makeSectionList() );
                if ( StringUtil::equals( word, "window", TextCase::IgnoreCase ) )
                {
                    if ( pHUD->openWindow() == false )
                        return DevCommandFailure::make( "debug HUD window could not open" );
                    return DevCommandReply::ok( "debug HUD window" );
                }
                if ( StringUtil::equals( word, "corner", TextCase::IgnoreCase ) )
                {
                    UICorner corner = UICorner::TopLeft;
                    if ( listArgument.size() < 2 || DebugHUDSubsystem::tryParseCorner( listArgument[1], corner ) == false )
                        return DevCommandFailure::invalidArguments();
                    pHUD->setCorner( corner );
                    fixed_string<constant::buffer::kMax64> reply;
                    reply.assignFormatTruncated( "debug HUD corner %#", DebugHUDSubsystem::getCornerName( corner ) );
                    return DevCommandReply::ok( string( reply.view() ) );
                }
                if ( StringUtil::equals( word, "opacity", TextCase::IgnoreCase ) )
                {
                    float32    opacity = 0.0f;
                    const bool bRead   = listArgument.size() >= 2 &&
                                       DevCommandRegistrySubsystem::readFloatArgument( listArgument[1], DebugHUDSubsystem::kMinOpacity, DebugHUDSubsystem::kMaxOpacity, opacity );
                    if ( bRead == false )
                        return DevCommandFailure::invalidArguments();
                    pHUD->setOpacity( opacity );
                    fixed_string<constant::buffer::kMax64> reply;
                    reply.assignFormatTruncated( "debug HUD opacity %#", DebugHUDInternal::makeFloatText( DebugHUDSubsystem::getOpacity() ) );
                    return DevCommandReply::ok( string( reply.view() ) );
                }
                return runSectionCommand( *pHUD, listArgument );
            }

            [[nodiscard]] static bool readShown( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const DebugHUDSubsystem* pHUD = DebugHUDInternal::findEngineHUD();
                outValue                      = pHUD != nullptr && pHUD->isScreenOpen() && pHUD->isShown() ? 1.0 : 0.0; // 사용자 HUD 만 — 실행 상태 섹션으로 열린 화면(보이는 시나리오 실행)은 세지 않는다
                return pHUD != nullptr;
            }

            [[nodiscard]] static bool readWindowOpen( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const DebugHUDSubsystem* pHUD = DebugHUDInternal::findEngineHUD();
                outValue                      = pHUD != nullptr && pHUD->isWindowOpen() ? 1.0 : 0.0;
                return pHUD != nullptr;
            }

            [[nodiscard]] static bool readCorner( const GameObjectManager* pManager, AutomationWatchValue& outValue )
            {
                (void)pManager;
                const DebugHUDSubsystem* pHUD   = DebugHUDInternal::findEngineHUD();
                UICorner                 corner = UICorner::TopLeft;
                if ( pHUD == nullptr || pHUD->tryGetArrangedCorner( corner ) == false )
                    return false;
                outValue.setEnum( corner );
                return true;
            }

            [[nodiscard]] static bool readSectionCount( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const DebugHUDSubsystem* pHUD = DebugHUDInternal::findEngineHUD();
                outValue                      = pHUD != nullptr ? static_cast<float64>( pHUD->getDrawnSectionCount() ) : 0.0;
                return pHUD != nullptr;
            }

            [[nodiscard]] static bool readSectionShown( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const DebugHUDSubsystem* pHUD = DebugHUDInternal::findEngineHUD();
                outValue                      = pHUD != nullptr && pHUD->isSectionDrawn( gv_debugHUDWatchSection.get() ) ? 1.0 : 0.0;
                return pHUD != nullptr;
            }
        };

        /**
         * @class DebugHUDGraphWidget
         * @brief 막대 그래프 하나를 칠합니다(프레임 시간). 리플렉션 타입이 아니므로 문서에 쓰지 않고 HUD 만 코드로 만듭니다.
         */
        class DebugHUDGraphWidget final : public Widget
        {
        public:
            DebugHUDGraphWidget()
                : Widget{}
                , _listValue{}
                , _maxValue{ 1.0f }
            {
            }

            /** @brief 값을 바꿉니다(그리기만 다시). */
            void setValues( const vector<float32>& listValue, float32 maxValue )
            {
                _listValue = listValue;
                _maxValue  = maxValue > 0.0f ? maxValue : 1.0f;
                invalidate( WidgetDirty::kPaint );
            }

        protected:
            float2 computeDesiredSize( const UILayoutContext& context, const float2& availableSize ) const override
            {
                (void)context;
                (void)availableSize;
                return float2{ DebugHUDInternal::kGraphWidth, DebugHUDInternal::kGraphHeight };
            }

            void paint( CanvasPainter& painter, const UIPaintContext& context ) const override
            {
                (void)context;
                const float2& size = getGeometry()._size;
                CanvasBrush   background{};
                background._color = DebugHUDInternal::kGraphBackground;
                painter.fillRect( float2{}, size, background );
                if ( _listValue.empty() )
                    return;
                CanvasBrush bar{};
                bar._color             = DebugHUDInternal::kGraphColor;
                const float32 barWidth = size._x / static_cast<float32>( _listValue.size() );
                for ( size_t index = 0; index < _listValue.size(); ++index )
                {
                    const float32 height = size._y * MathUtil::saturate( _listValue[index] / _maxValue );
                    painter.fillRect( float2{ barWidth * static_cast<float32>( index ), size._y - height }, float2{ barWidth, height }, bar );
                }
            }

        private:
            vector<float32> _listValue;
            float32         _maxValue;
        };

        /**
         * @class DebugHUDScreen
         * @brief HUD 화면입니다(오버레이 레이어이며 포커스, 포인터, 게임 입력을 받지 않습니다). 켜진 섹션마다 제목, 줄, 그래프 상자 하나를 둡니다.
         * @details `onTick` 이 프레임 시간을 모으고, `kRefreshInterval` 마다(또는 섹션 목록이나 설정 값이 바뀌면 바로) 켜진 섹션의 본문만 부른다.
         *          위젯은 줄 수와 그래프 유무가 그대로면 텍스트만 바꾼다(같은 텍스트면 무효화도 없다).
         */
        class DebugHUDScreen final : public UIScreen
        {
        public:
            DebugHUDScreen( const UIScreenDef& desc, unique_ptr<Widget> root, WidgetID panel, WidgetID column )
                : UIScreen{ desc, std::move( root ) }
                , _writer{ DevSceneIterationAccess::getKey() }
                , _listView{}
                , _listShownScratch{}
                , _seenRevision{ constant::invalid_index::kUint64 }
                , _panel{ std::move( panel ) }
                , _column{ std::move( column ) }
                , _sinceRefresh{ DebugHUDInternal::kRefreshInterval }
                , _seenOpacity{ -1.0f }
                , _seenCorner{ constant::invalid_index::kInt32 }
                , _seenStateGeneration{ 0 }
                , _seenDrawMode{ 0 }
            {
            }

            /** @brief HUD 화면을 만듭니다(캔버스 루트, 패널, 세로 상자). */
            static unique_ptr<DebugHUDScreen> create()
            {
                unique_ptr<CanvasPanel> root  = make_unique<CanvasPanel>();
                unique_ptr<BorderPanel> panel = make_unique<BorderPanel>();
                panel->setName( hashed_string( DebugHUDSubsystem::kPanelName ) );
                panel->setBackground( UIBrush::makeSolid( DebugHUDInternal::kPanelColor, 6.0f ) );
                panel->setContentPadding( float4{ 10.0f, 8.0f, 10.0f, 8.0f } );
                unique_ptr<BoxPanel> column = make_unique<BoxPanel>();
                column->setName( hashed_string( "DebugHUDColumn" ) );
                column->setOrientation( UIOrientation::Vertical );
                column->setSpacing( 8.0f );
                const WidgetID panelID  = panel->getID();
                const WidgetID columnID = column->getID();
                (void)panel->addChild( std::move( column ) );
                (void)root->addChild( std::move( panel ) );

                UIScreenDef desc{};
                desc._layer       = UILayer::Overlay;
                desc._bTakesFocus = false;
                desc._bShowCursor = false;
                return sw::make_unique<DebugHUDScreen>( desc, std::move( root ), panelID, columnID );
            }

            /** @brief 개발 겹치기 층이다 — 사진 · 골든 · 에디터 UI 캡처가 읽는 목록 밖에서 그린다(`UISubsystem` 이 따로 칠하고 렌더러가 캡처 뒤에 합친다). */
            bool isDevOverlay() const override { return true; }

            void onTick( float32 deltaSeconds ) override
            {
                _writer.recordFrameSeconds( deltaSeconds );
                applyPlacement();
                _sinceRefresh += Duration::fromSeconds( deltaSeconds );
                const DebugHUDRegistrySubsystem& registry        = engine::getSubsystem<DebugHUDRegistrySubsystem>();
                const uint8                      drawMode        = readDrawMode();
                const uint32                     stateGeneration = gv_debugHUDSections.getGeneration(); // 글 사본은 바뀐 때만 — 섹션 판정(`isSectionShown`)이 읽는다
                const bool                       bListChanged    = registry.getRevision() != _seenRevision || stateGeneration != _seenStateGeneration || drawMode != _seenDrawMode;
                if ( bListChanged == false && _sinceRefresh < DebugHUDInternal::kRefreshInterval )
                    return;
                _sinceRefresh        = Duration::zero();
                _seenRevision        = registry.getRevision();
                _seenStateGeneration = stateGeneration;
                _seenDrawMode        = drawMode;
                refreshSections();
            }

            /** @brief 지금 그린 사용자 섹션 수입니다(감시 값 — 실행 상태 섹션은 세지 않는다). */
            uint32 getSectionViewCount() const
            {
                uint32 count = 0;
                for ( const SectionView& view : _listView )
                {
                    count += view._bUserSection == SW_TRUE ? 1u : 0u;
                }
                return count;
            }
            /** @brief 섹션 @p name 의 상자를 그리고 있으면 true 입니다(감시 값). */
            bool hasSectionView( string_view name ) const
            {
                return VectorUtil::containsIf( _listView, [&]( const SectionView& view )
                { return StringUtil::equals( view._name, name, TextCase::IgnoreCase ); } );
            }

        private:
            /** @struct SectionView @brief 그리는 섹션 하나입니다. 상자 위젯, 줄 수, 그래프 위젯을 가집니다. */
            struct SectionView
            {
                string   _name;
                WidgetID _box;
                WidgetID _graph; ///< 없으면 0
                uint32   _lineCount;
                uint8    _bUserSection; ///< 사용자 섹션이다(실행 상태 섹션이 아니다 — 감시 값은 이것만 센다)
            };

            /** @brief 그리기 갈래(비트 0 사용자 켜짐, 비트 1 실행 상태)입니다. 바뀌면 섹션 목록을 바로 다시 짓는다. */
            static uint8 readDrawMode()
            {
                const DebugHUDSubsystem* pHUD = DebugHUDInternal::findEngineHUD();
                if ( pHUD == nullptr )
                    return 0;
                return static_cast<uint8>( ( pHUD->isShown() ? 1u : 0u ) | ( pHUD->isRunStatusShown() ? 2u : 0u ) );
            }

            void applyPlacement()
            {
                const int32   corner  = static_cast<int32>( DebugHUDSubsystem::getCorner() );
                const float32 opacity = DebugHUDSubsystem::getOpacity();
                if ( corner == _seenCorner && opacity == _seenOpacity )
                    return;
                Widget* pPanel = getTree().findWidgetByID( _panel );
                if ( pPanel == nullptr )
                    return;
                DebugHUDInternal::applyCorner( *pPanel, static_cast<UICorner>( corner ) );
                pPanel->setOpacity( opacity );
                _seenCorner  = corner;
                _seenOpacity = opacity;
            }

            void refreshSections()
            {
                SW_PROFILE_SCOPE( "GT.DebugHUDSubsystem.Sections" );
                _listShownScratch.clear();
                const DebugHUDSubsystem* pHUD = DebugHUDInternal::findEngineHUD();
                for ( const DebugHUDSectionRegistration* pRegistration : engine::getSubsystem<DebugHUDRegistrySubsystem>().getSections() )
                {
                    if ( pHUD != nullptr && pHUD->shouldDrawSection( *pRegistration ) )
                        _listShownScratch.push_back( pRegistration );
                }
                if ( matchesShownSections() == false )
                    rebuildSectionViews();
                for ( size_t index = 0; index < _listShownScratch.size(); ++index )
                {
                    _writer.reset();
                    DebugHUDSectionLines::write( *_listShownScratch[index], _writer );
                    writeSectionView( _listView[index], *_listShownScratch[index] );
                }
                _listShownScratch.clear(); // 등록 포인터는 이 호출 안에서만 쓴다. 다음 갱신 전에 모듈이 언로드될 수 있기 때문이다
            }

            bool matchesShownSections() const
            {
                if ( _listView.size() != _listShownScratch.size() )
                    return false;
                for ( size_t index = 0; index < _listView.size(); ++index )
                {
                    if ( StringUtil::equals( _listView[index]._name, _listShownScratch[index]->_pName, TextCase::IgnoreCase ) == false )
                        return false;
                }
                return true;
            }

            void rebuildSectionViews()
            {
                PanelWidget* pColumn = castTo<PanelWidget>( getTree().findWidgetByID( _column ) );
                if ( pColumn == nullptr )
                    return;
                pColumn->clearChildren();
                _listView.clear();
                for ( const DebugHUDSectionRegistration* pRegistration : _listShownScratch )
                {
                    unique_ptr<BoxPanel> box = make_unique<BoxPanel>();
                    box->setName( hashed_string( DebugHUDInternal::makeSectionWidgetName( pRegistration->_pName ) ) );
                    box->setOrientation( UIOrientation::Vertical );
                    box->setSpacing( 2.0f );
                    (void)box->addChild( DebugHUDInternal::makeText( pRegistration->_pTitle, DebugHUDInternal::kTitleFontSize, DebugHUDInternal::kTitleColor ) );
                    _listView.push_back( SectionView{ string( pRegistration->_pName ), box->getID(), WidgetID{}, 0, static_cast<uint8>( pRegistration->isUserSection() ? SW_TRUE : SW_FALSE ) } );
                    (void)pColumn->addChild( std::move( box ) );
                }
            }

            /** @brief 상자의 자식을 이번 줄 수와 그래프 유무에 맞추고 텍스트를 씁니다(제목, 그래프, 줄 순서). */
            void writeSectionView( SectionView& view, const DebugHUDSectionRegistration& registration )
            {
                PanelWidget* pBox = castTo<PanelWidget>( getTree().findWidgetByID( view._box ) );
                if ( pBox == nullptr )
                    return;
                const bool bHasGraph = _writer.hasGraph();
                const bool bReshaped = view._lineCount != _writer.getLineCount() || view._graph.isValid() != bHasGraph;
                if ( bReshaped )
                {
                    pBox->clearChildren();
                    (void)pBox->addChild( DebugHUDInternal::makeText( registration._pTitle, DebugHUDInternal::kTitleFontSize, DebugHUDInternal::kTitleColor ) );
                    view._graph = WidgetID{};
                    if ( bHasGraph )
                    {
                        unique_ptr<DebugHUDGraphWidget> graph = make_unique<DebugHUDGraphWidget>();
                        view._graph                           = graph->getID();
                        (void)pBox->addChild( std::move( graph ) );
                    }
                    for ( uint32 index = 0; index < _writer.getLineCount(); ++index )
                    {
                        unique_ptr<BoxPanel>   row   = make_unique<BoxPanel>();
                        unique_ptr<TextWidget> label = DebugHUDInternal::makeText( {}, DebugHUDInternal::kLineFontSize, DebugHUDInternal::kLabelColor );
                        WidgetLayoutSlot       slot  = label->getLayoutSlot();
                        slot._widthOverride          = DebugHUDInternal::kLabelWidth;
                        label->setLayoutSlot( slot );
                        (void)row->addChild( std::move( label ) );
                        (void)row->addChild( DebugHUDInternal::makeText( {}, DebugHUDInternal::kLineFontSize, DebugHUDInternal::kValueColor ) );
                        (void)pBox->addChild( std::move( row ) );
                    }
                    view._lineCount = _writer.getLineCount();
                }
                if ( bHasGraph )
                {
                    // 그래프 위젯은 리플렉션 타입이 아니라 castTo 로 찾을 수 없다. 이 번호는 위에서 DebugHUDGraphWidget 으로 만든 것이다.
                    Widget* pGraph = getTree().findWidgetByID( view._graph );
                    if ( pGraph != nullptr )
                        static_cast<DebugHUDGraphWidget*>( pGraph )->setValues( _writer.getGraph(), _writer.getGraphMax() );
                }
                const uint32 firstRow = bHasGraph ? 2u : 1u;
                for ( uint32 index = 0; index < view._lineCount && firstRow + index < pBox->getChildCount(); ++index )
                {
                    PanelWidget* pRow = castTo<PanelWidget>( pBox->getChild( firstRow + index ) );
                    if ( pRow == nullptr || pRow->getChildCount() < 2 )
                        continue;
                    const DebugHUDLine& line   = _writer.getLineAt( index );
                    TextWidget*         pLabel = castTo<TextWidget>( pRow->getChild( 0 ) );
                    TextWidget*         pValue = castTo<TextWidget>( pRow->getChild( 1 ) );
                    if ( pLabel != nullptr )
                        pLabel->setText( line._label );
                    if ( pValue != nullptr )
                    {
                        pValue->setText( line._value );
                        pValue->setColor( line._style == DebugHUDLineStyle::Warning ? DebugHUDInternal::kWarningColor : DebugHUDInternal::kValueColor );
                    }
                }
            }

        private:
            DebugHUDSectionWriter                      _writer;
            vector<SectionView>                        _listView;
            vector<const DebugHUDSectionRegistration*> _listShownScratch; ///< 이번 갱신에서 켜진 섹션입니다(호출 안에서만 쓰며, 모듈이 언로드되면 빠집니다).
            uint64                                     _seenRevision;     ///< 마지막으로 본 레지스트리 버전입니다.
            WidgetID                                   _panel;
            WidgetID                                   _column;
            Duration                                   _sinceRefresh;
            float32                                    _seenOpacity;
            int32                                      _seenCorner;
            uint32                                     _seenStateGeneration; ///< 마지막으로 본 `gv_debugHUDSections` 의 세대
            uint8                                      _seenDrawMode;        ///< 마지막으로 본 `readDrawMode`
        };

        /**
         * @class DebugHUDWindowScreen
         * @brief 설정 창입니다(문서 `engine/ui/debughud.ui.xml`). 표시, 모서리, 불투명도는 문서의 설정 바인딩이 처리하고, 섹션 체크 상자는 이 클래스가 레지스트리에서 만듭니다.
         * @details 체크 상자를 사용자가 바꾸면 `DebugHUDSubsystem::setSectionShown` 으로 쓰고, 명령이나 다른 곳에서 설정이 바뀌면 체크 상자를 따라 맞춥니다.
         */
        class DebugHUDWindowScreen final : public UIScreen
        {
        public:
            DebugHUDWindowScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
                : UIScreen{ desc, std::move( root ) }
                , _listSectionName{}
                , _listCheckBox{}
                , _listLastChecked{}
                , _seenRevision{ constant::invalid_index::kUint64 }
            {
            }

            void onTick( float32 deltaSeconds ) override
            {
                (void)deltaSeconds;
                const DebugHUDRegistrySubsystem& registry = engine::getSubsystem<DebugHUDRegistrySubsystem>();
                if ( registry.getRevision() != _seenRevision )
                    rebuildCheckBoxes();
                DebugHUDSubsystem* pHUD = DebugHUDInternal::findEngineHUD();
                for ( size_t index = 0; index < _listSectionName.size(); ++index )
                {
                    const DebugHUDSectionRegistration* pRegistration = registry.findSection( _listSectionName[index] );
                    CheckBoxWidget*                    pCheckBox     = castTo<CheckBoxWidget>( getTree().findWidgetByID( _listCheckBox[index] ) );
                    if ( pRegistration == nullptr || pCheckBox == nullptr )
                        continue;
                    const bool bChecked = pCheckBox->isChecked();
                    if ( bChecked != ( _listLastChecked[index] == SW_TRUE ) && pHUD != nullptr )
                        (void)pHUD->setSectionShown( _listSectionName[index], bChecked ); // 이름은 방금 레지스트리에서 찾은 것이다
                    else
                        pCheckBox->setChecked( DebugHUDSubsystem::isSectionShown( *pRegistration ) );
                    _listLastChecked[index] = pCheckBox->isChecked() ? SW_TRUE : SW_FALSE;
                }
            }

            bool onCommand( const hashed_string& command, Widget& source ) override
            {
                if ( command == hashed_string( "Close" ) )
                {
                    close();
                    return true;
                }
                return UIScreen::onCommand( command, source );
            }

            void onTreeRebuilt() override { _seenRevision = constant::invalid_index::kUint64; }

        private:
            void rebuildCheckBoxes()
            {
                const DebugHUDRegistrySubsystem& registry = engine::getSubsystem<DebugHUDRegistrySubsystem>();
                _seenRevision                             = registry.getRevision();
                _listSectionName.clear();
                _listCheckBox.clear();
                _listLastChecked.clear();
                PanelWidget* pSections = getTree().findWidget<PanelWidget>( hashed_string( "Sections" ) );
                if ( pSections == nullptr )
                    return;
                pSections->clearChildren();
                for ( const DebugHUDSectionRegistration* pRegistration : registry.getSections() )
                {
                    if ( pRegistration->isUserSection() == false )
                        continue; // 실행이 켜는 섹션 — 체크 상자로 켜고 끄지 않는다
                    unique_ptr<CheckBoxWidget> checkBox = make_unique<CheckBoxWidget>();
                    checkBox->setName( hashed_string( DebugHUDInternal::makeSectionWidgetName( pRegistration->_pName ) ) );
                    const bool bShown = DebugHUDSubsystem::isSectionShown( *pRegistration );
                    checkBox->setChecked( bShown );
                    fixed_string<constant::buffer::kMax256> label;
                    label.assignFormatTruncated( "%#  -  %#", pRegistration->_pName, pRegistration->_pTitle );
                    (void)checkBox->addChild( DebugHUDInternal::makeText( label.view(), DebugHUDInternal::kLineFontSize + 2.0f, DebugHUDInternal::kValueColor ) );
                    _listSectionName.push_back( string( pRegistration->_pName ) );
                    _listCheckBox.push_back( checkBox->getID() );
                    _listLastChecked.push_back( bShown ? SW_TRUE : SW_FALSE );
                    (void)pSections->addChild( std::move( checkBox ) );
                }
            }

        private:
            vector<string>   _listSectionName;
            vector<WidgetID> _listCheckBox;
            vector<uint8>    _listLastChecked; ///< 지난 틱의 체크 상태입니다. 다르면 사용자가 바꾼 것입니다.
            uint64           _seenRevision;
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_DEV_COMMAND( debugHUD, "hud", "hud [on|off|list|window] | hud <section> [on|off] | hud corner <topLeft|topRight|bottomLeft|bottomRight> | hud opacity <0.2..1>",
                    "Show or hide the debug HUD and its sections (Ctrl+F3 toggles it)", &DebugHUDInternal::runCommand );

    SW_AUTOMATION_WATCH( debugHUDShown, "DebugHUDSubsystem.Shown", "1 while the debug HUD screen is open", &DebugHUDInternal::readShown, Simulation );
    SW_AUTOMATION_WATCH( debugHUDWindowOpen, "DebugHUDSubsystem.WindowOpen", "1 while the debug HUD settings window is open", &DebugHUDInternal::readWindowOpen, Simulation );
    SW_AUTOMATION_WATCH( debugHUDCorner, "DebugHUDSubsystem.Corner", "UICorner name of the corner the HUD panel was laid out in",
                         &DebugHUDInternal::readCorner, Simulation );
    SW_AUTOMATION_WATCH( debugHUDSectionCount, "DebugHUDSubsystem.SectionCount", "Sections the debug HUD screen draws right now", &DebugHUDInternal::readSectionCount, Simulation );
    SW_AUTOMATION_WATCH( debugHUDSectionShown, "DebugHUDSubsystem.SectionShown", "1 while the debug HUD draws the section named by gv_debugHUDWatchSection",
                         &DebugHUDInternal::readSectionShown, Simulation );
} // namespace sw

namespace sw
{
    DebugHUDSubsystem::DebugHUDSubsystem( UISubsystem& ui, UserSettingsSubsystem* pSettings )
        : _pUI{ &ui }
        , _pSettings{ pSettings }
        , _toggleAction{ kToggleActionName }
        , _screen{}
        , _window{}
        , _seenSectionRevision{ ~uint64{ 0 } }
        , _listShownSection{}
        , _listHiddenSection{}
        , _profilerRequest{}
        , _seenSectionStateGeneration{ 0 }
        , _bSectionsNeedProfiler{ SW_FALSE }
        , _bRunVisibilityRead{ SW_FALSE }
        , _bOffScreenRun{ SW_FALSE }
        , _bSectionsDrawn{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    DebugHUDSubsystem::~DebugHUDSubsystem()
    {
        shutdown();
    }

    span<const utf8* const> DebugHUDSubsystem::getSubsystemDependencies() const
    {
        // UI 화면을 열고 설정을 쓴다 — 둘보다 먼저 내려가야 화면을 닫을 수 있다.
        static constexpr const utf8* kArrDependency[] = { UISubsystem::kSubsystemName, UserSettingsSubsystem::kSubsystemName };
        return kArrDependency;
    }

    void DebugHUDSubsystem::shutdown()
    {
        _screen.reset();
        _window.reset();
        if ( _profilerRequest.isHeld() && engine::isEveryEngineSubsystemBound() )
            _profilerRequest.set( engine::getSubsystem<FrameProfilerSubsystem>(), false );
        _profilerRequest = FrameProfilerEnableRequest{}; // 엔진이 먼저 내려갔으면 프로파일러도 없다
        _pUI             = nullptr;
        _pSettings       = nullptr;
    }

    void DebugHUDSubsystem::update( const InputMap* pShellMap )
    {
        SW_PROFILE_SCOPE( "GT.DebugHUDSubsystem" ); // 꺼진 상태의 비용을 측정하는 구간이다(검증과 측정 2절). 섹션 본문은 GT.DebugHUDSubsystem.Sections 에서 측정한다
        if ( _pUI == nullptr )
            return;
        if ( pShellMap != nullptr && pShellMap->wasActionTriggered( _toggleAction ) )
            setShown( isShown() == false );
        readRunVisibility();
        const bool bScreenOpen = _screen.isHeld();
        const bool bShowScreen = isShown() || isRunStatusShown(); // 실행 상태만으로 띄운 화면은 사용자 설정에 쓰지 않는다
        if ( bShowScreen != bScreenOpen )
            syncScreen( bShowScreen );
        if ( _screen.isHeld() || _profilerRequest.isHeld() )
            syncFrameProfiler();
        drawSections();
        // 창이 닫혔다(닫기 단추나 뒤로 가기). 창의 설정 바인딩이 넣은 보류 값을 확정해 사용자 파일에 남긴다.
        if ( _window.isHeld() && _window.find() == nullptr )
        {
            _window.reset();
            if ( _pSettings != nullptr && _pSettings->hasPendingChanges() )
                (void)_pSettings->applyPending(); // 결과의 저장 실패는 매니저가 로그에 남긴다
        }
    }

    bool DebugHUDSubsystem::isShown() const
    {
        return gv_debugHUD;
    }

    void DebugHUDSubsystem::setShown( bool bShown )
    {
        writeSetting( DebugHUDInternal::getShownSettingID(), "gv_debugHUD", bShown ? "true" : "false" );
    }

    bool DebugHUDSubsystem::isRunStatusShown() const
    {
        if ( gv_debugHUDScenario == false || _bOffScreenRun == SW_TRUE )
            return false;                                                                       // 꺼 두었거나 보는 사람이 없는 무인 실행이다
        const IAutomationRuntime* const pRuntime = engine::findSubsystem<IAutomationRuntime>(); // 실행기를 짓지 않은 구성은 없다
        return pRuntime != nullptr && pRuntime->findRunStatus() != nullptr;
    }

    bool DebugHUDSubsystem::shouldDrawSection( const DebugHUDSectionRegistration& registration ) const
    {
        if ( registration.isUserSection() == false )
            return isRunStatusShown();
        return isShown() && isSectionShown( registration );
    }

    void DebugHUDSubsystem::readRunVisibility()
    {
        if ( _bRunVisibilityRead == SW_TRUE )
            return;
        // 명령줄 · 환경 변수(`SW_SHOW_WINDOWS`)는 실행 동안 바뀌지 않는다 — 한 번만 읽는다. 명령줄 서비스가 없는 호스트는 창도 없다.
        const CommandLine* const pCommandLine = engine::findSubsystem<CommandLine>();
        _bOffScreenRun                        = pCommandLine == nullptr || MainWindowSubsystem::shouldRenderOffScreen( *pCommandLine ) ? SW_TRUE : SW_FALSE;
        _bRunVisibilityRead                   = SW_TRUE;
    }

    bool DebugHUDSubsystem::isSectionShown( const DebugHUDSectionRegistration& registration )
    {
        return DebugHUDSectionState::isSectionShown( gv_debugHUDSections.get(), registration );
    }

    bool DebugHUDSubsystem::setSectionShown( string_view name, bool bShown )
    {
        const DebugHUDSectionRegistration* pRegistration = engine::getSubsystem<DebugHUDRegistrySubsystem>().findSection( name );
        if ( pRegistration == nullptr || pRegistration->isUserSection() == false )
            return false;
        const bool   bDefaultShown = ( pRegistration->_flags & DebugHUDSectionFlag::kDefaultOn ) != 0;
        const string stateText     = DebugHUDSectionState::makeStateText( gv_debugHUDSections.get(), pRegistration->_pName, bShown, bDefaultShown );
        writeSetting( DebugHUDInternal::getSectionsSettingID(), "gv_debugHUDSections", stateText );
        return true;
    }

    uint32 DebugHUDSubsystem::getShownSectionCount()
    {
        uint32 count = 0;
        for ( const DebugHUDSectionRegistration* pRegistration : engine::getSubsystem<DebugHUDRegistrySubsystem>().getSections() )
        {
            if ( pRegistration->isUserSection() && isSectionShown( *pRegistration ) )
                ++count;
        }
        return count;
    }

    UICorner DebugHUDSubsystem::getCorner()
    {
        return DebugHUDInternal::clampCorner( gv_debugHUDCorner );
    }

    void DebugHUDSubsystem::setCorner( UICorner corner )
    {
        writeSetting( DebugHUDInternal::getCornerSettingID(), "gv_debugHUDCorner", getCornerName( corner ) );
    }

    float32 DebugHUDSubsystem::getOpacity()
    {
        return gv_debugHUDOpacity; // 범위는 정의가 지킨다(`SW_TEST_GLOBAL_VARIABLE_RANGE`)
    }

    void DebugHUDSubsystem::setOpacity( float32 opacity )
    {
        const float32 clamped = MathUtil::clamp( opacity, kMinOpacity, kMaxOpacity );
        writeSetting( DebugHUDInternal::getOpacitySettingID(), "gv_debugHUDOpacity", DebugHUDInternal::makeFloatText( clamped ) );
    }

    bool DebugHUDSubsystem::openWindow()
    {
        if ( _pUI == nullptr )
            return false;
        if ( isWindowOpen() )
            return true;
        _window = UIOwnedScreen( *_pUI, _pUI->openScreen<DebugHUDWindowScreen>( _pUI->getEngineDocuments()._debugHUD ) );
        return _window.isHeld();
    }

    void DebugHUDSubsystem::closeWindow()
    {
        if ( UIScreen* const pWindow = _window.find() )
            pWindow->close(); // 다음 갱신이 닫힌 것을 보고 보류 값을 확정한다
    }

    bool DebugHUDSubsystem::isWindowOpen() const
    {
        return _window.find() != nullptr;
    }

    bool DebugHUDSubsystem::isScreenOpen() const
    {
        return _screen.find() != nullptr;
    }

    uint32 DebugHUDSubsystem::getDrawnSectionCount() const
    {
        // 이 번호의 화면은 `syncScreen` 이 DebugHUDScreen 으로 만든 것이다(코드 화면이라 castTo 로 찾을 타입 정보가 없다).
        const UIScreen* pScreen = _screen.find();
        return pScreen != nullptr ? static_cast<const DebugHUDScreen*>( pScreen )->getSectionViewCount() : 0;
    }

    bool DebugHUDSubsystem::isSectionDrawn( string_view name ) const
    {
        const UIScreen* pScreen = _screen.find();
        return pScreen != nullptr && static_cast<const DebugHUDScreen*>( pScreen )->hasSectionView( name );
    }

    bool DebugHUDSubsystem::tryGetArrangedCorner( UICorner& outCorner ) const
    {
        if ( isScreenOpen() == false )
            return false;
        const UIScreen* pScreen           = _screen.find();
        const Widget*   pPanel            = pScreen->getTree().findWidget<Widget>( hashed_string( kPanelName ) );
        const float2&   size              = _pUI->getViewport()._size;
        const bool      bPanelUnavailable = pPanel == nullptr || pPanel->getGeometry()._size._x <= 0.0f || size._x <= 0.0f;
        if ( bPanelUnavailable )
            return false;
        const WidgetGeometry& geometry = pPanel->getGeometry();
        const float2          center{ geometry._position._x + geometry._size._x * 0.5f, geometry._position._y + geometry._size._y * 0.5f };
        const bool            bRight  = center._x > size._x * 0.5f;
        const bool            bBottom = center._y > size._y * 0.5f;
        outCorner                     = static_cast<UICorner>( ( bBottom ? 2 : 0 ) + ( bRight ? 1 : 0 ) );
        return true;
    }

    bool DebugHUDSubsystem::tryParseCorner( string_view text, UICorner& outCorner )
    {
        for ( uint32 index = 0; index < kEnumCount<UICorner>; ++index )
        {
            const bool bDigit = text.size() == 1 && text[0] == static_cast<utf8>( '0' + index );
            if ( bDigit || StringUtil::equals( text, DebugHUDInternal::kArrCornerName[static_cast<UICorner>( index )], TextCase::IgnoreCase ) )
            {
                outCorner = static_cast<UICorner>( index );
                return true;
            }
        }
        return false;
    }

    const utf8* DebugHUDSubsystem::getCornerName( UICorner corner )
    {
        const uint32 index = static_cast<uint32>( DebugHUDInternal::clampCorner( static_cast<int32>( corner ) ) );
        return DebugHUDInternal::kArrCornerName[static_cast<UICorner>( index )];
    }

    void DebugHUDSubsystem::writeSetting( const hashed_string& settingID, const utf8* pVariableName, string_view value )
    {
        if ( _pSettings != nullptr && _pSettings->findSetting( settingID ) != nullptr )
        {
            // 이 설정 하나만 확정한다 — 옵션 메뉴가 보류한 다른 값을 HUD 단축키가 확정하지 않는다. 범위 밖이면 매니저가 보정해서 받는다.
            (void)_pSettings->applyValue( settingID, value );
            return;
        }
        GlobalVariableInfo* pVariable = engine::getSubsystem<GlobalVariableManager>().findVariable( pVariableName );
        if ( pVariable == nullptr || pVariable->setValueFromString( value ) == false )
            SW_LOG_WARNING_ID( "DebugHUDSubsystem.DebugHUDCouldNot", "Debug HUD could not write %# = '%#'", pVariableName, value );
    }

    void DebugHUDSubsystem::syncScreen( bool bShowScreen )
    {
        if ( bShowScreen )
        {
            _screen = UIOwnedScreen( *_pUI, _pUI->pushScreen( DebugHUDScreen::create() ) );
            return;
        }
        _screen.reset();
    }

    void DebugHUDSubsystem::refreshSectionCache()
    {
        // HUD 가 떠 있으면 프레임마다 온다. 섹션 목록 복사(할당)는 레지스트리 판 번호나 켜짐 글이 바뀐 프레임에만 한다.
        // 잠금 안에서 콜백을 부르는 순회는 섹션 쪽이 레지스트리를 다시 부르면 교착하므로 쓰지 않는다.
        const DebugHUDRegistrySubsystem& registry        = engine::getSubsystem<DebugHUDRegistrySubsystem>();
        const uint64                     revision        = registry.getRevision();
        const uint32                     stateGeneration = gv_debugHUDSections.getGeneration();
        if ( revision == _seenSectionRevision && stateGeneration == _seenSectionStateGeneration )
            return;
        _listShownSection.clear();
        _listHiddenSection.clear();
        bool bNeedsProfiler = false;
        for ( const DebugHUDSectionRegistration* pRegistration : registry.getSections() )
        {
            if ( pRegistration->isUserSection() == false )
                continue;
            if ( isSectionShown( *pRegistration ) )
            {
                _listShownSection.push_back( pRegistration );
                bNeedsProfiler = bNeedsProfiler || pRegistration->hasFlag( DebugHUDSectionFlag::kUsesFrameProfiler );
            }
            else if ( pRegistration->hasFlag( DebugHUDSectionFlag::kDrawsWhileHidden ) )
            {
                _listHiddenSection.push_back( pRegistration );
            }
        }
        _bSectionsNeedProfiler      = bNeedsProfiler ? SW_TRUE : SW_FALSE;
        _seenSectionRevision        = revision;
        _seenSectionStateGeneration = stateGeneration;
    }

    void DebugHUDSubsystem::drawSections()
    {
        const bool bShown = isShown();
        if ( bShown == false && _bSectionsDrawn == SW_FALSE )
            return;
        SceneSubsystem* const          pSceneManager  = engine::findSubsystem<SceneSubsystem>();
        Scene* const                   pScene         = pSceneManager != nullptr ? pSceneManager->getActiveScene() : nullptr;
        DebugDrawQueueSubsystem* const pQueue         = engine::findSubsystem<DebugDrawQueueSubsystem>();
        const bool                     bNothingToDraw = pScene == nullptr || pScene->getObjectManager() == nullptr || pQueue == nullptr;
        _bSectionsDrawn                               = bShown && bNothingToDraw == false ? SW_TRUE : SW_FALSE;
        if ( bNothingToDraw )
            return;
        refreshSectionCache();
        const VisualLoggerSubsystem& visualLogger = engine::getSubsystem<VisualLoggerSubsystem>();
        for ( const DebugHUDSectionRegistration* pSection : _listShownSection )
        {
            const bool bDrawsNow = bShown || pSection->hasFlag( DebugHUDSectionFlag::kDrawsWhileHidden );
            if ( pSection->_pDrawFunc != nullptr && bDrawsNow )
                pSection->_pDrawFunc( DebugHUDSectionDraw{ *pScene, pQueue->getEngineView(), bShown } );
            if ( bShown && visualLogger.isEnabled() )
                (void)visualLogger.replayFrame( *pQueue, pScene->getObjectManager()->getWorldOrigin(), visualLogger.getFrame(), 0, hashed_string( pSection->_pName ) );
        }
        for ( const DebugHUDSectionRegistration* pSection : _listHiddenSection )
        {
            if ( pSection->_pDrawFunc != nullptr )
                pSection->_pDrawFunc( DebugHUDSectionDraw{ *pScene, pQueue->getEngineView(), false } );
        }
    }

    void DebugHUDSubsystem::syncFrameProfiler()
    {
        if ( _screen.isHeld() )
            refreshSectionCache();
        // 실행 상태만으로 띄운 화면(사용자 HUD 꺼짐)은 프로파일러를 켜지 않는다 — 보이는 실행과 숨김 실행의 프로파일러 상태가 같다.
        const bool bNeedsProfiler = _screen.isHeld() && isShown() && _bSectionsNeedProfiler == SW_TRUE;
        _profilerRequest.set( engine::getSubsystem<FrameProfilerSubsystem>(), bNeedsProfiler );
    }
} // namespace sw
