#include "pch.h"

#include "Editor/Shell/GUI/EditorChrome.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Shell/GUI/Panel/EditorDockLayout.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorChromeInternal
        {
            static constexpr float32 kAllPanelsWindowColumns = 120.0f;
            static constexpr float32 kAllPanelsWindowLines   = 32.0f;
            static constexpr float32 kGroupFrameRounding     = 3.0f;
            static constexpr float32 kGroupItemSpacingX      = 4.0f;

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
                if ( bNoButton || EditorAutomationTags::isEnabled() == false )
                    return;
                const ImVec2  padding = ImGui::GetStyle().FramePadding;
                const float32 size    = ImGui::GetFontSize();
                const ImRect  strip   = bDocked ? pWindow->DC.DockTabItemRect : pWindow->TitleBarRect();
                const float32 left    = bDocked ? ImMax( strip.Min.x, strip.Max.x - padding.x * 2.0f - size ) : strip.Max.x - padding.x - size;
                const float32 top     = strip.Min.y + padding.y;
                EditorAutomationTags::recordRectFormat( float2{ left, top }, float2{ left + size, top + size }, "panel.close.%#", pTitle );
            }

            /** @brief @p window 와 그 자식 창의 지난 그림이 글꼴 아틀라스 텍스처만 쓰고 콜백이 없으면 true 입니다. */
            static bool isDrawnWithFontAtlasOnly( const ImGuiWindow& window, const ImTextureData* pFontTexture )
            {
                for ( const ImDrawCmd& command : window.DrawListInst.CmdBuffer )
                {
                    if ( command.UserCallback != nullptr || command.TexRef._TexData != pFontTexture )
                        return false;
                }
                for ( const ImGuiWindow* pChild : window.DC.ChildWindows )
                {
                    if ( isDrawnWithFontAtlasOnly( *pChild, pFontTexture ) == false )
                        return false;
                }
                return true;
            }

            /** @brief 그림을 그대로 낸 창의 자식 창을 이번 프레임에도 산 것으로 적습니다. 적지 않으면 다음에 다시 그릴 때 새로 나타난 창으로 여겨져 `IsWindowAppearing` 이 켜진다. */
            static void markChildWindowsActive( ImGuiWindow& window, int32 frameCount )
            {
                for ( ImGuiWindow* pChild : window.DC.ChildWindows )
                {
                    pChild->LastFrameActive = frameCount;
                    markChildWindowsActive( *pChild, frameCount );
                }
            }

            /**
             * @brief ImGui 가 이번 `Begin` 에서 내용을 건너뛴 창을 마저 갖추고, 건너뛰었으면 true 를 돌려줍니다.
             * @details `Begin` 은 새로 그리는 창만 부모의 자식 목록에 넣는다(ImGui 1.93.1 `Begin` 의 `!window->SkipRefresh` 블록). 도킹된 창은 도크 호스트의 자식이라 그대로 두면
             *          화면에서 빠지고 `EndFrame` 의 창 수 단언에 걸린다. 같은 블록이 하는 등록을 여기서 한다.
             */
            static bool completeKeptWindow()
            {
                ImGuiWindow* const pWindow = ImGui::GetCurrentWindow();
                if ( pWindow->SkipRefresh == false )
                    return false;
                if ( ( pWindow->Flags & ImGuiWindowFlags_ChildWindow ) != 0 )
                {
                    pWindow->BeginOrderWithinParent = static_cast<int16>( pWindow->ParentWindow->DC.ChildWindows.Size );
                    pWindow->ParentWindow->DC.ChildWindows.push_back( pWindow );
                }
                markChildWindowsActive( *pWindow, ImGui::GetFrameCount() );
                return true;
            }
        };
    } // namespace

    ScopedEditorChrome::ScopedEditorChrome( ScopedEditorChrome&& other ) noexcept
        : _type{ other._type }
        , _styleColorCount{ other._styleColorCount }
        , _styleVarCount{ other._styleVarCount }
        , _bVisible{ other._bVisible }
        , _bDisabled{ other._bDisabled }
        , _bContentKept{ other._bContentKept }
        , _indent{ other._indent }
    {
        // 옮겨 간 쪽만 닫는다
        other._type            = Type::None;
        other._styleColorCount = 0;
        other._styleVarCount   = 0;
        other._bDisabled       = SW_FALSE;
    }

    ScopedEditorChrome::~ScopedEditorChrome()
    {
        if ( _bDisabled != 0 )
            ImGui::EndDisabled();
        if ( _type == Type::Group )
            ImGui::EndGroup();
        if ( _type == Type::Window )
            ImGui::End();
        if ( _type == Type::Indent )
            ImGui::Unindent( _indent );
        ScopedEditorStyle::Pushed pushed{};
        pushed._colorCount = _styleColorCount;
        pushed._varCount   = _styleVarCount;
        ScopedEditorStyle::popDetached( pushed );
    }

    void ScopedEditorChrome::disable()
    {
        ImGui::BeginDisabled();
        _bDisabled = SW_TRUE;
    }

    bool ScopedEditorChrome::finishResetToDefaultGroup( bool bDiffersFromDefault, bool& outbHovered )
    {
        SW_ASSERT( _type == Type::Group ); // `EditorWidgets::beginResetToDefaultGroup` 의 묶음만 닫는다
        ImGuiContext&           context   = *ImGui::GetCurrentContext();
        const ImGuiLastItemData innerItem = context.LastItemData;
        ImGui::EndGroup();
        _type                      = Type::None;
        outbHovered                = ImGui::IsItemHovered();
        const bool bResetRequested = bDiffersFromDefault && EditorInputGUI::wasItemResetRequested();
        context.LastItemData       = innerItem;
        return bResetRequested;
    }

    ScopedEditorChrome EditorChrome::beginGroup()
    {
        ImGui::BeginGroup();
        return ScopedEditorChrome{ ScopedEditorChrome::Type::Group, true };
    }

    ScopedEditorChrome EditorChrome::beginIndent( const EditorPx& width )
    {
        const float32 screenWidth = width.toScreen();
        ImGui::Indent( screenWidth );
        ScopedEditorChrome scope{ ScopedEditorChrome::Type::Indent, true };
        scope._indent = screenWidth;
        return scope;
    }

    ScopedEditorChrome EditorChrome::beginDisabled( bool bDisabled )
    {
        ScopedEditorChrome scope{ ScopedEditorChrome::Type::None, true };
        if ( bDisabled )
            scope.disable();
        return scope;
    }

    ScopedEditorChrome EditorChrome::beginPanel( const utf8* pTitle, bool* pOpen, EditorPanelFlags flags )
    {
        if ( pTitle == nullptr )
            return ScopedEditorChrome{ ScopedEditorChrome::Type::None, false };

        // 진단 스위치가 켜지면 저장된 레이아웃 없이 전부 떠 있는 창이 된다. ImGui 기본 크기는
        // 내용에 비해 작아 내부 Child 가 한 줄 높이로 눌리고, 그러면 덤프가 "내용 없음" 으로 읽는다.
        // 측정하는 것이 목적이므로 첫 사용에 넉넉한 크기를 준다(사용자가 줄이면 그대로 따른다).
        if ( EditorDockLayout::isOpeningAllPanels() )
            setNextWindowExtent( EditorTextExtent::ofText( EditorChromeInternal::kAllPanelsWindowColumns, EditorChromeInternal::kAllPanelsWindowLines ), EditorSizeCond::FirstUse );

        bool bVisible = false;
        if ( ( flags & EditorPanelFlags::KeepContent ) != EditorPanelFlags::None )
            ImGui::SetNextWindowRefreshPolicy( ImGuiWindowRefreshFlags_TryToAvoidRefresh ); // 새로 나타난 창이면 ImGui 가 따르지 않고 다시 그린다
        {
            // 여백 0 은 창 하나에만 건다 — `Begin` 바로 뒤에 범위가 끝난다
            ScopedEditorStyle noPadding;
            if ( ( flags & EditorPanelFlags::NoPadding ) != EditorPanelFlags::None )
                noPadding.push( EditorStyleVar{ ImGuiStyleVar_WindowPadding, EditorPx{ 0.0f }, EditorPx{ 0.0f } } );
            // 창 이름은 "보이는 이름###제목" — 탭은 지금 언어로 보이고 ID(도킹 · 포커스 · 테스트가 찾는 이름)는 제목으로 고정이다.
            bVisible = ImGui::Begin( EditorPanelTitles::makeWindowName( pTitle ).c_str(), pOpen, EditorChromeInternal::toImGuiPanelFlags( flags ) );
        }
        EditorChromeInternal::recordCloseButton( pTitle, pOpen );
        ScopedEditorChrome scope{ ScopedEditorChrome::Type::Window, bVisible };
        scope._bContentKept = EditorChromeInternal::completeKeptWindow() ? SW_TRUE : SW_FALSE;
        return scope;
    }

    bool EditorChrome::canKeepPanelContent( uint32 windowID )
    {
        const ImGuiContext* const pContext = ImGui::GetCurrentContext();
        const ImGuiWindow* const  pWindow  = ImGui::FindWindowByID( windowID );
        const bool                bShown   = pWindow != nullptr && pWindow->WasActive && pWindow->Hidden == false;
        if ( bShown == false )
            return false;
        // 도크 노드는 이번 프레임의 도크스페이스가 이미 놓았다. 탭이 바뀌었거나 노드가 움직였으면 지난 그림이 제자리가 아니다.
        // `DockIsActive` 로 묻지 않는다 — 노드에 창이 하나면 도크스페이스가 내려 두고 그 창의 `Begin` 이 올린다(ImGui 1.93.1 `DockNodeUpdate`).
        const ImGuiDockNode* const pNode   = pWindow->DockNode;
        const bool                 bInNode = pNode != nullptr && pNode->HostWindow != nullptr && pNode->VisibleWindow == pWindow;
        if ( bInNode == false )
            return false;
        const ImVec2 position = ImTrunc( pNode->Pos );
        const ImVec2 size     = ImTrunc( pNode->Size );
        const bool   bMoved   = position.x != pWindow->Pos.x || position.y != pWindow->Pos.y || size.x != pWindow->SizeFull.x || size.y != pWindow->SizeFull.y;
        if ( bMoved )
            return false;
        const bool bHovered = pContext->HoveredWindow != nullptr && pContext->HoveredWindow->RootWindow == pWindow; // 툴팁 지연 · 강조는 입력 없이도 바뀐다
        const bool bFocused = pContext->NavWindow != nullptr && pContext->NavWindow->RootWindow == pWindow;
        return bHovered == false && bFocused == false && EditorChromeInternal::isDrawnWithFontAtlasOnly( *pWindow, pContext->IO.Fonts->TexData );
    }

    EditorPanelIdleCounter::Inputs EditorChrome::readPanelRefreshInputs()
    {
        const ImGuiContext* const      pContext = ImGui::GetCurrentContext();
        EditorPanelIdleCounter::Inputs inputs{};
        inputs._focusedWindowID = findFocusedRootWindowID();
        inputs._fontTextureID   = pContext->IO.Fonts->TexData->UniqueID;
        inputs._bInteracting    = hasInputThisFrame() || isHoldingItem() || pContext->OpenPopupStack.Size > 0;
        return inputs;
    }

    bool EditorChrome::hasInputThisFrame()
    {
        return ImGui::GetCurrentContext()->InputEventsTrail.Size > 0 || ImGui::IsAnyMouseDown();
    }

    bool EditorChrome::isHoldingItem()
    {
        const ImGuiContext* const pContext = ImGui::GetCurrentContext();
        return ImGui::IsAnyItemActive() || pContext->MovingWindow != nullptr || pContext->DragDropActive || pContext->NavWindowingTarget != nullptr;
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
        return EditorWidth{ EditorExtentMode::Screen, width.toScreen() };
    }

    EditorWidth EditorWidth::em( float32 em )
    {
        return EditorWidth{ EditorExtentMode::Screen, EditorChrome::measureEm( em ) };
    }

    float32 EditorWidth::toImGui() const
    {
        switch ( _mode )
        {
            case EditorExtentMode::Inherit:
                return 0.0f;
            case EditorExtentMode::FillLeaving:
                return _value > 0.0f ? -_value : -FLT_MIN; // ImGui 의 음수 크기는 끝에서 그만큼 남긴다(-FLT_MIN 은 끝까지)
            case EditorExtentMode::Text:
                return EditorChrome::measureColumns( _value );
            case EditorExtentMode::Screen:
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
        if ( _mode != EditorExtentMode::Inherit )
            ImGui::SetNextItemWidth( toImGui() );
    }

    EditorHeight EditorHeight::px( const EditorPx& height )
    {
        return EditorHeight{ EditorExtentMode::Screen, height.toScreen() };
    }

    float32 EditorHeight::toImGui() const
    {
        switch ( _mode )
        {
            case EditorExtentMode::Inherit:
                return 0.0f;
            case EditorExtentMode::FillLeaving:
                return _value > 0.0f ? -_value : -FLT_MIN;
            case EditorExtentMode::Text:
                return _value * ImGui::GetTextLineHeightWithSpacing();
            case EditorExtentMode::Screen:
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

    ScopedEditorChild EditorChrome::beginSection( const SectionDesc& desc )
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

    ScopedEditorChrome EditorChrome::beginToolbar()
    {
        const ScopedEditorStyle::Pushed pushed = ScopedEditorStyle::pushDetached( {
        },
                                                                                  { { ImGuiStyleVar_FrameRounding, EditorPx{ EditorChromeInternal::kGroupFrameRounding } }, { ImGuiStyleVar_ItemSpacing, EditorPx{ EditorChromeInternal::kGroupItemSpacingX }, EditorPx{ 2.0f } } } );
        ScopedEditorChrome              scope  = beginGroup();
        scope._styleVarCount                   = pushed._varCount;
        return scope;
    }

    ScopedEditorChrome EditorChrome::beginOverlay( const OverlayDesc& desc )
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
        ScopedEditorStyle overlayStyle;
        if ( desc._rounding.toScreen() > 0.0f )
            overlayStyle.push( EditorStyleVar{ ImGuiStyleVar_WindowRounding, desc._rounding } );
        if ( desc._borderSize.toScreen() > 0.0f )
            overlayStyle.push( EditorStyleVar{ ImGuiStyleVar_WindowBorderSize, desc._borderSize } );
        const ScopedEditorStyle::Pushed pushed = overlayStyle.detach();
        ScopedEditorChrome              scope{ ScopedEditorChrome::Type::Window, ImGui::Begin( pID, desc._pOpen, EditorChromeInternal::toImGuiOverlayFlags( desc._flags ) ) };
        scope._styleVarCount = pushed._varCount;
        return scope;
    }

    ScopedEditorChrome EditorChrome::beginSearchOverlay( const SearchOverlayDesc& desc )
    {
        float2 viewportPosition{};
        float2 viewportSize{};
        // 메인 뷰포트는 ImGui 프레임 안에서 항상 있다 — 없으면 호출 시점이 틀린 것이라 임의 크기로 계속하지 않고 멈춘다
        const bool bHasViewport = tryGetMainViewportRect( viewportPosition, viewportSize );
        SW_ASSERT( bHasViewport );
        if ( bHasViewport == false )
            return ScopedEditorChrome{ ScopedEditorChrome::Type::None, false };

        OverlayDesc overlayDesc{};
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

        const ScopedEditorStyle::Pushed colors = ScopedEditorStyle::pushDetached(
            {
                {ImGuiCol_WindowBg, SW_THEME_COLOR( "Base",  "OverlayBg" ).scaleAlpha( desc._bgAlpha )},
                {  ImGuiCol_Border, SW_THEME_COLOR( "Base", "Accent" ).scaleAlpha( desc._borderAlpha )}
        } );

        ScopedEditorChrome scope = beginOverlay( overlayDesc );
        scope._styleColorCount   = colors._colorCount; // 색은 바깥 창 값이 아니라 이 오버레이 창 것이라 창과 함께 되돌린다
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
