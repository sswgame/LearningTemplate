#include "pch.h"

#include "Editor/Common/GUI/EditorChrome.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/formatString.h"

#include "Editor/Common/GUI/Panel/EditorDockLayout.h"
#include "Editor/Common/GUI/Panel/Model/EditorPanelTitles.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorChromeInternal
        {
            static constexpr float32 kMaxPanelViewportRatio = 0.9f; ///< 처음 여는 떠 있는 창이 주 뷰포트 작업 영역에서 차지할 수 있는 최대 비율

            static ImGuiWindowFlags toImGuiPanelFlags( EditorPanelFlags flags )
            {
                ImGuiWindowFlags imguiFlags = 0;
                if ( ( flags & EditorPanelFlags::NoCollapse ) != EditorPanelFlags::None )
                    imguiFlags |= ImGuiWindowFlags_NoCollapse;
                if ( ( flags & EditorPanelFlags::MenuBar ) != EditorPanelFlags::None )
                    imguiFlags |= ImGuiWindowFlags_MenuBar;
                if ( ( flags & EditorPanelFlags::NoScrollbar ) != EditorPanelFlags::None )
                    imguiFlags |= ImGuiWindowFlags_NoScrollbar;
                if ( ( flags & EditorPanelFlags::UnsavedDocument ) != EditorPanelFlags::None )
                    imguiFlags |= ImGuiWindowFlags_UnsavedDocument;
                return imguiFlags;
            }

            static ImGuiWindowFlags toImGuiOverlayFlags( EditorOverlayFlags flags )
            {
                ImGuiWindowFlags imguiFlags = 0;
                if ( ( flags & EditorOverlayFlags::NoTitleBar ) != EditorOverlayFlags::None )
                    imguiFlags |= ImGuiWindowFlags_NoTitleBar;
                if ( ( flags & EditorOverlayFlags::NoResize ) != EditorOverlayFlags::None )
                    imguiFlags |= ImGuiWindowFlags_NoResize;
                if ( ( flags & EditorOverlayFlags::NoMove ) != EditorOverlayFlags::None )
                    imguiFlags |= ImGuiWindowFlags_NoMove;
                if ( ( flags & EditorOverlayFlags::NoInputs ) != EditorOverlayFlags::None )
                    imguiFlags |= ImGuiWindowFlags_NoInputs;
                if ( ( flags & EditorOverlayFlags::NoNav ) != EditorOverlayFlags::None )
                    imguiFlags |= ImGuiWindowFlags_NoNav;
                if ( ( flags & EditorOverlayFlags::AutoResize ) != EditorOverlayFlags::None )
                    imguiFlags |= ImGuiWindowFlags_AlwaysAutoResize;
                if ( ( flags & EditorOverlayFlags::NoFocusOnAppearing ) != EditorOverlayFlags::None )
                    imguiFlags |= ImGuiWindowFlags_NoFocusOnAppearing;
                if ( ( flags & EditorOverlayFlags::NoSavedSettings ) != EditorOverlayFlags::None )
                    imguiFlags |= ImGuiWindowFlags_NoSavedSettings;
                if ( ( flags & EditorOverlayFlags::NoDecoration ) != EditorOverlayFlags::None )
                    imguiFlags |= ImGuiWindowFlags_NoDecoration;
                return imguiFlags;
            }

            /**
             * @brief 창의 X 단추를 시나리오가 누를 수 있게 `panel.close.<제목>` 으로 남긴다(ImGui 가 단추를 그린 위치와 같은 식으로 구한다).
             * @details 떠 있는 창은 제목 표시줄 오른쪽 끝, 도킹된 창은 보이는 탭의 오른쪽 끝이다. 안 보이는 탭과 접힌 창은 남기지 않는다.
             */
            static void recordCloseButton( const utf8* pTitle, const bool* pOpen )
            {
                const ImGuiWindow* pWindow   = ImGui::GetCurrentWindow();
                const bool         bDocked   = pWindow->DockIsActive;
                const bool         bNoButton = pOpen == nullptr || pWindow->Collapsed || ( bDocked && pWindow->DockTabIsVisible == false );
                if ( bNoButton || EditorAutomationMarks::isEnabled() == false )
                    return;
                const ImVec2                             padding = ImGui::GetStyle().FramePadding;
                const float32                            size    = ImGui::GetFontSize();
                const ImRect                             strip   = bDocked ? pWindow->DC.DockTabItemRect : pWindow->TitleBarRect();
                const float32                            left    = bDocked ? ImMax( strip.Min.x, strip.Max.x - padding.x * 2.0f - size ) : strip.Max.x - padding.x - size;
                const float32                            top     = strip.Min.y + padding.y;
                StringBuilder<constant::buffer::kMax256> closeMark;
                closeMark.appendFormat( "panel.close.%#", pTitle );
                EditorAutomationMarks::recordRect( closeMark.c_str(), float2{ left, top }, float2{ left + size, top + size } );
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    EditorFloatingBarDesc::EditorFloatingBarDesc()
        : _pID{ "##FloatingBar" }
        , _anchorPosition{ 0.0f, 0.0f }
        , _pivot{ 0.5f, 0.0f }
        , _maxWidth{ EditorWidth::inherit() }
        , _flags{ EditorFloatingBarFlags::AutoResize | EditorFloatingBarFlags::NoMove |
                  EditorFloatingBarFlags::PassThroughWhenDisabled }
        , _bEnabled{ SW_TRUE }
    {
    }

    EditorChromeScope::EditorChromeScope( EditorChromeScope&& other ) noexcept
        : _kind( other._kind )
        , _styleColorCount( other._styleColorCount )
        , _styleVarCount( other._styleVarCount )
        , _bVisible( other._bVisible )
        , _bDisabled( other._bDisabled )
        , _indent( other._indent )
    {
        // 옮겨 간 쪽만 닫는다
        other._kind            = Kind::None;
        other._styleColorCount = 0;
        other._styleVarCount   = 0;
        other._bDisabled       = SW_FALSE;
    }

    EditorChromeScope EditorChrome::beginPanel( const utf8* pTitle, bool* pOpen, EditorPanelFlags flags )
    {
        if ( pTitle == nullptr )
            return EditorChromeScope{ EditorChromeScope::Kind::None, false };

        // 진단 스위치가 켜지면 저장된 레이아웃 없이 전부 떠 있는 창이 된다. ImGui 기본 크기는
        // 내용에 비해 작아 내부 Child 가 한 줄 높이로 눌리고, 그러면 덤프가 "내용 없음" 으로 읽는다.
        // 측정하는 것이 목적이므로 첫 사용에 넉넉한 크기를 준다(사용자가 줄이면 그대로 따른다).
        if ( EditorDockLayout::isOpeningAllPanels() )
            setNextWindowExtent( EditorTextExtent::ofText( 120.0f, 32.0f ), EditorSizeCond::FirstUse );

        bool bVisible = false;
        {
            // 여백 0 은 창 하나에만 건다 — `Begin` 바로 뒤에 범위가 끝난다
            EditorStyleScope noPadding;
            if ( ( flags & EditorPanelFlags::NoPadding ) != EditorPanelFlags::None )
                noPadding.push( EditorStyleVar{ ImGuiStyleVar_WindowPadding, EditorPx{ 0.0f }, EditorPx{ 0.0f } } );
            // 창 이름은 "보이는 이름###제목" — 탭은 지금 언어로 보이고 ID(도킹 · 포커스 · 테스트가 찾는 이름)는 제목으로 고정이다.
            bVisible = ImGui::Begin( EditorPanelTitles::makeWindowName( pTitle ).c_str(), pOpen, EditorChromeInternal::toImGuiPanelFlags( flags ) );
        }
        EditorChromeInternal::recordCloseButton( pTitle, pOpen );
        return EditorChromeScope{ EditorChromeScope::Kind::Window, bVisible };
    }

    uint32 EditorChrome::getCurrentWindowID()
    {
        return static_cast<uint32>( ImGui::GetCurrentWindowRead()->ID );
    }

    uint32 EditorChrome::findFocusedRootWindowID()
    {
        const ImGuiContext* const pContext = ImGui::GetCurrentContext();
        if ( pContext == nullptr || pContext->NavWindow == nullptr )
            return 0;
        return static_cast<uint32>( pContext->NavWindow->RootWindow->ID ); // 도킹된 창의 뿌리는 그 창이다(도크 노드를 넘지 않는다) — `IsWindowFocused( RootAndChildWindows )` 와 같은 판정
    }

    EditorWidth EditorWidth::px( const EditorPx& width )
    {
        return EditorWidth{ Kind::Screen, width.toScreen() };
    }

    EditorWidth EditorWidth::em( float32 em )
    {
        return EditorWidth{ Kind::Screen, EditorChrome::measureEm( em ) };
    }

    float32 EditorWidth::toImGui() const
    {
        switch ( _kind )
        {
            case Kind::Inherit:
                return 0.0f;
            case Kind::FillLeaving:
                return _value > 0.0f ? -_value : -FLT_MIN; // ImGui 의 음수 크기는 끝에서 그만큼 남긴다(-FLT_MIN 은 끝까지)
            case Kind::Columns:
                return EditorChrome::measureColumns( _value );
            case Kind::Screen:
                return _value;
        }
        return 0.0f;
    }

    float32 EditorWidth::computeScreen() const
    {
        const float32 width = toImGui();
        return width > 0.0f ? width : MathUtil::max( ImGui::GetContentRegionAvail().x + width, 0.0f ); // 0 · 음수는 ImGui 규칙대로 남은 폭에서 그만큼 뺀다
    }

    void EditorWidth::applyToNextItem() const
    {
        if ( _kind != Kind::Inherit )
            ImGui::SetNextItemWidth( toImGui() );
    }

    EditorHeight EditorHeight::px( const EditorPx& height )
    {
        return EditorHeight{ Kind::Screen, height.toScreen() };
    }

    float32 EditorHeight::toImGui() const
    {
        switch ( _kind )
        {
            case Kind::Inherit:
                return 0.0f;
            case Kind::FillLeaving:
                return _value > 0.0f ? -_value : -FLT_MIN;
            case Kind::Lines:
                return _value * ImGui::GetTextLineHeightWithSpacing();
            case Kind::Screen:
                return _value;
        }
        return 0.0f;
    }

    ImVec2 EditorSize::toImGui() const
    {
        return ImVec2{ _width.toImGui(), _height.toImGui() };
    }

    EditorSize EditorSize::measured( const ImVec2& screenSize )
    {
        return measured( screenSize.x, screenSize.y );
    }

    float2 EditorChrome::resolveTextExtent( const EditorTextExtent& extent )
    {
        // 글자 크기는 `measureTextExtent` 하나가 잰다. 창 크기라 음수(채우기)는 0 으로 두고, 작은 창(960×540 · 배율 1.5)에서도 닫기 단추가 화면 안에 남게 작업 영역의 90 % 로 자른다.
        const ImVec2 measured = measureTextExtent( extent );
        float32      width    = MathUtil::max( measured.x, 0.0f );
        float32      height   = MathUtil::max( measured.y, 0.0f );
        if ( const ImGuiViewport* pViewport = ImGui::GetMainViewport() )
        {
            width  = MathUtil::min( width, pViewport->WorkSize.x * EditorChromeInternal::kMaxPanelViewportRatio );
            height = MathUtil::min( height, pViewport->WorkSize.y * EditorChromeInternal::kMaxPanelViewportRatio );
        }
        return float2{ width, height };
    }

    void EditorChrome::setNextItemWidthColumns( float32 columns )
    {
        ImGui::SetNextItemWidth( measureColumns( columns ) );
    }

    void EditorChrome::alignNextRight( float32 itemWidth )
    {
        ImGui::SetCursorPosX( ImGui::GetCursorPosX() + MathUtil::max( 0.0f, ImGui::GetContentRegionAvail().x - itemWidth ) );
    }

    float32 EditorChrome::measureColumns( float32 columns )
    {
        return columns * ImGui::CalcTextSize( "0" ).x;
    }

    float32 EditorChrome::measureEm( float32 em )
    {
        return em * ImGui::GetFontSize();
    }

    float32 EditorChrome::measureStepperInput( float32 digitColumns )
    {
        const ImGuiStyle& style = ImGui::GetStyle();
        return measureColumns( digitColumns ) + style.FramePadding.x * 2.0f + 2.0f * ( ImGui::GetFrameHeight() + style.ItemInnerSpacing.x );
    }

    float32 EditorChrome::measureSmallButton( const utf8* pLabel )
    {
        return ImGui::CalcTextSize( pLabel, nullptr, true ).x + ImGui::GetStyle().FramePadding.x * 2.0f; // "##" 뒤 글자는 그려지지 않는다
    }

    float32 EditorChrome::measureArrowButton()
    {
        return ImGui::GetFrameHeight();
    }

    float32 EditorChrome::measureCheckbox( const utf8* pLabel )
    {
        const float32 textWidth = ImGui::CalcTextSize( pLabel, nullptr, true ).x; // "##" 뒤 글자는 그려지지 않는다
        return ImGui::GetFrameHeight() + ( textWidth > 0.0f ? ImGui::GetStyle().ItemInnerSpacing.x + textWidth : 0.0f );
    }

    void EditorChrome::sameLineIfFits( float32 itemWidth )
    {
        // 칸 폭을 정확히 채우게 짠 줄(에셋 칸의 입력란 + 단추 셋)은 마지막 단추가 남은 폭과 같다 — 부동소수 오차로 한 줄 아래로 꺾이면 행 높이가 변해 스크롤 막대가 깜박였다.
        constexpr float32 kFitTolerance = 0.5f;
        if ( itemWidth <= getRemainingLineWidth() + kFitTolerance )
            ImGui::SameLine();
    }

    float32 EditorChrome::getRemainingLineWidth()
    {
        // 오른쪽 끝은 지금 칸의 작업 영역이다(표 칸 · 스크롤 막대를 이미 뺀다). 창 폭으로 재면 막대가 있을 때만 여유가 생겨 막대 유무에 따라 줄 꺾임이 갈렸다.
        return ImGui::GetCurrentWindowRead()->WorkRect.Max.x - ( ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x );
    }

    void EditorChrome::setNextWindowExtent( const EditorTextExtent& extent, EditorSizeCond cond )
    {
        ImGuiCond imguiCond = ImGuiCond_Always;
        switch ( cond )
        {
            case EditorSizeCond::Always:
            {
                imguiCond = ImGuiCond_Always;
                break;
            }
            case EditorSizeCond::Appearing:
            {
                imguiCond = ImGuiCond_Appearing;
                break;
            }
            case EditorSizeCond::FirstUse:
            {
                imguiCond = ImGuiCond_FirstUseEver;
                break;
            }
        }
        const float2 size = resolveTextExtent( extent );
        ImGui::SetNextWindowSize( ImVec2{ size._x, size._y }, imguiCond );
    }

    ImVec2 EditorChrome::measureTextExtent( const EditorTextExtent& extent )
    {
        // 글자 너비 · 줄 높이는 글꼴(UI 배율 포함)에서 오므로 배율을 따로 곱하지 않는다.
        const float32 width  = extent._columns != 0.0f ? extent._columns * ImGui::CalcTextSize( "0" ).x : 0.0f;
        const float32 height = extent._lines != 0.0f ? extent._lines * ImGui::GetTextLineHeightWithSpacing() : 0.0f;
        return ImVec2{ width, height };
    }

    void EditorChrome::setNextPanelSize( const EditorTextExtent& extent )
    {
        if ( extent._columns <= 0.0f || extent._lines <= 0.0f )
            return;
        const float2         size      = resolveTextExtent( extent );
        const ImGuiViewport* pViewport = ImGui::GetMainViewport();
        ImVec2               windowSize{ size._x, size._y };
        if ( pViewport != nullptr )
        {
            // 처음 여는 떠 있는 창은 주 뷰포트 가운데에 연다. 위치를 정하지 않으면 모두 왼쪽 위에 열려 Hierarchy 를 덮는다. 도킹된 창에는 둘 다 걸리지 않는다.
            const ImVec2 center{ pViewport->WorkPos.x + pViewport->WorkSize.x * 0.5f, pViewport->WorkPos.y + pViewport->WorkSize.y * 0.5f };
            ImGui::SetNextWindowPos( center, ImGuiCond_FirstUseEver, ImVec2{ 0.5f, 0.5f } );
        }
        ImGui::SetNextWindowSize( windowSize, ImGuiCond_FirstUseEver );
    }

    bool EditorChrome::tryGetMainViewportRect( float2& outPosition, float2& outSize )
    {
        const ImGuiViewport* pViewport = ImGui::GetMainViewport();
        if ( pViewport == nullptr )
            return false;

        outPosition = float2{ pViewport->Pos.x, pViewport->Pos.y };
        outSize     = float2{ pViewport->Size.x, pViewport->Size.y };
        return true;
    }

    EditorChildScope EditorChrome::beginSection( const EditorSectionDesc& desc )
    {
        SW_ASSERT( desc._pID != nullptr ); // id 는 필수다 — 기본 id 를 주면 서로 다른 섹션이 같은 창으로 겹친다
        const EditorSize childSize = ( desc._flags & EditorSectionFlags::FillRemaining ) != EditorSectionFlags::None
                                       ? desc._childSize.withHeight( EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) )
                                       : desc._childSize;

        ImGuiChildFlags childFlags = 0;
        if ( ( desc._flags & EditorSectionFlags::Border ) != EditorSectionFlags::None )
            childFlags |= ImGuiChildFlags_Borders;
        if ( ( desc._flags & EditorSectionFlags::ResizeX ) != EditorSectionFlags::None )
            childFlags |= ImGuiChildFlags_ResizeX;

        ImGuiWindowFlags windowFlags = 0;
        if ( ( desc._flags & EditorSectionFlags::HorizontalScrollbar ) != EditorSectionFlags::None )
            windowFlags |= ImGuiWindowFlags_HorizontalScrollbar;
        if ( ( desc._flags & EditorSectionFlags::NoScrollbar ) != EditorSectionFlags::None )
            windowFlags |= ImGuiWindowFlags_NoScrollbar;
        if ( ( desc._flags & EditorSectionFlags::NoScrollWithMouse ) != EditorSectionFlags::None )
            windowFlags |= ImGuiWindowFlags_NoScrollWithMouse;

        return EditorWidgets::beginChild( desc._pID, childSize, childFlags, windowFlags );
    }

    EditorChromeScope EditorChrome::beginToolbar()
    {
        const EditorStyleScope::Pushed pushed = EditorStyleScope::pushDetached( {
        },
                                                                                { { ImGuiStyleVar_FrameRounding, EditorPx{ 3.0f } }, { ImGuiStyleVar_ItemSpacing, EditorPx{ 4.0f }, EditorPx{ 2.0f } } } );
        EditorChromeScope              scope  = beginGroup();
        scope._styleVarCount                  = pushed._varCount;
        return scope;
    }

    EditorChromeScope EditorChrome::beginFloatingBar( const EditorFloatingBarDesc& desc )
    {
        SW_ASSERT( desc._pID != nullptr ); // id 는 필수다 — 기본 id 를 주면 서로 다른 바가 같은 창으로 겹친다
        const utf8* pID = desc._pID;

        ImGui::SetNextWindowPos( ImVec2{ desc._anchorPosition._x, desc._anchorPosition._y }, ImGuiCond_Always,
                                 ImVec2{ desc._pivot._x, desc._pivot._y } );

        ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNavFocus;
        if ( ( desc._flags & EditorFloatingBarFlags::AutoResize ) != EditorFloatingBarFlags::None )
            flags |= ImGuiWindowFlags_AlwaysAutoResize;
        if ( ( desc._flags & EditorFloatingBarFlags::NoMove ) != EditorFloatingBarFlags::None )
        {
            flags |= ImGuiWindowFlags_NoMove;
            flags |= ImGuiWindowFlags_NoResize;
        }

        // 바는 부르는 패널의 뷰포트에 묶는다. 묶지 않으면 패널 밖으로 넘친 바를 멀티 뷰포트가 자기 OS 창으로 분리해 화면 아무 데나 띄운다.
        ImGui::SetNextWindowViewport( ImGui::GetWindowViewport()->ID );
        const float32 maxWidth = desc._maxWidth.toImGui();
        if ( maxWidth > 0.0f )
        {
            ImGui::SetNextWindowSizeConstraints( ImVec2{ 0.0f, 0.0f }, ImVec2{ maxWidth, MathUtil::kMaxFloat } );
            flags &= ~ImGuiWindowFlags_NoScrollbar;
            flags |= ImGuiWindowFlags_HorizontalScrollbar;
        }

        const bool bPassThrough =
            ( desc._flags & EditorFloatingBarFlags::PassThroughWhenDisabled ) != EditorFloatingBarFlags::None;
        if ( desc._bEnabled == false && bPassThrough )
            flags |= ImGuiWindowFlags_NoInputs;

        EditorChromeScope scope{ EditorChromeScope::Kind::Window, ImGui::Begin( pID, nullptr, flags ) };
        if ( scope._bVisible != 0 && desc._bEnabled == false )
            scope.disable();
        return scope;
    }

    EditorChromeScope EditorChrome::beginOverlay( const EditorOverlayDesc& desc )
    {
        SW_ASSERT( desc._pID != nullptr ); // id 는 필수다 — 기본 id 를 주면 서로 다른 오버레이가 같은 창으로 겹친다
        const utf8* pID = desc._pID;

        ImGui::SetNextWindowPos( ImVec2{ desc._anchorPosition._x, desc._anchorPosition._y }, ImGuiCond_Always,
                                 ImVec2{ desc._pivot._x, desc._pivot._y } );
        if ( desc._size._columns > 0.0f )
        {
            const float2 size = resolveTextExtent( desc._size );
            ImGui::SetNextWindowSize( ImVec2{ size._x, size._y } );
        }
        if ( desc._bgAlpha >= 0.0f )
            ImGui::SetNextWindowBgAlpha( desc._bgAlpha );

        // 둥글기 · 테두리는 쓰지 않을 때(0) 넣지 않아 테마 값이 남는다
        EditorStyleScope overlayStyle;
        if ( desc._rounding.toScreen() > 0.0f )
            overlayStyle.push( EditorStyleVar{ ImGuiStyleVar_WindowRounding, desc._rounding } );
        if ( desc._borderSize.toScreen() > 0.0f )
            overlayStyle.push( EditorStyleVar{ ImGuiStyleVar_WindowBorderSize, desc._borderSize } );
        const EditorStyleScope::Pushed pushed = overlayStyle.detach();
        EditorChromeScope              scope{ EditorChromeScope::Kind::Window, ImGui::Begin( pID, desc._pOpen, EditorChromeInternal::toImGuiOverlayFlags( desc._flags ) ) };
        scope._styleVarCount = pushed._varCount;
        return scope;
    }

    EditorChromeScope EditorChrome::beginSearchOverlay( const EditorSearchOverlayDesc& desc )
    {
        float2 viewportPosition{};
        float2 viewportSize{};
        // 메인 뷰포트는 ImGui 프레임 안에서 항상 있다 — 없으면 호출 시점이 틀린 것이라 임의 크기로 계속하지 않고 멈춘다
        const bool bHasViewport = tryGetMainViewportRect( viewportPosition, viewportSize );
        SW_ASSERT( bHasViewport );
        if ( bHasViewport == false )
            return EditorChromeScope{ EditorChromeScope::Kind::None, false };

        EditorOverlayDesc overlayDesc{};
        overlayDesc._pID            = desc._pID; // null 이면 beginOverlay 가 멈춘다
        overlayDesc._pOpen          = desc._pOpen;
        overlayDesc._anchorPosition = float2{ viewportPosition._x + viewportSize._x * 0.5f,
                                              viewportPosition._y + viewportSize._y * desc._viewportYFrac };
        overlayDesc._pivot          = float2{ 0.5f, 0.5f };
        overlayDesc._size           = desc._size;
        overlayDesc._rounding       = desc._rounding;
        overlayDesc._borderSize     = desc._borderSize;
        overlayDesc._flags          = EditorOverlayFlags::NoTitleBar | EditorOverlayFlags::NoResize |
                             EditorOverlayFlags::NoMove | EditorOverlayFlags::NoSavedSettings;

        const EditorStyleScope::Pushed colors = EditorStyleScope::pushDetached(
            {
                {ImGuiCol_WindowBg, SW_THEME_COLOR( "Base",  "OverlayBg" ).scaleAlpha( desc._bgAlpha )},
                {  ImGuiCol_Border, SW_THEME_COLOR( "Base", "Accent" ).scaleAlpha( desc._borderAlpha )}
        } );

        EditorChromeScope scope = beginOverlay( overlayDesc );
        scope._styleColorCount  = colors._colorCount; // 색은 바깥 창 값이 아니라 이 오버레이 창 것이라 창과 함께 되돌린다
        if ( scope._bVisible == 0 )
            return scope;

        if ( EditorInputGUI::wasCancelPressed() && desc._pOpen != nullptr )
            *desc._pOpen = false;

        if ( desc._pFocusOnOpen != nullptr && *desc._pFocusOnOpen == SW_TRUE )
        {
            ImGui::SetKeyboardFocusHere();
            *desc._pFocusOnOpen = SW_FALSE;
        }
        return scope;
    }
} // namespace sw::editor
