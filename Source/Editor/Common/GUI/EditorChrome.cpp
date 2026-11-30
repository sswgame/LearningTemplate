#include "pch.h"

#include "Editor/Common/GUI/EditorChrome.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/GUI/Panel/EditorDockLayout.h"
#include "Editor/Common/GUI/Panel/EditorPanelTitles.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/SelfTest/EditorSelfTestInput.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorChromeInternal
        {
            static constexpr int32   kMaxSectionDepth       = 8;
            static constexpr int32   kMaxOverlayDepth       = 8;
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
                if ( bNoButton || EditorSelfTestMarks::isEnabled() == false )
                    return;
                const ImVec2                            padding = ImGui::GetStyle().FramePadding;
                const float32                           size    = ImGui::GetFontSize();
                const ImRect                            strip   = bDocked ? pWindow->DC.DockTabItemRect : pWindow->TitleBarRect();
                const float32                           left    = bDocked ? ImMax( strip.Min.x, strip.Max.x - padding.x * 2.0f - size ) : strip.Max.x - padding.x - size;
                const float32                           top     = strip.Min.y + padding.y;
                fixed_string<constant::buffer::kMax256> closeMark;
                formatstring( closeMark.data(), closeMark.capacity(), "panel.close.%#", pTitle );
                EditorSelfTestMarks::recordRect( closeMark.c_str(), float2{ left, top }, float2{ left + size, top + size } );
            }

            /**
             * @brief begin/end 짝 맞추기 스택들입니다(UI 스레드 하나만 쓴다). ImGui 의 자식 창 · 스타일 스택과 짝이라 그 UI 를 그리는 에디터 범위의 상태 저장소가 소유한다.
             * @details 전에는 스레드 지역 정적(`thread_local`)이었다. 스레드가 소유자였던 셈인데, 짝을 맞출 대상(ImGui 컨텍스트)은 스레드마다 있지 않고 에디터가 소유한다.
             *          에디터가 중간에 사라지거나 새로 뜨면 깊이가 남아 다음 에디터의 짝이 어긋났다. 이제 에디터 범위와 함께 사라진다.
             */
            struct State
            {
                EditorSectionKind        _arrSectionStack[kMaxSectionDepth]{};
                int32                    _sectionDepth{ 0 };
                int32                    _floatingBarDisabledDepth{ 0 };
                EditorStyleScope::Pushed _arrOverlayStyle[kMaxOverlayDepth]{};
                int32                    _overlayDepth{ 0 };
                EditorStyleScope::Pushed _toolbarStyle{}; ///< 도구줄 섹션이 넣는 값(늘 같은 목록이라 하나다)
                EditorStyleScope::Pushed _searchOverlayStyle{};

                /**
                 * @brief 깊이 상한을 넘겨 담지 못한 begin 의 수입니다. 두 스택이 각자 하나씩 듭니다.
                 * @details 상한을 넘은 begin 은 스택에 담기지 않는데, 그 짝인 end 는 그것을 모르고 한 칸을 꺼냅니다. 그 순간부터
                 *          모든 짝이 한 칸씩 어긋납니다. 섹션 쪽은 엉뚱한 `kind` 로 닫히고(그룹을 자식으로 닫습니다), 오버레이 쪽은
                 *          틀린 개수로 `PopStyleVar` 를 불러 그 프레임의 스타일 스택이 통째로 무너집니다. 담지 못한 수를 세어 두면
                 *          end 가 그만큼을 먼저 흘려보내 짝이 맞습니다.
                 */
                int32 _sectionOverflow{ 0 };
                int32 _overlayOverflow{ 0 };
            };

            static State& getState() { return getEditorState<State>(); }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    EditorFloatingBarDesc::EditorFloatingBarDesc()
        : _pID{ "##FloatingBar" }
        , _anchorPos{ 0.0f, 0.0f }
        , _pivot{ 0.5f, 0.0f }
        , _maxWidth{ 0.0f }
        , _flags{ EditorFloatingBarFlags::AutoResize | EditorFloatingBarFlags::NoMove |
                  EditorFloatingBarFlags::PassThroughWhenDisabled }
        , _bEnabled{ SW_TRUE }
    {
    }

    bool EditorChrome::beginPanel( const utf8* pTitle, bool* pOpen, EditorPanelFlags flags )
    {
        if ( pTitle == nullptr )
            return false;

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
                noPadding.push( EditorStyleVar{ ImGuiStyleVar_WindowPadding, 0.0f, 0.0f } );
            // 창 이름은 "보이는 이름###제목" — 탭은 지금 언어로 보이고 ID(도킹 · 포커스 · 테스트가 찾는 이름)는 제목으로 고정이다.
            bVisible = ImGui::Begin( EditorPanelTitles::makeWindowName( pTitle ).c_str(), pOpen, EditorChromeInternal::toImGuiPanelFlags( flags ) );
        }
        EditorChromeInternal::recordCloseButton( pTitle, pOpen );
        return bVisible;
    }

    void EditorChrome::endPanel()
    {
        ImGui::End();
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

    float2 EditorChrome::resolveTextExtent( const EditorTextExtent& extent )
    {
        // 글자 너비 · 줄 높이는 글꼴(UI 배율 포함)에서 오므로 배율을 따로 곱하지 않는다. 작은 창(960×540 · 배율 1.5)에서도 닫기 단추가 화면 안에 남게 작업 영역의 90 % 로 자른다.
        float32 width  = extent._columns > 0.0f ? extent._columns * ImGui::CalcTextSize( "0" ).x : 0.0f;
        float32 height = extent._lines > 0.0f ? extent._lines * ImGui::GetTextLineHeightWithSpacing() : 0.0f;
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

    float32 EditorChrome::measureColumns( float32 columns )
    {
        return columns * ImGui::CalcTextSize( "0" ).x;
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
        if ( itemWidth <= getRemainingLineWidth() )
            ImGui::SameLine();
    }

    float32 EditorChrome::getRemainingLineWidth()
    {
        const ImGuiStyle& style = ImGui::GetStyle();
        const float32     limit = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - style.WindowPadding.x;
        return limit - ( ImGui::GetItemRectMax().x + style.ItemSpacing.x );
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

    bool EditorChrome::tryGetMainViewportRect( float2& outPos, float2& outSize )
    {
        const ImGuiViewport* pViewport = ImGui::GetMainViewport();
        if ( pViewport == nullptr )
            return false;

        outPos  = float2{ pViewport->Pos.x, pViewport->Pos.y };
        outSize = float2{ pViewport->Size.x, pViewport->Size.y };
        return true;
    }

    bool EditorChrome::beginSection( const EditorSectionDesc& desc )
    {
        SW_ASSERT( desc._pID != nullptr ); // id 는 필수다 — 기본 id 를 주면 서로 다른 섹션이 같은 창으로 겹친다
        const utf8* pID = desc._pID;
        if ( EditorChromeInternal::getState()._sectionDepth < EditorChromeInternal::kMaxSectionDepth )
        {
            EditorChromeInternal::getState()._arrSectionStack[EditorChromeInternal::getState()._sectionDepth] = desc._kind;
            ++EditorChromeInternal::getState()._sectionDepth;
        }
        else
        {
            // 담지 못했다. 짝인 end 가 이것을 알아야 한 칸씩 어긋나지 않는다.
            ++EditorChromeInternal::getState()._sectionOverflow;
        }

        if ( desc._kind == EditorSectionKind::Child )
        {
            ImVec2 childSize{ desc._childSize._x, desc._childSize._y };
            if ( ( desc._flags & EditorSectionFlags::FillRemaining ) != EditorSectionFlags::None )
                childSize.y = -ImGui::GetFrameHeightWithSpacing();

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

            return ImGui::BeginChild( pID, childSize, childFlags, windowFlags );
        }

        EditorChromeInternal::getState()._toolbarStyle = EditorStyleScope::pushDetached( {
        },
                                                                                         { { ImGuiStyleVar_FrameRounding, 3.0f }, { ImGuiStyleVar_ItemSpacing, 4.0f, 2.0f } } );
        ImGui::BeginGroup();
        return true;
    }

    void EditorChrome::endSection()
    {
        EditorSectionKind kind = EditorSectionKind::Toolbar;
        if ( EditorChromeInternal::getState()._sectionOverflow > 0 )
        {
            // 담지 못한 begin 의 짝이다. 스택에서 꺼내면 남의 칸을 꺼내게 된다.
            --EditorChromeInternal::getState()._sectionOverflow;
        }
        else if ( EditorChromeInternal::getState()._sectionDepth > 0 )
        {
            --EditorChromeInternal::getState()._sectionDepth;
            kind = EditorChromeInternal::getState()._arrSectionStack[EditorChromeInternal::getState()._sectionDepth];
        }

        if ( kind == EditorSectionKind::Child )
        {
            ImGui::EndChild();
            return;
        }

        ImGui::EndGroup();
        EditorStyleScope::popDetached( EditorChromeInternal::getState()._toolbarStyle );
    }

    bool EditorChrome::beginFloatingBar( const EditorFloatingBarDesc& desc )
    {
        SW_ASSERT( desc._pID != nullptr ); // id 는 필수다 — 기본 id 를 주면 서로 다른 바가 같은 창으로 겹친다
        const utf8* pID = desc._pID;

        ImGui::SetNextWindowPos( ImVec2{ desc._anchorPos._x, desc._anchorPos._y }, ImGuiCond_Always,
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
        if ( desc._maxWidth > 0.0f )
        {
            ImGui::SetNextWindowSizeConstraints( ImVec2{ 0.0f, 0.0f }, ImVec2{ desc._maxWidth, MathUtil::kMaxFloat } );
            flags &= ~ImGuiWindowFlags_NoScrollbar;
            flags |= ImGuiWindowFlags_HorizontalScrollbar;
        }

        const bool bPassThrough =
            ( desc._flags & EditorFloatingBarFlags::PassThroughWhenDisabled ) != EditorFloatingBarFlags::None;
        if ( desc._bEnabled == false && bPassThrough )
            flags |= ImGuiWindowFlags_NoInputs;

        const bool bVisible = ImGui::Begin( pID, nullptr, flags );
        if ( bVisible && desc._bEnabled == false )
        {
            ImGui::BeginDisabled();
            ++EditorChromeInternal::getState()._floatingBarDisabledDepth;
        }
        return bVisible;
    }

    void EditorChrome::endFloatingBar()
    {
        if ( EditorChromeInternal::getState()._floatingBarDisabledDepth > 0 )
        {
            ImGui::EndDisabled();
            --EditorChromeInternal::getState()._floatingBarDisabledDepth;
        }
        ImGui::End();
    }

    bool EditorChrome::beginOverlay( const EditorOverlayDesc& desc )
    {
        SW_ASSERT( desc._pID != nullptr ); // id 는 필수다 — 기본 id 를 주면 서로 다른 오버레이가 같은 창으로 겹친다
        const utf8* pID = desc._pID;

        ImGui::SetNextWindowPos( ImVec2{ desc._anchorPos._x, desc._anchorPos._y }, ImGuiCond_Always,
                                 ImVec2{ desc._pivot._x, desc._pivot._y } );
        if ( desc._size._columns > 0.0f )
        {
            const float2 size = resolveTextExtent( desc._size );
            ImGui::SetNextWindowSize( ImVec2{ size._x, size._y } );
        }
        if ( desc._bgAlpha >= 0.0f )
            ImGui::SetNextWindowBgAlpha( desc._bgAlpha );

        // 둥글기 · 테두리는 쓰지 않을 때(0) 기본값을 그대로 둔다
        const EditorStyleScope::Pushed pushed = EditorStyleScope::pushDetached( {
        },
                                                                                { { ImGuiStyleVar_WindowRounding, desc._rounding > 0.0f ? desc._rounding : ImGui::GetStyle().WindowRounding }, { ImGuiStyleVar_WindowBorderSize, desc._borderSize > 0.0f ? desc._borderSize : ImGui::GetStyle().WindowBorderSize } } );
        if ( EditorChromeInternal::getState()._overlayDepth < EditorChromeInternal::kMaxOverlayDepth )
        {
            EditorChromeInternal::getState()._arrOverlayStyle[EditorChromeInternal::getState()._overlayDepth] = pushed;
            ++EditorChromeInternal::getState()._overlayDepth;
        }
        else
        {
            // 담지 못한 것은 여기서 바로 되돌린다. 아래 `Begin` 뒤의 짝인 end 는 이 개수를 알 길이 없다.
            EditorStyleScope::popDetached( pushed );
            ++EditorChromeInternal::getState()._overlayOverflow;
        }

        return ImGui::Begin( pID, desc._pOpen, EditorChromeInternal::toImGuiOverlayFlags( desc._flags ) );
    }

    void EditorChrome::endOverlay()
    {
        ImGui::End();

        if ( EditorChromeInternal::getState()._overlayOverflow > 0 )
        {
            // 담지 못한 begin 의 짝이다. 그쪽에서 이미 되돌렸으므로 여기서는 아무것도 꺼내지 않는다.
            --EditorChromeInternal::getState()._overlayOverflow;
        }
        else if ( EditorChromeInternal::getState()._overlayDepth > 0 )
        {
            --EditorChromeInternal::getState()._overlayDepth;
            EditorStyleScope::popDetached( EditorChromeInternal::getState()._arrOverlayStyle[EditorChromeInternal::getState()._overlayDepth] );
        }
    }

    bool EditorChrome::beginToolbar( const utf8* pID )
    {
        EditorSectionDesc desc{};
        desc._pID  = pID; // null 이면 beginSection 이 멈춘다
        desc._kind = EditorSectionKind::Toolbar;
        return beginSection( desc );
    }

    void EditorChrome::endToolbar()
    {
        endSection();
    }

    bool EditorChrome::beginSearchOverlay( const EditorSearchOverlayDesc& desc )
    {
        float2 viewportPos{};
        float2 viewportSize{};
        // 메인 뷰포트는 ImGui 프레임 안에서 항상 있다 — 없으면 호출 시점이 틀린 것이라 임의 크기로 계속하지 않고 멈춘다
        const bool bHasViewport = tryGetMainViewportRect( viewportPos, viewportSize );
        SW_ASSERT( bHasViewport );
        if ( bHasViewport == false )
            return false;

        EditorOverlayDesc overlayDesc{};
        overlayDesc._pID        = desc._pID; // null 이면 beginOverlay 가 멈춘다
        overlayDesc._pOpen      = desc._pOpen;
        overlayDesc._anchorPos  = float2{ viewportPos._x + viewportSize._x * 0.5f,
                                         viewportPos._y + viewportSize._y * desc._viewportYFrac };
        overlayDesc._pivot      = float2{ 0.5f, 0.5f };
        overlayDesc._size       = desc._size;
        overlayDesc._rounding   = desc._rounding;
        overlayDesc._borderSize = desc._borderSize;
        overlayDesc._flags      = EditorOverlayFlags::NoTitleBar | EditorOverlayFlags::NoResize |
                             EditorOverlayFlags::NoMove | EditorOverlayFlags::NoSavedSettings;

        EditorChromeInternal::getState()._searchOverlayStyle = EditorStyleScope::pushDetached(
            {
                {ImGuiCol_WindowBg, SW_THEME_COLOR( "Base",  "OverlayBg" ).scaleAlpha( desc._bgAlpha )},
                {  ImGuiCol_Border, SW_THEME_COLOR( "Base", "Accent" ).scaleAlpha( desc._borderAlpha )}
        } );

        const bool bVisible = beginOverlay( overlayDesc );
        if ( bVisible == false )
            return false;

        if ( EditorInputGUI::wasCancelPressed() && desc._pOpen != nullptr )
            *desc._pOpen = false;

        if ( desc._pFocusOnOpen != nullptr && *desc._pFocusOnOpen == true )
        {
            ImGui::SetKeyboardFocusHere();
            *desc._pFocusOnOpen = false;
        }
        return true;
    }

    void EditorChrome::endSearchOverlay()
    {
        endOverlay();
        EditorStyleScope::popDetached( EditorChromeInternal::getState()._searchOverlayStyle );
    }
} // namespace sw::editor
