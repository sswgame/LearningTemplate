// 도크스페이스 · 기본 배치 · 앞 탭 고르기의 그리기와, 배치 파일 · 패널 가시성의 저장과 복원입니다 — MVVM View(파일은 `EditorLayoutStore` · `EditorPanelVisibility` 가 읽고 쓴다).
#include "pch.h"

#include "Editor/Shell/GUI/Panel/EditorDockLayout.h"

#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/Layout/EditorLayoutStore.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorDockLayoutInternal
        {
            /** @brief 이보다 작은 뷰포트(최소화한 창의 0×0)는 비율의 기준으로 삼지 않습니다. 비율이 0 이 되면 되돌릴 수 없기 때문입니다. */
            static constexpr float32 kMinScaledDockspaceSize = 64.0f;

            /** @brief 기본 배치 뒤에 앞 탭을 고르려고 포커스를 주는 최대 프레임 수입니다. 창이 도킹되고 탭 막대가 만들어지는 데 한두 프레임이 걸립니다. */
            static constexpr uint8 kMaxFrontTabFrames = 8;

            /** @brief 메인 도크스페이스의 이름입니다. 버전 번호는 기본 배치의 창이 바뀔 때 올린다 — 저장된 imgui.ini 의 이전 도크 트리를 버리고 기본 배치를 다시 만든다. */
            static constexpr const utf8* kDockspaceName = "EditorMainDockSpace_v8";

            /** @brief 기본 배치에서 아래 도크의 높이(글자 높이 `GetTextLineHeightWithSpacing` 의 배수)입니다. 탭 줄 · 로그 툴바 · 명령 입력 줄을 빼고도 로그가 8줄 넘게 남는 값입니다. */
            static constexpr float32 kBottomDockTextLines = 16.0f;

            /** @brief 기본 배치의 왼쪽 · 오른쪽 도크 폭 비율입니다. 넓은 창에서 쓰고, 좁은 창은 아래 최소 글자 칸 수가 이깁니다. */
            static constexpr float32 kLeftDockRatio  = 0.22f;
            static constexpr float32 kRightDockRatio = 0.28f;

            /** @brief 좌우 도크 폭의 최소값입니다(숫자 "0" 의 너비 × 칸 수). 이름 열이 말줄임으로 뭉개지지 않는 폭입니다. */
            static constexpr float32 kLeftDockMinColumns  = 40.0f;
            static constexpr float32 kRightDockMinColumns = 48.0f;

            /** @brief 좌우 도크 폭의 합이 작업 영역 폭에서 차지할 수 있는 최대 비율입니다. 좁은 창에서 가운데 영역이 사라지지 않게 합니다. */
            static constexpr float32 kMaxSideDockRatio = 0.5f;

            /** @brief 아래 도크가 작업 영역 높이에서 차지할 수 있는 최대 비율입니다. 낮은 창에서 가운데 영역이 사라지지 않게 합니다. */
            static constexpr float32 kMaxBottomDockRatio = 0.5f;

            /** @brief @p pNode 아래 모든 노드의 기준 크기(SizeRef)에 @p scale 을 곱합니다. */
            static void scaleSizeRef( ImGuiDockNode* pNode, const ImVec2& scale )
            {
                if ( pNode == nullptr )
                    return;
                pNode->SizeRef.x *= scale.x;
                pNode->SizeRef.y *= scale.y;
                scaleSizeRef( pNode->ChildNodes[0], scale );
                scaleSizeRef( pNode->ChildNodes[1], scale );
            }

            /** @brief 기본 배치가 나눈 영역의 도크 노드입니다. */
            struct DefaultDockNodes
            {
                ImGuiID _left;
                ImGuiID _right;
                ImGuiID _center;
                ImGuiID _bottom;
            };

            /** @brief 패널이 밝힌 영역의 도크 노드입니다. 떠 있는 창이면 0 입니다. */
            static ImGuiID findSlotDockID( EditorDockSlot slot, const DefaultDockNodes& nodes )
            {
                switch ( slot )
                {
                    case EditorDockSlot::Floating:
                        return 0;
                    case EditorDockSlot::Left:
                        return nodes._left;
                    case EditorDockSlot::Right:
                        return nodes._right;
                    case EditorDockSlot::Center:
                    case EditorDockSlot::CenterFront:
                        return nodes._center;
                    case EditorDockSlot::Bottom:
                    case EditorDockSlot::BottomFront:
                        return nodes._bottom;
                }
                return 0;
            }

            /**
             * @brief 영역마다의 앞 탭(`EditorDockSlot::BottomFront` · `CenterFront`)을 밝힌 패널의 창 제목입니다. 가운데(Scene)가 마지막이다 - 같은 프레임에 포커스를
             *        준 마지막 창이 키보드 포커스를 가지므로, 기본 배치는 예전처럼 씬 뷰가 입력을 받는다.
             */
            static vector<const utf8*> collectFrontTabTitles()
            {
                vector<const utf8*> listTitle;
                for ( const EditorDockSlot frontSlot : { EditorDockSlot::BottomFront, EditorDockSlot::CenterFront } )
                {
                    for ( const EditorPanelCollectionSubsystem::Entry& entry : EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().getPanels() )
                    {
                        if ( entry._pInstance != nullptr && entry._pInstance->getDefaultDockSlot() == frontSlot )
                            listTitle.push_back( entry._title.c_str() );
                    }
                }
                return listTitle;
            }

            /** @brief `-gv_editorOpenPanel` 이 이 값이면 등록된 패널을 전부 엽니다. 패널 id 는 `hierarchy` 같은 소문자 이름이므로 겹치지 않습니다. */
            static constexpr const utf8* kOpenAllPanels = "all";

            /** @brief 등록된 패널마다 지금 열림 상태를 모읍니다(windows.json · 이름 붙인 레이아웃이 같은 꼴로 쓴다). */
            static EditorPanelVisibility captureVisibility()
            {
                EditorPanelVisibility visibility;
                for ( const EditorPanelCollectionSubsystem::Entry& entry : EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().getPanels() )
                {
                    if ( entry._pInstance != nullptr )
                        visibility._mapOpen[entry._id] = entry._pInstance->isOpen();
                }
                return visibility;
            }
        };
    } // namespace

    EditorDockLayout::EditorDockLayout()
        : _imguiINIPath{}
        , _panelVisibilityPath{}
        , _pendingLayoutINI{}
        , _pendingLayoutVisibility{}
        , _layoutWriteJob{}
        , _lastDockspaceWidth{ 0.0f }
        , _lastDockspaceHeight{ 0.0f }
        , _frontTabFrameCount{ 0 }
        , _bLayoutPending{ SW_FALSE }
        , _bApplied{ SW_FALSE }
        , _bResetDefault{ SW_FALSE }
        , _bFrontTabPending{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool EditorDockLayout::saveNamedLayout( string_view name, const AbsolutePath& folder )
    {
        if ( ImGui::GetCurrentContext() == nullptr )
            return false;
        size_t            iniSize  = 0;
        const utf8* const pINIText = ImGui::SaveIniSettingsToMemory( &iniSize );
        return storeNamedLayout( name, folder, string_view( pINIText, iniSize ) );
    }

    void EditorDockLayout::applyPendingNamedLayout()
    {
        if ( _bLayoutPending == SW_FALSE || ImGui::GetCurrentContext() == nullptr )
            return;
        _bLayoutPending = SW_FALSE;

        // 가시성을 먼저 적용한다. 다시 열린 패널의 창이 이번 프레임에 만들어지면서 읽은 도킹 설정을 받는다.
        if ( _pendingLayoutVisibility._mapOpen.empty() == false )
        {
            for ( const EditorPanelCollectionSubsystem::Entry& entry : EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().getPanels() )
            {
                // 적지 않은 패널은 지금 상태 그대로다.
                bool bOpen = entry._pInstance != nullptr && entry._pInstance->isOpen();
                if ( entry._pInstance != nullptr && _pendingLayoutVisibility.tryGetOpen( entry._id, bOpen ) )
                    entry._pInstance->setOpen( bOpen );
            }
        }
        ImGui::LoadIniSettingsFromMemory( _pendingLayoutINI.c_str(), _pendingLayoutINI.size() );
        // 읽은 레이아웃은 저장할 때의 도크스페이스 크기와 그 크기의 SizeRef 를 가지고 있다. 다음 프레임이 그 크기를 기준으로 현재 창에 비율을 맞춘다.
        _lastDockspaceWidth  = 0.0f;
        _lastDockspaceHeight = 0.0f;
        // 기본 배치를 다시 덮어쓰지 않게 한다. 읽은 도킹 노드가 비어 보여도 그것이 사용자의 배치다. 배치가 맞지 않으면 메뉴의 레이아웃 초기화로 되돌린다.
        _bApplied      = SW_TRUE;
        _bResetDefault = SW_FALSE;
        // 다시 연 패널의 창은 처음 나타나면서 포커스를 받아 그 탭이 앞에 선다. 그대로 두면 씬 뷰 최대화를 풀 때 Prefab Overrides 가 앞에 선다. 기본 배치처럼 Scene 탭을 앞으로 가져온다.
        _bFrontTabPending   = SW_TRUE;
        _frontTabFrameCount = 0;
        _pendingLayoutINI.clear();
        _pendingLayoutVisibility._mapOpen.clear();
    }

    bool EditorDockLayout::isImGuiLayoutPersistent() const
    {
        // 진단 스위치가 켜져 있으면 저장된 레이아웃을 읽지도 쓰지도 않는다. 도킹된 패널은 같은 노드에
        // 탭으로 쌓여 앞의 하나만 그려지므로, 모두 열어도 뒤의 것은 여전히 확인되지 않는다.
        // 레이아웃을 비우면 모두 떠 있는 창이 되어 한 프레임에 전부 그려진다.
        // 하나만 열 때도 같은 이유로 레이아웃을 비운다. 저장된 도킹으로 복원되면 그 패널이
        // 탭 뒤에 숨어서 결국 보이지 않는다.
        return _imguiINIPath.empty() == false && isPanelOverrideActive() == false;
    }

    void EditorDockLayout::loadImGuiLayout() const
    {
        ImGui::GetIO().IniFilename = nullptr;
        if ( isImGuiLayoutPersistent() )
            ImGui::LoadIniSettingsFromDisk( _imguiINIPath.c_str() ); // 파일이 없으면(첫 실행) 아무것도 하지 않는다
    }

    void EditorDockLayout::saveChangedImGuiLayout()
    {
        ImGuiIO& io = ImGui::GetIO();
        if ( io.WantSaveIniSettings == false || _layoutWriteJob.isPending() ) // 앞 쓰기가 돌면 깃발을 남겨 끝난 뒤의 프레임이 가장 늦은 배치를 쓴다
            return;
        io.WantSaveIniSettings = false;
        if ( isImGuiLayoutPersistent() == false )
            return;
        size_t            iniSize  = 0;
        const utf8* const pINIText = ImGui::SaveIniSettingsToMemory( &iniSize );
        _layoutWriteJob.start<&EditorDockLayout::writeImGuiLayout>( "EditorImGuiLayoutWrite", ImGuiLayoutWrite{ _imguiINIPath, string( string_view( pINIText, iniSize ) ) } );
    }

    optional<bool> EditorDockLayout::writeImGuiLayout( const ImGuiLayoutWrite& write, const StopToken& /*stopToken*/ )
    {
        return FileUtil::writeFile( write._path, write._text ).has_value(); // 실패의 까닭은 쓰기가 로그로 남긴다
    }

    void EditorDockLayout::save()
    {
        savePanelVisibility();

        // 도킹 레이아웃도 같다. 스위치가 만든 배치(전부 떠 있는 창, 기본 배치)를 사용자의 imgui.ini 에 쓰지 않는다.
        if ( isImGuiLayoutPersistent() == false || ImGui::GetCurrentContext() == nullptr )
            return;
        // 도는 쓰기가 끝난 뒤에 쓴다 — 나란히 쓰면 앞 배치가 나중에 끝나 마지막 배치를 덮을 수 있다.
        bool bWritten = false;
        (void)_layoutWriteJob.waitAndTake( bWritten );
        size_t            iniSize  = 0;
        const utf8* const pINIText = ImGui::SaveIniSettingsToMemory( &iniSize );
        if ( writeImGuiLayout( ImGuiLayoutWrite{ _imguiINIPath, string( string_view( pINIText, iniSize ) ) }, StopToken{} ).value_or( false ) )
            SW_LOG_TRACE_ID( "EditorDockLayout.SavedImGuiLayout", "Saved ImGui layout to %#", _imguiINIPath.c_str() );
    }

    void EditorDockLayout::beginDockspace()
    {
        ImGuiIO& io = ImGui::GetIO();
        if ( ( io.ConfigFlags & ImGuiConfigFlags_DockingEnable ) == 0 )
            return;

        const ImGuiViewport* pViewport   = ImGui::GetMainViewport();
        const ImGuiID        dockspaceID = ImGui::GetID( EditorDockLayoutInternal::kDockspaceName );
        // 도크스페이스가 이번 프레임 크기를 나누기 전에 기준 크기를 새 뷰포트 비율로 맞춘다.
        scaleDockSizeToViewport( dockspaceID );
        // 도크 노드마다 붙던 창 목록 단추(▼)와 노드 닫기(✕)를 뺀다 — 탭의 ✕ 가 같은 일을 해 닫기가 두 개였다(언리얼 · 유니티 탭도 탭 닫기 하나다).
        constexpr ImGuiDockNodeFlags kDockFlags = ImGuiDockNodeFlags_PassthruCentralNode | static_cast<ImGuiDockNodeFlags>( ImGuiDockNodeFlags_NoWindowMenuButton ) |
                                                  static_cast<ImGuiDockNodeFlags>( ImGuiDockNodeFlags_NoCloseButton );
        (void)ImGui::DockSpaceOverViewport( dockspaceID, pViewport, kDockFlags );

        if ( _bApplied == SW_FALSE && isOpeningAllPanels() )
        {
            // 기본 도킹 배치를 적용하지 않는다(위 isImGuiLayoutPersistent 참고). 모두 떠 있는 창으로 둔다.
            _bApplied = SW_TRUE;
        }
        else if ( _bApplied == SW_FALSE )
        {
            const ImGuiDockNode* const pNode = ImGui::DockBuilderGetNode( dockspaceID );
            const bool                 bEmpty =
                ( pNode == nullptr ) || ( pNode->IsSplitNode() == false && pNode->Windows.Size == 0 );
            const bool bBuild = bEmpty || _bResetDefault == SW_TRUE;
            if ( bBuild && applyDefaultDockLayout( dockspaceID ) == false )
                return; // 작업 영역이 나눌 수 없게 작다(최소화) — 적용을 남겨 다음 프레임에 다시 본다
            if ( bEmpty && _bResetDefault == SW_FALSE )
                SW_LOG_INFO_ID( "EditorDockLayout.DockTreeEditorMainDockSpaceV8", "Dock tree for '%#' is missing or from an older layout version - building the default layout.", EditorDockLayoutInternal::kDockspaceName );
            _bApplied      = SW_TRUE;
            _bResetDefault = SW_FALSE;
        }
    }

    void EditorDockLayout::requestResetDefault()
    {
        // 저장된 배치가 있으면 도크 트리가 비어 있지 않다. 빈 트리일 때만 만드는 첫 적용과 달리, 덮어쓰라고 따로 지정한다.
        // 핵심 패널도 기본 가시성으로 — 닫힌 패널은 도크 트리를 되돌려도 그려지지 않는다.
        EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().restoreCorePanelVisibility();
        _bApplied      = SW_FALSE;
        _bResetDefault = SW_TRUE;
    }

    void EditorDockLayout::updateDefaultTabSelection()
    {
        if ( _bFrontTabPending == SW_FALSE )
            return;

        if ( _frontTabFrameCount >= EditorDockLayoutInternal::kMaxFrontTabFrames )
        {
            _bFrontTabPending = SW_FALSE;
            return;
        }
        // 영역마다 앞 탭을 고른다. 숨은 탭의 창도 Active 다(Begin 은 호출되고 내용만 건너뛴다). 닫힌 패널의 창은 Active 가 아니므로 고를 탭이 없어 건너뛴다.
        // DockTabIsVisible 는 이번 프레임의 Begin 이 정한 값이다. 같은 프레임에 뒤에서 처음 나타난 창(다시 연 패널)이 포커스를 가져가면 다음 프레임에 탭이 바뀌므로,
        // 두 프레임 동안 포커스를 주고 나서 확인한다.
        constexpr uint32 kMinFocusFrames = 2;
        bool             bAllStable      = true;
        for ( const utf8* pTitle : EditorDockLayoutInternal::collectFrontTabTitles() )
        {
            ImGuiWindow* pWindow = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( pTitle ).c_str() );
            if ( pWindow == nullptr || pWindow->Active == false )
                continue;
            const bool bFrontTab = pWindow->DockNode != nullptr && pWindow->DockTabIsVisible;
            if ( bFrontTab && _frontTabFrameCount >= kMinFocusFrames )
                continue;
            bAllStable = false;
            ImGui::FocusWindow( pWindow ); // 도킹된 창이면 그 노드의 탭 막대에서 이 탭을 선택한다
        }
        if ( bAllStable && _frontTabFrameCount >= kMinFocusFrames )
        {
            _bFrontTabPending = SW_FALSE;
            return;
        }
        ++_frontTabFrameCount;
    }

    void EditorDockLayout::scaleDockSizeToViewport( uint32 dockspaceID )
    {
        const ImVec2 workSize = ImGui::GetMainViewport()->WorkSize;
        if ( workSize.x < EditorDockLayoutInternal::kMinScaledDockspaceSize || workSize.y < EditorDockLayoutInternal::kMinScaledDockspaceSize )
            return; // 최소화 상태이므로 기준을 바꾸지 않고 다음 실제 크기에서 비교한다

        ImGuiDockNode* pRoot = ImGui::DockBuilderGetNode( dockspaceID );
        if ( _lastDockspaceWidth <= 0.0f || _lastDockspaceHeight <= 0.0f )
        {
            // 첫 프레임이거나 이름 붙인 레이아웃을 읽은 뒤에는 저장된 도크스페이스 크기를 기준으로 한다. 다른 창 크기로 저장한 imgui.ini 도 비율로 맞는다.
            const bool bHasSavedSize = pRoot != nullptr && pRoot->Size.x >= EditorDockLayoutInternal::kMinScaledDockspaceSize &&
                                       pRoot->Size.y >= EditorDockLayoutInternal::kMinScaledDockspaceSize;
            _lastDockspaceWidth      = bHasSavedSize ? pRoot->Size.x : workSize.x;
            _lastDockspaceHeight     = bHasSavedSize ? pRoot->Size.y : workSize.y;
        }

        const bool bResized           = workSize.x != _lastDockspaceWidth || workSize.y != _lastDockspaceHeight;
        const bool bRescaleSplitNodes = bResized && pRoot != nullptr && pRoot->IsSplitNode();
        if ( bRescaleSplitNodes )
        {
            const ImVec2 scale{ workSize.x / _lastDockspaceWidth, workSize.y / _lastDockspaceHeight };
            EditorDockLayoutInternal::scaleSizeRef( pRoot->ChildNodes[0], scale );
            EditorDockLayoutInternal::scaleSizeRef( pRoot->ChildNodes[1], scale );
        }
        _lastDockspaceWidth  = workSize.x;
        _lastDockspaceHeight = workSize.y;
    }

    optional<EditorDefaultDockSplit> EditorDockLayout::computeDefaultDockSplit( const float2& dockspaceSize, const float2& textCellSize )
    {
        using Internal       = EditorDockLayoutInternal;
        const float32 width  = dockspaceSize._x;
        const float32 height = dockspaceSize._y;
        const float32 column = textCellSize._x;
        // 최소화한 창(0×0)을 나누면 비율이 0 / 0 이 되어 NaN 으로 굳는다 — 창이 다시 커져도 첫 적용이 끝난 것으로 남는다.
        if ( width < Internal::kMinScaledDockspaceSize || height < Internal::kMinScaledDockspaceSize )
            return nullopt;
        // 좌우 도크 폭은 넓은 창에서는 비율을 따르고, 좁은 창에서는 글자 너비의 배수 아래로 내려가지 않는다(Hierarchy · Inspector 가 말줄임으로 뭉개진다).
        // 두 도크의 합이 작업 영역 폭의 절반을 넘으면 같은 비율로 줄여 가운데 영역을 남긴다. `Editor.PanelContentColumns`(default_layout 시나리오)가 지킨다.
        float32       leftWidth  = MathUtil::max( Internal::kLeftDockMinColumns * column, width * Internal::kLeftDockRatio );
        float32       rightWidth = MathUtil::max( Internal::kRightDockMinColumns * column, width * Internal::kRightDockRatio );
        const float32 sideLimit  = width * Internal::kMaxSideDockRatio;
        if ( leftWidth + rightWidth > sideLimit )
        {
            const float32 shrink = sideLimit / ( leftWidth + rightWidth );
            leftWidth *= shrink;
            rightWidth *= shrink;
        }
        // 아래 도크 높이는 비율이 아니라 글자 높이의 배수다. 비율이면 창 높이에 따라 Output Log 가 몇 줄 보일지가 달라져 낮은 창에서 한두 줄만 남는다.
        // 배수에는 탭 줄 · 로그 툴바 · 명령 입력 줄이 든다. 남는 로그 줄은 `Editor.PanelContentLines`(default_layout 시나리오)가 지킨다.
        // 창이 너무 낮으면 가운데 영역이 사라지지 않게 절반에서 멈춘다.
        const float32                    bottomHeight = Internal::kBottomDockTextLines * textCellSize._y;
        optional<EditorDefaultDockSplit> split{ std::in_place };
        split->_leftRatio   = leftWidth / width;
        split->_rightRatio  = rightWidth / ( width - leftWidth ); // 오른쪽 비율은 왼쪽을 뺀 나머지에 대한 값이다
        split->_bottomRatio = MathUtil::min( bottomHeight / height, Internal::kMaxBottomDockRatio );
        return split;
    }

    bool EditorDockLayout::applyDefaultDockLayout( uint32 dockspaceID )
    {
        const ImGuiID id = dockspaceID;
        // 작업 영역(`WorkSize`)은 앞 프레임의 사이드 바로 정해진다 — 첫 프레임은 메뉴 · 툴바가 없는 창 전체다. 그 크기로 나눈 뒤 다음 프레임에 비율로 늘리면
        // 칸이 앞 프레임에 무엇이 그려졌느냐에 따라 화소 하나씩 달랐다(체인에서 넷 플레이 단계 뒤 screen 골든). 이번 프레임에 이미 그린 메뉴 · 툴바까지 뺀
        // 크기(`GetBuildWorkRect` — 둘은 도크스페이스보다 먼저 그린다)로 한 번에 나누고, 크기 맞춤의 기준도 그 크기로 둔다.
        const ImVec2                           workSize = static_cast<ImGuiViewportP*>( ImGui::GetMainViewport() )->GetBuildWorkRect().GetSize();
        const optional<EditorDefaultDockSplit> split =
            computeDefaultDockSplit( float2{ workSize.x, workSize.y }, float2{ ImGui::CalcTextSize( "0" ).x, ImGui::GetTextLineHeightWithSpacing() } );
        if ( split.has_value() == false )
            return false; // 창이 다시 커진 프레임에 나눈다
        _lastDockspaceWidth  = workSize.x;
        _lastDockspaceHeight = workSize.y;

        ImGui::DockBuilderRemoveNode( id );
        ImGui::DockBuilderAddNode( id, ImGuiDockNodeFlags_DockSpace );
        ImGui::DockBuilderSetNodeSize( id, workSize );

        ImGuiID                  dockMain = id;
        ImGuiID                  dockLeft{ 0 };
        ImGuiID                  dockRight{ 0 };
        ImGuiID                  dockBottom{ 0 };
        [[maybe_unused]] ImGuiID dockTop{ 0 };

        ImGui::DockBuilderSplitNode( dockMain, ImGuiDir_Left, split->_leftRatio, &dockLeft, &dockMain );
        ImGui::DockBuilderSplitNode( dockMain, ImGuiDir_Right, split->_rightRatio, &dockRight, &dockMain );
        ImGui::DockBuilderSplitNode( dockMain, ImGuiDir_Down, split->_bottomRatio, &dockBottom, &dockMain );

        // 패널마다 제가 밝힌 영역(`EditorPanel::getDefaultDockSlot`)에 등록된 제목으로 붙인다. 제목을 여기 따로 적으면 패널 쪽에서 제목이 바뀔 때
        // `DockBuilderDockWindow` 가 모르는 이름을 조용히 받아 그 패널이 떠 있는 창이 된다(프리팹 오버라이드 도구가 씬 뷰를 덮었다).
        // 씬 뷰와 게임 뷰는 같은 영역의 탭이다(유니티 기본). 앞 탭은 Scene(`CenterFront`)이다. 붙인 순서로는 정해지지 않는다. ImGui 는 새 탭 가운데
        // 마지막 것을 고르기 때문이다. 그래서 패널을 그린 뒤 `updateDefaultTabSelection` 이 포커스로 고른다.
        const EditorDockLayoutInternal::DefaultDockNodes nodes{ dockLeft, dockRight, dockMain, dockBottom };
        for ( const EditorPanelCollectionSubsystem::Entry& entry : EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().getPanels() )
        {
            const ImGuiID slotDockID = entry._pInstance != nullptr ? EditorDockLayoutInternal::findSlotDockID( entry._pInstance->getDefaultDockSlot(), nodes ) : 0;
            if ( slotDockID != 0 )
                ImGui::DockBuilderDockWindow( EditorPanelTitles::makeWindowID( entry._title.c_str() ).c_str(), slotDockID );
        }

        ImGui::DockBuilderFinish( id );
        _bFrontTabPending   = SW_TRUE;
        _frontTabFrameCount = 0;
        return true;
    }

    const ImGuiDockNode* EditorDockLayout::findMainDockspace()
    {
        const ImGuiViewport* pMain       = ImGui::GetMainViewport();
        ImGuiDockContext&    dockContext = ImGui::GetCurrentContext()->DockContext;
        for ( int32 nodeIndex = 0; nodeIndex < dockContext.Nodes.Data.Size; ++nodeIndex )
        {
            const ImGuiDockNode* pNode     = static_cast<const ImGuiDockNode*>( dockContext.Nodes.Data[nodeIndex].val_p );
            const bool           bMainRoot = pNode != nullptr && pNode->ParentNode == nullptr && pNode->IsDockSpace() && pNode->HostWindow != nullptr &&
                                             pNode->HostWindow->Viewport == pMain;
            if ( bMainRoot )
                return pNode;
        }
        return nullptr;
    }

    void EditorDockLayout::collectVisibleLeaves( const ImGuiDockNode* pNode, vector<const ImGuiDockNode*>& outListLeaf )
    {
        if ( pNode == nullptr || pNode->IsVisible == false )
            return;
        if ( pNode->IsLeafNode() )
        {
            outListLeaf.push_back( pNode );
            return;
        }
        collectVisibleLeaves( pNode->ChildNodes[0], outListLeaf );
        collectVisibleLeaves( pNode->ChildNodes[1], outListLeaf );
    }

    // 배치 파일과 패널 가시성(windows.json · 이름 붙인 레이아웃)의 저장과 복원
    // 이 파일만 읽으므로 여기서 정의하고 헤더에는 선언하지 않는다.
    /**
     * @brief `-gv_editorOpenPanel=<id>` 는 그 패널 하나만 열고 나머지는 닫습니다. `-gv_editorOpenPanel=all` 이면 전부 엽니다.
     * @details 하나만 열기는 화면 캡처용이다. 전부 띄우면 서로를 가려 마지막에 등록된 것이 위로 오므로 원하는 패널이 캡처에
     *          나오지 않는다. 전부 열기는 `-gv_editorPanelDump` 가 도구 패널까지 측정하게 하려는 것이다. 도구 패널은 기본이 닫힘이라
     *          덤프가 기본 레이아웃의 다섯 개만 본다. 그래서 전부 열기는 기본 도킹을 적용하지 않고 모두 떠 있는 창으로 둔다.
     *          어느 쪽이든 저장된 레이아웃을 읽지도 쓰지도 않는다. 저장하면 그 가시성이 `windows.json` 에 굳어, 다음 실행부터
     *          그 패널만 열린다.
     *          id 는 패널의 `SW_EDITOR_PANEL` 이 정한 값이다(예: `render_targets`, `profiler`, `material`).
     */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_editorOpenPanel, "", "시작할 때 이 id 의 패널 하나만 연다, all 이면 전부 연다 (비우면 사용 안 함)" );

    bool EditorDockLayout::isPanelOverrideActive() const
    {
        return gv_editorOpenPanel.get().empty() == false;
    }

    bool EditorDockLayout::isOpeningAllPanels()
    {
        return StringUtil::equals( gv_editorOpenPanel.get(), EditorDockLayoutInternal::kOpenAllPanels, TextCase::IgnoreCase );
    }

    bool EditorDockLayout::storeNamedLayout( string_view name, const AbsolutePath& folder, string_view imguiINIText ) const
    {
        string safeName;
        if ( EditorLayoutStore::sanitizeName( name, safeName ) == false )
            return false;
        const AbsolutePath targetFolder = folder.empty() ? EditorLayoutStore::getDefaultFolder() : folder;
        if ( targetFolder.empty() )
            return false;

        const bool bSaved = EditorLayoutStore::save( targetFolder, safeName, imguiINIText, EditorDockLayoutInternal::captureVisibility() );
        if ( bSaved )
            SW_LOG_INFO_ID( "EditorDockLayout.SavedLayout", "Saved layout '%#' to %#", safeName.c_str(), targetFolder.c_str() );
        else
            SW_LOG_WARNING_ID( "EditorDockLayout.CouldNotSaveLayout", "Could not save layout '%#' to %#", safeName.c_str(), targetFolder.c_str() );
        return bSaved;
    }

    bool EditorDockLayout::requestLoadNamedLayout( string_view name, const AbsolutePath& folder )
    {
        string safeName;
        if ( EditorLayoutStore::sanitizeName( name, safeName ) == false )
            return false;
        const AbsolutePath sourceFolder = folder.empty() ? EditorLayoutStore::getDefaultFolder() : folder;
        if ( EditorLayoutStore::load( sourceFolder, safeName, _pendingLayoutINI, _pendingLayoutVisibility ) == false )
        {
            SW_LOG_WARNING_ID( "EditorDockLayout.LayoutNotFound", "Layout '%#' was not found in %#", safeName.c_str(), sourceFolder.c_str() );
            return false;
        }
        _bLayoutPending = SW_TRUE;
        return true;
    }

    void EditorDockLayout::initializePersistencePaths()
    {
        _imguiINIPath        = {};
        _panelVisibilityPath = {};

        const AbsolutePath imguiPath   = EditorPaths::resolveEditorStateFile( EditorPaths::kImguiINIFileName );
        const AbsolutePath windowsPath = EditorPaths::resolveEditorStateFile( EditorPaths::kPanelVisibilityFileName );
        if ( imguiPath.empty() || windowsPath.empty() )
        {
            SW_LOG_WARNING_ID( "EditorDockLayout.FailedResolveSavedEditor", "Failed to resolve build/State/Editor - layout will not persist." );
            return;
        }

        _imguiINIPath        = imguiPath;
        _panelVisibilityPath = windowsPath;
        SW_LOG_TRACE_ID( "EditorDockLayout.LayoutPersistenceDir", "Layout persistence dir: %#", imguiPath.getParent().c_str() );
    }

    void EditorDockLayout::loadPanelVisibility()
    {
        const EditorPanelCollectionSubsystem& panelManager = EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>();

        // 진단 스위치가 켜져 있으면 저장된 가시성을 읽지 않는다. 도구 패널은 기본이 닫힘이고
        // windows.json 도 닫힘으로 기억하므로, 등록 시점에 열어 두어도 여기서 곧바로 닫힌다.
        if ( isOpeningAllPanels() )
        {
            for ( const EditorPanelCollectionSubsystem::Entry& entry : panelManager.getPanels() )
            {
                if ( entry._pInstance != nullptr )
                    entry._pInstance->setOpen( true );
            }
            SW_LOG_INFO_ID( "EditorDockLayout.GvEditorOpenPanelAllOpened", "gv_editorOpenPanel=all: opened every registered panel (windows.json restore skipped)." );
            return;
        }

        // 하나만 연다. 모두 열면 서로를 가려서 원하는 패널이 화면 캡처에 나오지 않는다.
        if ( isPanelOverrideActive() )
        {
            bool bFound = false;
            for ( const EditorPanelCollectionSubsystem::Entry& entry : panelManager.getPanels() )
            {
                if ( entry._pInstance == nullptr )
                    continue;
                const bool bMatch = ( entry._id == gv_editorOpenPanel.get() );
                entry._pInstance->setOpen( bMatch );
                bFound = bFound || bMatch;
            }
            if ( bFound )
                SW_LOG_INFO_ID( "EditorDockLayout.GvEditorOpenPanelOpenedOnly", "gv_editorOpenPanel: opened only the '%#' panel.", gv_editorOpenPanel.get().c_str() );
            else
                SW_LOG_WARNING_ID( "EditorDockLayout.GvEditorOpenPanelNoPanel", "gv_editorOpenPanel: no panel named '%#' - everything starts closed.", gv_editorOpenPanel.get().c_str() );
            return;
        }

        // 저장 경로가 없는 헤드리스 에디터(단위 테스트)는 사용자의 레이아웃과 무관하게 등록된 기본 가시성(코어는 열림, 도구는 닫힘)과 기본 도킹 배치를 쓴다.
        if ( _panelVisibilityPath.empty() )
            return;

        // 처음 실행이면 파일이 없다(등록한 기본 가시성 그대로). 깨진 파일은 키와 함께 오류를 남기고 지금 상태로 둔다.
        EditorPanelVisibility visibility;
        const ReadResult      visibilityResult = visibility.loadFromFile( _panelVisibilityPath );
        if ( visibilityResult != ReadResult::Read )
        {
            if ( visibilityResult == ReadResult::Invalid )
                SW_LOG_WARNING_ID( "EditorDockLayout.PanelVisibilityFileNot", "Panel visibility file is not valid - panels keep their registered visibility: %#", _panelVisibilityPath.c_str() );
            return;
        }

        for ( const EditorPanelCollectionSubsystem::Entry& entry : panelManager.getPanels() )
        {
            if ( entry._pInstance == nullptr )
                continue;
            // 적지 않은 패널은 지금 상태 그대로다.
            bool bOpen = entry._pInstance->isOpen();
            if ( visibility.tryGetOpen( entry._id, bOpen ) )
                entry._pInstance->setOpen( bOpen );
        }

        SW_LOG_TRACE_ID( "EditorDockLayout.RestoredPanelVisibility", "Restored panel visibility from %#", _panelVisibilityPath.c_str() );
    }

    void EditorDockLayout::savePanelVisibility() const
    {
        // 스위치로 정한 가시성(전부 열기, 하나만 열기)을 사용자의 레이아웃으로 굳히지 않는다. 스위치를 한 번 켰다고
        // 다음 실행부터 모든 패널이 열리거나 그 패널 하나만 열려서는 안 된다.
        if ( _panelVisibilityPath.empty() == false && isPanelOverrideActive() == false )
        {
            if ( EditorDockLayoutInternal::captureVisibility().saveToFile( _panelVisibilityPath ) )
                SW_LOG_TRACE_ID( "EditorDockLayout.SavedPanelVisibility", "Saved panel visibility to %#", _panelVisibilityPath.c_str() );
            else
                SW_LOG_WARNING_ID( "EditorDockLayout.FailedWritePanelVisibility", "Failed to write the panel visibility file: %#", _panelVisibilityPath.c_str() );
        }
    }
} // namespace sw::editor
