// 캐릭터 편집 창의 그리기 · 입력입니다(MVVM View 쪽). 문서 · 미리보기 씬 동기화 · 썸네일 · 감시 값은 `Model/CharacterEditorPanelScene.cpp` 다.
#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/CharacterEditorPanel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Common/GUI/Panel/EditorPreviewViewport.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridLayout.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/Character/Socket/SocketSet.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterBodyProfileCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <imgui.h>
#include <algorithm>

namespace sw::editor
{
    namespace
    {
        struct CharacterEditorPanelInternal
        {
            static constexpr float32  kDragSpeed            = 0.005f;
            static constexpr float32  kRotationDragSpeed    = 0.5f;
            static constexpr int32    kLayerUp              = 1;  ///< 피부 층 한 칸 위(목록 뒤가 위다)
            static constexpr int32    kLayerDown            = -1; ///< 피부 층 한 칸 아래
            static constexpr float32  kPathButtonsColumns   = 32.0f;
            static constexpr float32  kBoneTreeLines        = 10.0f;
            static constexpr float32  kPresetListLines      = 5.0f;
            static constexpr float32  kExplanationListLines = 7.0f;
            static constexpr EditorPx kPreviewHeight{ 260.0f };        ///< 미리보기 뷰포트 높이(96 DPI 픽셀)
            static constexpr EditorPx kCustomizationReserve{ 150.0f }; ///< 꾸미기 머리글이 펼쳐졌을 때 뷰포트 아래에 남기는 높이(머리글 + 슬라이더 몇 줄, 96 DPI 픽셀)
            static constexpr float32  kUVDragSpeed = 0.002f;           ///< 체액 경로 점을 끄는 빠르기(UV)

            /**
             * @brief 데이터 형식 @p TDef 의 칸 @p pProperty 가 받는 범위(`PROPERTY( Min · Max )`)입니다. 이 패널의 슬라이더 칸은 모두 양 끝을 적는다.
             * @details 파일을 읽는 쪽이 같은 범위로 거절하므로 에디터가 따로 정하지 않는다.
             */
            template <typename TDef>
            static PropertyGridNumericRange getDataRange( const utf8* pProperty )
            {
                const PropertyGridNumericRange range = PropertyGridLayout::getNumericRange( TDef::StaticType()->requireCodeProperty( hashed_string( pProperty ) ), ObjectAddress{ nullptr } );
                SW_ASSERT( range._bHasClampMin && range._bHasClampMax );
                return range;
            }

            /** @brief 데이터 속성 글의 수입니다. 읽지 못하면(빈 칸) 0 입니다 — 고치는 칸이 0 에서 시작한다. */
            static float32 readFloat( const string& text )
            {
                float32 value = 0.0f;
                (void)StringUtil::parseFloat( text, value );
                return value;
            }

            /** @brief 입력칸의 글을 이름으로 바꿉니다. 비어 있으면 빈 이름입니다. */
            static hashed_string makeName( const utf8* pText )
            {
                return pText[0] == '\0' ? hashed_string{} : hashed_string( string_view( pText ) );
            }

            /**
             * @brief 이름 고르기 콤보입니다. 바뀌었으면 true 이고 @p outName 에 고른 이름이 담깁니다. 첫 항목은 빈 이름입니다.
             * @param collectNames `void( vector<hashed_string>& )` — 콤보가 열린 프레임에만 부른다(닫힌 프레임마다 목록을 짓지 않는다. 람다는 이 성능 이득 때문이다)
             */
            template <typename TCollectNames>
            static bool drawNameCombo( const utf8* pLabel, const hashed_string& current, const TCollectNames& collectNames, hashed_string& outName,
                                       const utf8* pFirstNameMark = nullptr )
            {
                bool bChanged = false;
                if ( const EditorMenuScope combo = EditorWidgets::beginCombo( pLabel, current.empty() ? "(none)" : current.c_str() ) )
                {
                    vector<hashed_string> listName;
                    collectNames( listName );
                    if ( EditorWidgets::drawSelectable( { "(none)", current.empty() } ) )
                    {
                        outName  = hashed_string{};
                        bChanged = true;
                    }
                    bool bFirstName = true;
                    for ( const hashed_string& name : listName )
                    {
                        const bool bSelected = name == current;
                        if ( EditorWidgets::drawSelectable( { name.c_str(), bSelected } ) )
                        {
                            outName  = name;
                            bChanged = true;
                        }
                        if ( bFirstName && pFirstNameMark != nullptr )
                            EditorAutomationMarks::record( pFirstNameMark ); // 자동화가 첫 이름을 누를 자리
                        bFirstName = false;
                    }
                }
                return bChanged;
            }

            /** @brief 미리보기 뷰포트의 오빗 거리입니다. 미리보기 시나리오가 휠 줌(`EditorWheel`)을 단언하는 데 쓴다. 패널이 없으면 false 입니다. */
            [[nodiscard]] static bool readPreviewOrbitDistance( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const CharacterEditorPanel* pPanel = EditorPanelWatch::findPanel<CharacterEditorPanel, false>();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getPreviewViewport().getOrbitDistance() );
                return true;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    EditInteraction CharacterEditorPanel::readEditInteraction() const
    {
        // 위젯 끌기 · 기즈모 끌기 · 몸 표면 층 끌기 가운데 하나라도 쥐고 있으면 편집이 한 구간이다
        const bool bHolding = EditorWidgets::getEditInteraction() == EditInteraction::Continuous || _gizmo.isDragging() || _bBodyPickDrag == SW_TRUE;
        return bHolding ? EditInteraction::Continuous : EditInteraction::Commit;
    }

    void CharacterEditorPanel::drawDocumentContent()
    {
        using PackDataState = CharacterEditorViewModel::PackDataState;
        _document.flushEdits(); // 지난 그리기에 놓은 끌기는 여기서 되돌리기 한 단계로 오른다
        _document.ensurePackData();
        if ( _document.getPaths()._rigPath.empty() )
            _bRigPreview = SW_FALSE; // 리그가 없는 게임으로 바뀌면 켜 둔 단추도 내린다
        beginPreviewFrame();
        updateFocusedDocument();
        pollThumbnailCapture();
        if ( _document.getPackDataState() == PackDataState::Ready )
            ensureDocumentLoaded(); // 팩 데이터가 경로 칸을 채운 뒤에 읽는다
        if ( _document.getPackDataState() == PackDataState::Missing )
        {
            fixed_string<constant::buffer::kMax512> hint;
            formatTruncated( hint, "This game has no character editor data (%#)", _document.getPackDataPath() );
            EditorWidgets::drawEmptyHint( hint.c_str() );
            return;
        }
        if ( _document.getPackDataState() == PackDataState::Invalid )
        {
            EditorWidgets::drawEmptyHint( _document.getPackDataMessage().c_str() );
            return;
        }
        _document.ensureKindTable();
        _document.pollExternalChange( getLoadedAssetPath() );
        drawFileRow();
        drawHistoryRow();
        if ( _document.getStatus().empty() == false )
            EditorThemeUtil::textWarning( _document.getStatus().c_str() );
        if ( _document.hasExternalChange() )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ), "A socket file was changed on disk while this window has unsaved edits." );
            if ( EditorWidgets::drawInlineButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "ReloadFromDiskDiscardEdits" ) } ) && _document.reloadSocketFile( getLoadedAssetPath() ) == false )
                SW_LOG_WARNING_ID( "CharacterEditorPanel.CharacterEditorSocketFile", "Character Editor: the socket file '%#' could not be reloaded - the edits stay", getLoadedAssetPath().c_str() ); // 까닭은 상태 줄에 남았다
        }
        ImGui::Separator();

        Published& published              = _published;
        published._boneCount              = _document.getSkeleton().getBoneCount();
        published._socketCount            = static_cast<uint32>( _document.getSocketModel().getSockets().getSockets().size() );
        published._statusSet              = _document.getStatus().empty() ? 0u : 1u;
        published._presetCount            = static_cast<uint32>( _document.getPresetStore().getPresets().size() );
        published._equippedSlotCount      = _document.countEquippedSlots();
        const SocketDef* pPublishedSocket = _document.getSocketModel().findSocket( _document.getSelectedSocket() );
        published._selectedSocketX        = pPublishedSocket != nullptr ? pPublishedSocket->_translation._x : 0.0f;

        if ( const EditorTabScope tabBar = EditorWidgets::beginTabBar( "##CharacterEditorTabs" ) )
        {
            // 표지는 탭이 열렸든 아니든 탭 머리에 남긴다(자동화가 탭 제목을 눌러 고른다)
            const auto drawTab = [this]( const utf8* pLabel, const utf8* pMark, void ( CharacterEditorPanel::*pDrawTab )() )
            {
                const EditorTabScope tab = EditorWidgets::beginTabItem( pLabel );
                EditorAutomationMarks::record( pMark );
                if ( tab )
                    ( this->*pDrawTab )();
            };
            drawTab( SW_LOCKEY( "EdPlugin", "Sockets" ), "charactereditor.tab.sockets", &CharacterEditorPanel::drawSocketTab );
            drawTab( SW_LOCKEY( "EdPlugin", "Skeleton" ), "charactereditor.tab.skeleton", &CharacterEditorPanel::drawSkeletonTab );
            drawTab( SW_LOCKEY( "EdPlugin", "Appearance" ), "charactereditor.tab.appearance", &CharacterEditorPanel::drawAppearanceTab );
            drawTab( SW_LOCKEY( "EdPlugin", "BodyTab" ), "charactereditor.tab.body", &CharacterEditorPanel::drawBodyTab );
            // 미리보기는 탭 하나다 — 다른 탭의 줄을 밀지 않고, 가려진 탭은 그리지 않는다(뷰포트를 부른 프레임만 렌더한다).
            drawTab( SW_LOCKEY( "EdPlugin", "Preview" ), "charactereditor.tab.preview", &CharacterEditorPanel::drawPreviewTab );
        }
    }

    void CharacterEditorPanel::drawPreviewTab()
    {
        if ( _document.isDatabaseLoaded() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "LoadTheAppearanceDataAppearanceTabToDress" ) );
            return;
        }
        syncPreviewBody();
        gatherPreview();
        const PreviewViewState& preview = _previewState;
        if ( preview._bHasAnimator )
            drawAnimationControls();
        if ( _document.getPaths()._rigPath.empty() == false )
        {
            EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdPlugin", "PreviewConstraintRig" ) }, _bRigPreview );
            EditorAutomationMarks::record( "charactereditor.rigPreview" );
        }
        const AppearanceSelection& selection = _document.getAppearanceModel().getSelection();
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "WearingOnBasePreset", TextArgumentList().addText( "wearing", selection._listSlot.empty() ? "none" : "selection" ).addText( "basePresetID", selection._basePresetID.empty() ? _document.getPreviewPresetID().c_str() : selection._basePresetID.c_str() ).addInteger( "appearance", static_cast<int64>( preview._assembleCount ) ) ).c_str() );
        const float2  available = float2{ ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y };
        const float32 minHeight = CharacterEditorPanelInternal::kPreviewHeight.toScreen();
        // 뷰포트가 남은 높이를 모두 차지하면 슬라이더가 늘 접힌 아래로 밀려 스크롤 없이는 닿지 못한다 — 펼쳐졌을 때는 아래 몇 줄 자리를 남긴다.
        const float32 reserve        = _bCustomizationOpen ? CharacterEditorPanelInternal::kCustomizationReserve.toScreen() : 0.0f;
        const float32 viewportHeight = available._y - reserve;
        syncPreviewGizmo();
        drawPreviewViewport( float2{ available._x, viewportHeight > minHeight ? viewportHeight : minHeight }, _gizmo.hasMouse() );
        _gizmo.draw( *this );
        recordGizmoMark();
        EditorAutomationMarks::record( "charactereditor.previewScene" );
        drawBodyPickOverlay();
        // 모은 선(소켓 축 · 관통 점)을 뷰포트 이미지 위에 긋는다. 관통 점 십자 하나는 선 셋이다.
        const EditorPreviewViewport& viewport = getPreviewViewport();
        const float2                 position = viewport.getImagePosition();
        const float2                 size     = viewport.getImageSize();
        _published._penetrationMarkCount      = 0;
        const bool bHasImage                  = size._x > 0.0f && size._y > 0.0f;
        if ( preview._bHasBody && bHasImage )
        {
            float4x4 viewProjection{};
            float3   eye{};
            viewport.computeViewProjection( size._x / size._y, viewProjection, eye );
            (void)EditorViewportVisualizer::drawLines( ImGui::GetWindowDrawList(), viewProjection, position, size, preview._listSocketAxisLine );
            _published._penetrationMarkCount = EditorViewportVisualizer::drawLines( ImGui::GetWindowDrawList(), viewProjection, position, size, preview._listPenetrationLine ) / 3u;
        }
        // 슬라이더는 뷰포트 아래에 둔다 — 모습이 바뀌는 것을 보며 끈다.
        const EditorTreeNodeScope customizationHeader = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdPlugin", "CustomizeReleaseASliderToRefit" ), EditorTreeNodeFlags::DefaultOpen } );
        _bCustomizationOpen                           = customizationHeader.isOpen();
        if ( _bCustomizationOpen )
            drawCustomizationSliders( selection );
        else
            _bCustomizationActive = SW_FALSE;
    }

    void CharacterEditorPanel::recordGizmoMark()
    {
        // 시나리오가 기즈모 가운데(화면 평면 이동 손잡이)를 끌 수 있게 표시 오브젝트의 화면 자리를 적는다.
        if ( EditorAutomationMarks::isEnabled() == false || _bGizmoPlaced == SW_FALSE )
            return;
        const EditorPreviewViewport& viewport = getPreviewViewport();
        const float2                 position = viewport.getImagePosition();
        const float2                 size     = viewport.getImageSize();
        if ( size._x <= 0.0f || size._y <= 0.0f )
            return;
        float4x4 viewProjection{};
        float3   eye{};
        viewport.computeViewProjection( size._x / size._y, viewProjection, eye );
        ImVec2 screen{};
        if ( EditorViewportProjectionUtil::projectPoint( viewProjection, _placedGizmoWorld.getTranslation(), position, size, screen ) == false )
            return;
        const float32 half = ImGui::GetFontSize() * 0.25f;
        EditorAutomationMarks::recordRect( "charactereditor.gizmoCenter", float2{ screen.x - half, screen.y - half }, float2{ screen.x + half, screen.y + half } );
    }

    void CharacterEditorPanel::drawAnimationControls()
    {
        const vector<hashed_string>& listClipName = _document.getClipNames();
        if ( listClipName.empty() )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "NoAnimationClipsIn", TextArgumentList().addText( "clipFolder", _document.getPaths()._animationSet.c_str() ) ).c_str() );
            return;
        }
        const hashed_string selectedClip = _document.getSelectedClip();
        EditorChrome::setNextItemWidthColumns( 32.0f );
        if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##PreviewClip", selectedClip.empty() ? "(select a clip)" : selectedClip.c_str() ) )
        {
            bool bFirst = true;
            for ( const hashed_string& name : listClipName )
            {
                if ( EditorWidgets::drawSelectable( { name.c_str(), name == selectedClip } ) )
                    _document.selectClip( name );
                if ( bFirst )
                    EditorAutomationMarks::record( "charactereditor.clip.first" ); // 자동화가 첫 클립을 누를 자리
                bFirst = false;
            }
        }
        EditorAutomationMarks::record( "charactereditor.clip" );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( "Loop##PreviewClip" ) );
        EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "Loop" ), "Loop##PreviewClip" ) }, _bClipLoop );
        const hashed_string& clip = _document.getSelectedClip();
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( clip.empty() );
            if ( EditorWidgets::drawInlineButton( { EditorButtonShape::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "Play" ), "Play##PreviewClip" ) } ) )
            {
                if ( playPreviewClip() )
                    _document.clearStatus();
                else
                    _document.setStatus( SW_LOCKEY( "EdPlugin", "CharEdClipPlayFailed" ) );
            }
            EditorAutomationMarks::record( "charactereditor.playClip" );
        }
        if ( EditorWidgets::drawInlineButton( { EditorButtonShape::Text, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "Stop" ), "Stop##PreviewClip" ) } ) )
            stopPreviewClip();
    }

    void CharacterEditorPanel::drawFileRow()
    {
        EditorChrome::setNextItemWidthColumns( -CharacterEditorPanelInternal::kPathButtonsColumns );
        CharacterEditorPaths& paths = _document.editPaths();
        (void)EditorWidgets::drawAssetPathField( "##SocketPath", paths._socketPath, "sockets file", SocketSet::kExtension, nullptr ); // 콘텐츠 브라우저에서 끌어 놓을 수 있다
        if ( EditorWidgets::drawInlineButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "Load" ) } ) )
        {
            // 연 문서면 다시 읽고, 다른 파일이면 포커스로 넘겨 문서 바꾸기 길(미저장 확인 · 열린 경로는 기반)로 연다.
            const string_view fieldPath( paths._socketPath.c_str() );
            if ( fieldPath == string_view( getLoadedAssetPath() ) )
                reloadDocument();
            else if ( canAcceptDocumentPath( fieldPath ) )
                CharacterEditorViewModel::focusSocketFile( fieldPath );
            else
                _document.setStatus( SW_LOCKEY( "EdPlugin", "CharEdNotASocketFile" ) );
        }
        EditorAutomationMarks::record( "charactereditor.loadSockets" );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( canSaveDocument() == false );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "charactereditor", nullptr );
        }
        if ( EditorWidgets::drawInlineButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "New" ) } ) )
            _document.clearSockets();
        if ( canSaveDocument() )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "(modified)" );
        }
    }

    void CharacterEditorPanel::drawHistoryRow()
    {
        // 창의 되돌리기 줄은 이것 하나다. 소켓 · 포즈 · 외형 · 몸 데이터 편집이 모두 창 스택에 올라 Ctrl+Z · History 창과 같은 차례로 되돌린다(언리얼 · Godot 에셋 편집기도 창 단위다).
        drawUndoRedoButtons( "charactereditor" );
    }

    void CharacterEditorPanel::drawSocketTab()
    {
        // 목록(왼쪽) · 고른 소켓의 상세(오른쪽) 두 칸이 남은 높이를 모두 쓴다 — 언리얼 스켈레톤 에디터의 소켓 트리 · 디테일 배치. 예전에는 7 줄 고정 목록 아래에 상세를 쌓아
        // 소켓이 많으면 목록이 잘리고 창 아래 반이 비었다(ui_audit 36).
        constexpr ImGuiTableFlags kSplitFlags = ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV;
        const EditorTableScope    table       = EditorWidgets::beginTable( "##SocketSplit", { EditorTableColumn::stretch( "##List", 0.35f ), EditorTableColumn::stretch( "##Detail", 0.65f ) },
                                                                           kSplitFlags, EditorSize{ EditorWidth::inherit(), EditorHeight::fill() } );
        if ( table.isOpen() == false )
            return;
        ImGui::TableNextColumn();
        drawSocketList();
        ImGui::TableNextColumn();
        const SocketDef* pSelected = _document.getSocketModel().findSocket( _document.getSelectedSocket() );
        if ( pSelected != nullptr )
        {
            const SocketDef selected = *pSelected; // 편집이 표를 바꾸므로 복사본으로 그린다
            drawSocketDetail( selected );
        }
        else
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorCharacterEditor", "SocketNoSelection" ) );
        }
        drawSocketIssues();
    }

    void CharacterEditorPanel::drawSocketIssues()
    {
        for ( const string& issue : _document.getSocketModel().pollIssues() )
        {
            EditorThemeUtil::textWarning( issue.c_str() );
        }
    }

    void CharacterEditorPanel::drawSocketList()
    {
        const utf8* const pAdd = SW_LOCKEY( "EditorCharacterEditor", "AddSocketButton" );
        EditorWidth::fillLeaving( EditorChrome::measureSmallButton( pAdd ) + ImGui::GetStyle().ItemSpacing.x ).applyToNextItem();
        EditorWidgets::inputTextWithHint( SW_WIDGET_ID( "##NewSocketName" ), SW_LOCKEY( "EditorCharacterEditor", "NewSocketHint" ), _newName );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, pAdd } ) )
            _document.addSocket( CharacterEditorPanelInternal::makeName( _newName.c_str() ) );

        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##SocketList", EditorSize::inherit(), ImGuiChildFlags_Borders ) )
        {
            bool bFirst = true;
            for ( const SocketDef& socket : _document.getSocketModel().getSockets().getSockets() )
            {
                const bool bSelected = socket._name == _document.getSelectedSocket();
                if ( EditorWidgets::drawSelectable( { socket._name.c_str(), bSelected } ) )
                {
                    _document.selectSocket( socket._name );
                    _renameBuffer = socket._name.c_str();
                }
                if ( bFirst )
                {
                    EditorAutomationMarks::record( "charactereditor.socket.first" );
                    bFirst = false;
                }
            }
        }
    }

    void CharacterEditorPanel::drawSocketDetail( const SocketDef& socket )
    {
        const hashed_string name    = socket._name;
        SocketEditModel&    sockets = _document.getSocketModel();

        EditorChrome::setNextItemWidthColumns( 24.0f );
        EditorWidgets::inputText( SW_WIDGET_ID( "##Rename" ), _renameBuffer );
        if ( EditorWidgets::drawInlineButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "Rename" ) } ) )
            _document.renameSocket( name, CharacterEditorPanelInternal::makeName( _renameBuffer.c_str() ) );
        if ( EditorWidgets::drawInlineButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "Mirror" ) } ) )
            _document.mirrorSocket( name );
        if ( EditorWidgets::drawInlineButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
        {
            _document.removeSocket( name );
            return;
        }

        string parent{ socket._parent.c_str() }; // 뼈 이름이 곧 키라 길이 상한이 없는 글로 고친다
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "Parent" ) );
        if ( EditorWidgets::inputText( SW_WIDGET_ID( "##Parent" ), parent, ImGuiInputTextFlags_EnterReturnsTrue ) )
            _document.reportEdit( sockets.setParent( name, CharacterEditorPanelInternal::makeName( parent.c_str() ) ) );

        hashed_string pickedKind;
        if ( CharacterEditorPanelInternal::drawNameCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "Kind" ), "Kind" ), socket._kind, [&sockets]( vector<hashed_string>& outListName )
        { outListName = sockets.getKindTable().getKinds(); }, pickedKind ) )
            _document.reportEdit( sockets.setKind( name, pickedKind ) );

        float3 translation = socket._translation;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "Translation" ) );
        if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Translation" ), &translation._x, CharacterEditorPanelInternal::kDragSpeed ) )
            _document.reportEdit( sockets.setTranslation( name, translation ) );

        float3 degrees = socket._rotation.getEulerAngles() * MathUtil::kRadianToDegree;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "Rotation" ) );
        if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Rotation" ), &degrees._x, CharacterEditorPanelInternal::kRotationDragSpeed ) )
            _document.reportEdit( sockets.setRotationDegrees( name, degrees ) );

        float3 scale = socket._scale;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "Scale" ) );
        if ( EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Scale" ), &scale._x, CharacterEditorPanelInternal::kDragSpeed ) )
            _document.reportEdit( sockets.setScale( name, scale ) );

        SocketAnchor anchor = socket._anchor;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "Anchor" ) );
        if ( EditorWidgets::comboEnum( SW_WIDGET_ID( "##Anchor" ), anchor ) )
            _document.reportEdit( sockets.setAnchor( name, anchor ) );

        string previewMesh{ socket._previewMesh };
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "PreviewMesh" ) );
        if ( EditorWidgets::drawAssetPathField( "##Previewmesh", previewMesh, nullptr, nullptr, nullptr, true )._bSubmitted ) // 콘텐츠 브라우저에서 끌어 놓을 수 있다
            _document.reportEdit( sockets.setPreviewMesh( name, previewMesh ) );
    }

    void CharacterEditorPanel::drawSkeletonTab()
    {
        EditorChrome::setNextItemWidthColumns( -CharacterEditorPanelInternal::kPathButtonsColumns );
        CharacterEditorPaths& paths = _document.editPaths();
        (void)EditorWidgets::drawAssetPathField( "##SkeletonPath", paths._skeletonPath, "skeleton", nullptr, nullptr );
        if ( EditorWidgets::drawInlineButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "LoadSkeleton" ) } ) )
            _document.loadSkeleton();
        EditorAutomationMarks::record( "charactereditor.loadSkeleton" );

        ImGui::Separator();
        if ( _document.getSkeleton().getBoneCount() == 0 )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "LoadASkeletonToSeeItsBones" ) );
            return;
        }
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##BoneTree", EditorSize{ EditorWidth::inherit(), EditorHeight::lines( CharacterEditorPanelInternal::kBoneTreeLines ) }, ImGuiChildFlags_Borders ) )
        {
            // 부모가 늘 앞에 있으므로(`Skeleton`) 뒤에서부터 앞 형제로 이어 붙이면 형제가 스켈레톤 순서가 된다. 본마다 전체를 훑는 O(n²) 와 노드마다의 벡터 할당을 한 번 훑기로 줄인다.
            const Skeleton& skeleton  = _document.getSkeleton();
            const uint32    boneCount = skeleton.getBoneCount();
            _listBoneFirstChild.clear(); // 비운 뒤 늘리면 모든 칸이 새 값으로 채워진다(저장 공간은 그대로)
            _listBoneFirstChild.resize( boneCount, constant::invalid_index::kInt32 );
            _listBoneNextSibling.clear();
            _listBoneNextSibling.resize( boneCount, constant::invalid_index::kInt32 );
            int32 firstRoot = constant::invalid_index::kInt32;
            for ( uint32 index = boneCount; index-- > 0; )
            {
                const int32 parentIndex     = skeleton.getBone( index )._parentIndex;
                int32&      head            = parentIndex < 0 ? firstRoot : _listBoneFirstChild[static_cast<uint32>( parentIndex )];
                _listBoneNextSibling[index] = head;
                head                        = static_cast<int32>( index );
            }
            for ( int32 rootIndex = firstRoot; rootIndex >= 0; rootIndex = _listBoneNextSibling[static_cast<uint32>( rootIndex )] )
            {
                drawBoneNode( static_cast<uint32>( rootIndex ) );
            }
        }
    }

    void CharacterEditorPanel::drawBoneNode( uint32 boneIndex )
    {
        const hashed_string bone       = _document.getSkeleton().getBone( boneIndex )._name;
        const int32         firstChild = _listBoneFirstChild[boneIndex];

        EditorTreeNodeDesc desc{ EditorTreeNodeShape::Node, bone.c_str(), EditorTreeNodeFlags::OpenOnArrow | EditorTreeNodeFlags::DefaultOpen | EditorTreeNodeFlags::SpanAvailWidth, bone.c_str() };
        desc._bLeaf = firstChild < 0;
        const EditorIDScope       idScope( static_cast<int32>( boneIndex ) );
        const EditorTreeNodeScope node = EditorWidgets::drawTreeNode( desc );
        if ( node.isOpen() )
        {
            for ( int32 childIndex = firstChild; childIndex >= 0; childIndex = _listBoneNextSibling[static_cast<uint32>( childIndex )] )
            {
                drawBoneNode( static_cast<uint32>( childIndex ) );
            }
        }
    }

    void CharacterEditorPanel::drawAppearanceTab()
    {
        drawAppearanceDataRow();
        // 데이터 프리셋 내보내기는 데이터 줄 바로 아래 — 씬이 쓰는 결과물이라 창을 열면 보이는 자리에 둔다.
        drawDataPresetRow();
        ImGui::Separator();
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "SelectionBasePresetBodySlotsCustomizationValues" ) );
        AppearanceEditModel&      appearance = _document.getAppearanceModel();
        const AppearanceSelection selection  = appearance.getSelection();
        drawSelectionHeader( selection );
        ImGui::Separator();
        drawSlotRows( selection );
        ImGui::Separator();
        drawCustomizationRows( selection );

        ImGui::Separator();
        drawExplanation();
        drawFitCheck();
        drawPresetRow();
    }

    void CharacterEditorPanel::drawBodyTab()
    {
        // MVVM: 그리기마다 한 번 모으고(ViewModel), 상태만 읽어 그리며, 바꿀 때는 이름 붙은 명령을 부른다.
        AppearanceEditModel& appearance = _document.getAppearanceModel();
        gatherBodyTab();
        const BodyCustomizationViewState& state = _bodyState;
        _document.openBodyData( state._bodyShapes ); // 고친 파일은 다시 읽지 않는다
        _published._bodyDataDirty           = _document.isBodyDataUnsaved() ? 1u : 0u;
        _published._bodyDataSerializeMicros = _document.getBodyDataSerializeMicros();
        _published._bodyLayerCount          = static_cast<uint32>( state._listLayer.size() );
        _published._bodyHiddenSlotCount     = static_cast<uint32>( std::count_if( state._listSlot.begin(), state._listSlot.end(), []( const BodyCustomizationViewState::SlotRow& row )
            { return row._bHidden == SW_TRUE; } ) );
        if ( _document.isDatabaseLoaded() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "LoadTheItemsFileAndTheAppearanceFolder" ) );
            return;
        }

        // 슬롯 숨김 — 투구 숨기기처럼 장비는 그대로 두고 외형 · 몸 채널만 뺀다.
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "BodySlotVisibility" ) );
        for ( const BodyCustomizationViewState::SlotRow& row : state._listSlot )
        {
            bool                bHidden = row._bHidden == SW_TRUE;
            const EditorIDScope idScope( row._slot.c_str() );
            if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, "##hidden", &bHidden } ) )
                (void)appearance.setSlotHidden( row._slot, bHidden );
            if ( row._item.empty() == false )
                EditorAutomationMarks::record( "charactereditor.body.slot.equipped" ); // 입은 칸의 숨김 — 자동화가 누를 자리(같은 프레임의 첫 것이 남는다)
            ImGui::SameLine();
            ImGui::TextUnformatted( row._slot.c_str() );
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", row._item.empty() ? "-" : row._item.c_str() );
        }
        EditorAutomationMarks::record( "charactereditor.body.slots" );
        ImGui::Separator();

        drawBodyDataRow();
        ImGui::Separator();
        drawBodyChannelRows( state );
        ImGui::Separator();
        drawBodySectionRows( state );
        ImGui::Separator();
        drawSkinLayerRows( state );
        ImGui::Separator();
        drawBodyDynamicsPreview( state );
        ImGui::Separator();
        drawBodyProfileRows( state );
    }

    void CharacterEditorPanel::drawBodyDataRow()
    {
        // 되돌리기는 창 위의 되돌리기 줄(`drawHistoryRow`)이 한다. 몸 데이터 세 파일의 편집도 창 스택에 고친 차례대로 오른다.
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _document.isBodyDataUnsaved() == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "BodyDataSave" ) } ) )
                (void)_document.saveBodyData( getAssetWriter() ); // 실패 까닭은 상태 줄에 남는다
        }
        EditorAutomationMarks::record( "charactereditor.body.dataSave" );
        if ( _document.isBodyDataUnsaved() )
        {
            ImGui::SameLine();
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ), "%s", SW_LOCKEY( "EdPlugin", "BodyDataUnsaved" ) );
        }
    }

    void CharacterEditorPanel::drawBodyChannelRows( const BodyCustomizationViewState& state )
    {
        using Internal            = CharacterEditorPanelInternal;
        BodyDataEditModel& shapes = _document.getBodyShapesModel();
        // 몸 채널 — 장비 · 프로필 · 슬라이더를 모은 값과 이 몸의 매핑(스켈레톤마다 *.bodyshape.xml). 매핑은 이 파일에서 고친다.
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "BodyChannels" ) );
        if ( state._listChannel.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "BodyChannelsEmpty" ) );
            return;
        }
        {
            const EditorTableScope table = EditorWidgets::beginTable( "##BodyChannels", 4, ImGuiTableFlags_SizingStretchProp );
            if ( table.isOpen() == false )
                return;
            for ( const BodyCustomizationViewState::ChannelRow& row : state._listChannel )
            {
                const EditorIDScope idScope( row._channel.c_str() );
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted( row._channel.c_str() );
                ImGui::TableNextColumn();
                ImGui::Text( "%.3f", row._value );
                ImGui::TableNextColumn();
                const utf8* pMapping = row._mapping == BodyChannelMapping::Mapped      ? SW_LOCKEY( "EdPlugin", "BodyChannelMapped" )
                                     : row._mapping == BodyChannelMapping::Unsupported ? SW_LOCKEY( "EdPlugin", "BodyChannelUnsupported" )
                                                                                       : SW_LOCKEY( "EdPlugin", "BodyChannelMissing" );
                if ( row._mapping == BodyChannelMapping::Missing )
                    ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", pMapping ); // 상태 색은 상태에만 — 매핑이 없으면 로드 오류다
                else
                    ImGui::TextDisabled( "%s", pMapping );
                ImGui::TableNextColumn();
                {
                    const EditorChromeScope  disabledScope = EditorChrome::beginDisabled( shapes.isOpen() == false );
                    const BodyDataElementKey arrAxis[]     = {
                        BodyDataElementKey{ "Axis", "name", string( row._channel.c_str() ) }
                    };
                    if ( row._mapping == BodyChannelMapping::Missing )
                    {
                        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "ChannelMap" ) } ) )
                            (void)BodyCustomizationViewModel::addAxis( shapes, row._channel );
                        ImGui::SameLine();
                        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "ChannelUnsupported" ) } ) )
                            (void)BodyCustomizationViewModel::declareUnsupported( shapes, row._channel );
                    }
                    else if ( shapes.hasElement( arrAxis ) )
                    {
                        // 축 범위 — 슬라이더 값이 [min, max] 안에서 본 · 모프로 옮겨진다. 끄는 동안 한 되돌리기 단계.
                        float32 arrRange[2] = { Internal::readFloat( shapes.readAttribute( arrAxis, "min" ) ), Internal::readFloat( shapes.readAttribute( arrAxis, "max" ) ) };
                        if ( EditorWidgets::dragFloat2( SW_WIDGET_ID( "##range" ), arrRange, Internal::kDragSpeed ) )
                        {
                            (void)BodyCustomizationViewModel::setAxisValue( shapes, row._channel, "min", arrRange[0] );
                            (void)BodyCustomizationViewModel::setAxisValue( shapes, row._channel, "max", arrRange[1] );
                        }
                    }
                }
            }
        }
        EditorAutomationMarks::record( "charactereditor.body.channels" );
    }

    void CharacterEditorPanel::drawBodySectionRows( const BodyCustomizationViewState& state )
    {
        BodyDataEditModel& visuals = _document.getVisualsModel();
        // 염색 구간 — 별칭 · 묶음 · 염색 여부와 해석이 건 염색 채널 수. 뷰포트에서 집으면 그 구간 줄을 고르고, 드라이브를 고르면 그 include · exclude 가 고르는 구간을 강조한다.
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "DyeSections" ) );
        if ( state._listSection.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "DyeSectionsEmpty" ) );
            return;
        }
        bool bPickingSections = _bBodyPicking == SW_TRUE && _bodyPickLayer == constant::invalid_index::kUint32;
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdPlugin", "PickSection" ), &bPickingSections } ) )
        {
            _bBodyPicking  = bPickingSections ? SW_TRUE : SW_FALSE;
            _bodyPickLayer = constant::invalid_index::kUint32;
        }
        EditorAutomationMarks::record( "charactereditor.body.pickSection" );
        ImGui::SameLine();
        const utf8* pDriveLabel = _bodyHighlightDrive < state._listDrive.size() ? state._listDrive[_bodyHighlightDrive]._label.c_str() : SW_LOCKEY( "EdPlugin", "HighlightNone" );
        if ( const EditorMenuScope combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPlugin", "HighlightDrive" ), "HighlightDrive" ), pDriveLabel ) )
        {
            if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EdPlugin", "HighlightNone" ), _bodyHighlightDrive >= state._listDrive.size() } ) )
                _bodyHighlightDrive = constant::invalid_index::kUint32;
            for ( uint32 drive = 0; drive < static_cast<uint32>( state._listDrive.size() ); ++drive )
            {
                if ( EditorWidgets::drawSelectable( { state._listDrive[drive]._label.c_str(), drive == _bodyHighlightDrive } ) )
                    _bodyHighlightDrive = drive;
                if ( drive == 0 )
                    EditorAutomationMarks::record( "charactereditor.body.highlight.first" );
            }
        }
        EditorAutomationMarks::record( "charactereditor.body.highlight" );
        const EditorTableScope table = EditorWidgets::beginHeaderTable( "##DyeSections",
                                                                        { { SW_LOCKEY( "EdPlugin", "ColumnSection" ) },
                                                                          { SW_LOCKEY( "EdPlugin", "ColumnAlias" ) },
                                                                          { SW_LOCKEY( "EdPlugin", "ColumnGroups" ) },
                                                                          { SW_LOCKEY( "EdPlugin", "ColumnDyeable" ) },
                                                                          { SW_LOCKEY( "EdPlugin", "ColumnDyeChannels" ) } },
                                                                        ImGuiTableFlags_SizingStretchProp );
        if ( table.isOpen() == false )
            return;
        for ( uint32 index = 0; index < static_cast<uint32>( state._listSection.size() ); ++index )
        {
            const BodyCustomizationViewState::SectionRow& row = state._listSection[index];
            const EditorIDScope                           idScope( static_cast<int32>( index ) );
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            // 강조는 데이터 선택이다 — 강조색은 고른 줄 · 드라이브가 고른 구간에만(앱 화면 규칙).
            if ( EditorWidgets::drawSelectable( { row._section.c_str(), _bodySelectedSection == index || row._bHighlighted == SW_TRUE, EditorSelectableFlags::SpanAllColumns | EditorSelectableFlags::AllowOverlap } ) )
                _bodySelectedSection = index;
            ImGui::TableNextColumn();
            {
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( visuals.isOpen() == false );
                string                  alias{ row._alias.c_str() };
                EditorWidth::fill().applyToNextItem();
                EditorWidgets::inputText( SW_WIDGET_ID( "##alias" ), alias );
                if ( ImGui::IsItemDeactivatedAfterEdit() )
                    (void)BodyCustomizationViewModel::setSectionAlias( visuals, row, alias.c_str() );
                ImGui::TableNextColumn();
                string groups{ row._groups.c_str() };
                EditorWidth::fill().applyToNextItem();
                EditorWidgets::inputText( SW_WIDGET_ID( "##groups" ), groups );
                if ( ImGui::IsItemDeactivatedAfterEdit() )
                    (void)BodyCustomizationViewModel::setSectionGroups( visuals, row, StringUtil::replace( groups.c_str(), " ", "" ) );
                ImGui::TableNextColumn();
                bool bDyeable = row._bDyeable == SW_TRUE;
                if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, "##dyeable", &bDyeable } ) )
                    (void)BodyCustomizationViewModel::setSectionDyeable( visuals, row, bDyeable );
            }
            ImGui::TableNextColumn();
            ImGui::Text( "%u", row._dyeCount );
        }
    }

    void CharacterEditorPanel::drawBodyProfileRows( const BodyCustomizationViewState& state )
    {
        using Internal              = CharacterEditorPanelInternal;
        BodyDataEditModel& profiles = _document.getBodyProfilesModel();
        if ( state._bodyProfile.empty() )
            return;
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( profiles.isOpen() == false );
            // 지글 — 리그의 Jiggle 노드 묶음마다 물성. 파생 프로필에서 고치면 그 프로필에 덮어쓰기 원소가 생긴다(상속 표가 group 으로 합친다).
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "JiggleGroups" ) );
            for ( const BodyCustomizationViewState::JiggleRow& row : state._listJiggle )
            {
                const RigJiggleGroupParams& params = row._params;
                const EditorIDScope         idScope( params._group.c_str() );
                ImGui::TextUnformatted( params._group.c_str() );
                struct JiggleField
                {
                    const utf8* _pAttribute;
                    const utf8* _pProperty;
                    float32     _value;
                };
                const JiggleField arrField[] = {
                    {      "stiffness",    "_stiffness",          params._stiffness},
                    {        "damping",      "_damping",            params._damping},
                    {   "gravityScale", "_gravityScale",       params._gravityScale},
                    {"maxSwingDegrees",     "_maxSwing", params._maxSwing.degrees()},
                    {   "impulseScale", "_impulseScale",       params._impulseScale}
                };
                for ( const JiggleField& field : arrField )
                {
                    const PropertyGridNumericRange range = Internal::getDataRange<RigJiggleGroupParams>( field._pProperty );
                    float32                        value = field._value;
                    bool                           bChanged{};
                    {
                        const EditorIDScope idScope2( field._pAttribute );
                        EditorWidgets::drawPropertyRowLabel( field._pAttribute ); // 이름은 데이터 칸 이름이다(파일과 같은 철자)
                        bChanged = EditorWidgets::sliderFloat( SW_WIDGET_ID( "##value" ), &value, static_cast<float32>( range._clampMin ), static_cast<float32>( range._clampMax ) );
                    }
                    if ( bChanged )
                        (void)BodyCustomizationViewModel::setJiggleValue( profiles, state._bodyProfile, params._group, field._pAttribute, value );
                }
            }
            EditorAutomationMarks::record( "charactereditor.body.jiggle" );
            ImGui::Separator();

            // 주름 — 표정이 주름 마스크 채널을 얼마나 켜는지.
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "Wrinkles" ) );
            const PropertyGridNumericRange intensityRange = Internal::getDataRange<CharacterBodyProfileDef>( "_wrinkleIntensity" );
            const PropertyGridNumericRange maskRange      = Internal::getDataRange<WrinkleRegionDef>( "_mask" );
            const PropertyGridNumericRange weightRange    = Internal::getDataRange<WrinkleSourceDef>( "_weight" );
            float32                        intensity      = state._wrinkleIntensity;
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "WrinkleIntensity" ) );
            if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##wrinkleIntensity" ), &intensity, static_cast<float32>( intensityRange._clampMin ), static_cast<float32>( intensityRange._clampMax ) ) )
                (void)BodyCustomizationViewModel::setWrinkleIntensity( profiles, state._bodyProfile, intensity );
            for ( const BodyCustomizationViewState::WrinkleRow& row : state._listWrinkle )
            {
                const WrinkleRegionDef& region = row._region;
                const EditorIDScope     idScope( region._region.c_str() );
                ImGui::TextUnformatted( region._region.c_str() );
                ImGui::SameLine();
                int32 mask = static_cast<int32>( region._mask );
                EditorWidgets::drawInlineLabel( "mask" ); // 데이터 칸 이름
                if ( EditorWidgets::sliderInt( SW_WIDGET_ID( "##mask" ), &mask, static_cast<int32>( maskRange._clampMin ), static_cast<int32>( maskRange._clampMax ) ) )
                    (void)BodyCustomizationViewModel::setWrinkleMask( profiles, state._bodyProfile, region._region, static_cast<uint32>( mask ) );
                for ( const WrinkleSourceDef& source : region._listSource )
                {
                    float32 weight = source._weight;
                    bool    bWeightChanged{};
                    {
                        const EditorIDScope idScope2( source._expression.c_str() );
                        EditorWidgets::drawPropertyRowLabel( source._expression.c_str() ); // 표정 이름은 데이터 이름이다
                        bWeightChanged = EditorWidgets::sliderFloat( SW_WIDGET_ID( "##weight" ), &weight, static_cast<float32>( weightRange._clampMin ), static_cast<float32>( weightRange._clampMax ) );
                    }
                    if ( bWeightChanged )
                        (void)BodyCustomizationViewModel::setWrinkleWeight( profiles, state._bodyProfile, region._region, source._expression, weight );
                }
            }
            ImGui::Separator();

            // 체액 경로 — 얼굴 UV 위 흐름 길(점 둘 이상)과 흐름 값.
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "FluidPaths" ) );
            for ( const BodyCustomizationViewState::FluidRow& row : state._listFluid )
            {
                const EditorIDScope idScope( row._name.c_str() );
                ImGui::TextUnformatted( row._name.c_str() );
                vector<float2> listPoint = row._listPathPoint;
                bool           bChanged  = false;
                for ( size_t point = 0; point < listPoint.size(); ++point )
                {
                    const EditorIDScope idScope2( static_cast<int32>( point ) );
                    bChanged = EditorWidgets::dragFloat2( SW_WIDGET_ID( "##point" ), &listPoint[point]._x, Internal::kUVDragSpeed, 0.0f, 1.0f ) || bChanged;
                }
                if ( bChanged )
                    (void)BodyCustomizationViewModel::setFluidPath( profiles, state._bodyProfile, row._name, listPoint );
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "FluidAddPoint" ) } ) && listPoint.empty() == false )
                {
                    listPoint.push_back( listPoint.back() );
                    (void)BodyCustomizationViewModel::setFluidPath( profiles, state._bodyProfile, row._name, listPoint );
                }
                ImGui::SameLine();
                {
                    const EditorChromeScope disabledInnerScope = EditorChrome::beginDisabled( listPoint.size() <= 2 );
                    if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "FluidRemovePoint" ) } ) )
                    {
                        listPoint.pop_back();
                        (void)BodyCustomizationViewModel::setFluidPath( profiles, state._bodyProfile, row._name, listPoint );
                    }
                }
                struct FluidField
                {
                    const utf8* _pAttribute;
                    const utf8* _pProperty;
                    float32     _value;
                    float32     _speed;
                };
                const FluidField arrField[] = {
                    {"ratePerSecond", "_ratePerSecond", row._ratePerSecond,   Internal::kDragSpeed},
                    {        "speed",         "_speed",         row._speed, Internal::kUVDragSpeed},
                    {       "radius",        "_radius",        row._radius, Internal::kUVDragSpeed}
                };
                for ( const FluidField& field : arrField )
                {
                    const PropertyGridNumericRange range = Internal::getDataRange<BodyFluidDef>( field._pProperty );
                    float32                        value = field._value;
                    bool                           bValueChanged{};
                    {
                        const EditorIDScope idScope2( field._pAttribute );
                        EditorWidgets::drawPropertyRowLabel( field._pAttribute ); // 데이터 칸 이름
                        bValueChanged = EditorWidgets::dragFloat( SW_WIDGET_ID( "##value" ), &value, field._speed, static_cast<float32>( range._clampMin ), static_cast<float32>( range._clampMax ) );
                    }
                    if ( bValueChanged )
                        (void)BodyCustomizationViewModel::setFluidValue( profiles, state._bodyProfile, row._name, field._pAttribute, value );
                }
            }
            EditorAutomationMarks::record( "charactereditor.body.fluids" );
        }
    }

    void CharacterEditorPanel::drawBodyPickOverlay()
    {
        const EditorPreviewViewport& viewport = getPreviewViewport();
        const float2                 position = viewport.getImagePosition();
        const float2                 size     = viewport.getImageSize();
        const bool                   bNoImage = size._x <= 0.0f || size._y <= 0.0f;
        if ( bNoImage || _previewState._bHasBody == false )
            return;
        float4x4 viewProjection{};
        float3   eye{};
        viewport.computeViewProjection( size._x / size._y, viewProjection, eye );
        (void)EditorViewportVisualizer::drawLines( ImGui::GetWindowDrawList(), viewProjection, position, size, _previewState._listPickLine );
        dropStalePickLayer();
        if ( _bBodyPicking == SW_FALSE )
            return;
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "PickActiveHint" ) );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "PickCancel" ) } ) || EditorInputGUI::wasCancelPressed() )
        {
            _bBodyPicking = SW_FALSE;
            return;
        }
        const EditorPointerState pointer       = EditorInputGUI::getPointerState();
        const float2&            mouse         = pointer._position;
        const bool               bInsideImage  = mouse._x >= position._x && mouse._y >= position._y && mouse._x < position._x + size._x && mouse._y < position._y + size._y;
        const bool               bDown         = pointer.isDown( EditorMouseButton::Left );
        const bool               bPress        = bInsideImage && bDown && _gizmo.hasMouse() == false;
        const bool               bPlacingLayer = _bodyPickLayer != constant::invalid_index::kUint32;
        // 구간 고르기는 누른 프레임 한 번, 층 배치는 누른 동안 계속 따라간다.
        const bool bPickFrame = bPlacingLayer || pointer.wasPressed( EditorMouseButton::Left );
        if ( bPress == false || bPickFrame == false )
        {
            if ( _bBodyPickDrag == SW_TRUE && bDown == false )
                _bBodyPickDrag = SW_FALSE; // 끌기가 끝났다. 다음 그리기의 `flushEdits` 가 한 단계로 올린다
            return;
        }
        Ray ray{};
        if ( EditorViewportProjectionUtil::makeMouseRay( viewProjection.inverse(), position, size, ray ) )
            pickBodySurface( ray );
    }

    void CharacterEditorPanel::drawSkinLayerRows( const BodyCustomizationViewState& state )
    {
        const AppearanceDatabase& database   = _document.getDatabase();
        AppearanceEditModel&      appearance = _document.getAppearanceModel();
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "SkinLayers" ) );
        if ( const EditorMenuScope combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPlugin", "AddSkinLayer" ), "AddSkinLayer" ), "" ) )
        {
            bool bPlaceableMarked = false;
            for ( size_t index = 0; index < state._listAvailableLayer.size(); ++index )
            {
                const hashed_string& layer = state._listAvailableLayer[index];
                if ( EditorWidgets::drawSelectable( { layer.c_str() } ) )
                    (void)BodyCustomizationViewModel::addSkinLayer( appearance, database, layer );
                if ( index == 0 )
                    EditorAutomationMarks::record( "charactereditor.body.addLayer.first" );
                const SkinLayerDef* pDef       = database.getSkinLayers().findLayer( layer );
                const bool          bPlaceable = pDef != nullptr && pDef->_bPlaceable;
                if ( bPlaceableMarked == false && bPlaceable )
                {
                    EditorAutomationMarks::record( "charactereditor.body.addLayer.placeable" ); // 배치 집기를 켤 수 있는 첫 층(문신 · 흉터)
                    bPlaceableMarked = true;
                }
            }
        }
        EditorAutomationMarks::record( "charactereditor.body.addLayer" );
        if ( state._listLayer.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "SkinLayersEmpty" ) );
            return;
        }
        dropStalePickLayer();
        // 목록 뒤가 위다 — 위층부터 그려 위가 위에 보이게 한다.
        for ( size_t reverse = state._listLayer.size(); reverse > 0; --reverse )
        {
            const uint32                                index = static_cast<uint32>( reverse - 1 );
            const BodyCustomizationViewState::LayerRow& row   = state._listLayer[index];
            SkinLayerValue                              value = row._value;
            const EditorIDScope                         idScope( static_cast<int32>( index ) );
            bool                                        bVisible = value._bHidden == SW_FALSE;
            if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, "##visible", &bVisible } ) )
            {
                value._bHidden = bVisible ? SW_FALSE : SW_TRUE;
                (void)appearance.setSkinLayer( index, value );
            }
            ImGui::SameLine();
            ImGui::TextUnformatted( value._layer.c_str() );
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", row._category.c_str() );
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "MoveUp" ) } ) )
                (void)appearance.moveSkinLayer( index, CharacterEditorPanelInternal::kLayerUp );
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "MoveDown" ) } ) )
                (void)appearance.moveSkinLayer( index, CharacterEditorPanelInternal::kLayerDown );
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdPlugin", "RemoveSkinLayer" ) } ) )
                (void)appearance.removeSkinLayer( index );

            // 색 — 견본 묶음이 있으면 견본 단추만(염색과 같은 팔레트), 없으면 자유 색.
            if ( row._listSwatch.empty() )
            {
                if ( EditorWidgets::colorEdit4( SW_WIDGET_ID( "##color" ), &value._color._r, ImGuiColorEditFlags_NoInputs ) )
                    (void)appearance.setSkinLayer( index, value );
            }
            for ( size_t swatch = 0; swatch < row._listSwatch.size(); ++swatch )
            {
                const float4& color = row._listSwatch[swatch];
                {
                    const EditorIDScope idScope2( static_cast<int32>( swatch ) );
                    if ( ImGui::ColorButton( "##swatch", ImVec4( color._x, color._y, color._z, color._w ) ) )
                    {
                        value._color = SRGBColor{ color._x, color._y, color._z, color._w };
                        (void)appearance.setSkinLayer( index, value );
                    }
                }
                ImGui::SameLine();
            }
            ImGui::NewLine();
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "LayerOpacity" ), SW_LOCKEY( "EdPlugin", "LayerOpacityTooltip" ) );
            if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##opacity" ), &value._opacity, 0.0f, 1.0f ) )
                (void)appearance.setSkinLayer( index, value );
            if ( row._bPlaceable == SW_TRUE )
            {
                // 표면 집기 배치 — 켜고 미리보기 탭에서 몸을 누르고 끈다(맞은 UV 가 층 가운데가 된다).
                const bool bPlacing = _bBodyPicking == SW_TRUE && _bodyPickLayer == index;
                if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EdPlugin", "PickPlaceLayer" ), bPlacing, EditorSelectableFlags::None, EditorWidth::measured( ImGui::CalcTextSize( SW_LOCKEY( "EdPlugin", "PickPlaceLayer" ) ).x ) } ) )
                {
                    _bBodyPicking    = bPlacing ? SW_FALSE : SW_TRUE;
                    _bodyPickLayer   = bPlacing ? constant::invalid_index::kUint32 : index;
                    _bodyPickLayerID = bPlacing ? hashed_string{} : value._layer;
                }
                if ( index == 0 || reverse == state._listLayer.size() )
                    EditorAutomationMarks::record( "charactereditor.body.placeLayer" );
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "LayerOffset" ), SW_LOCKEY( "EdPlugin", "LayerOffsetTooltip" ) );
                bool bChanged = EditorWidgets::dragFloat2( SW_WIDGET_ID( "##offset" ), &value._offset._x, CharacterEditorPanelInternal::kDragSpeed, 0.0f, 1.0f );
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "LayerScale" ), SW_LOCKEY( "EdPlugin", "LayerScaleTooltip" ) );
                bChanged = EditorWidgets::dragFloat2( SW_WIDGET_ID( "##scale" ), &value._scale._x, CharacterEditorPanelInternal::kDragSpeed, SkinLayerValue::kMinScale, SkinLayerValue::kMaxScale ) || bChanged;
                EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPlugin", "LayerRotation" ), SW_LOCKEY( "EdPlugin", "LayerRotationTooltip" ) );
                float32 rotationDegrees = value._rotation.degrees();
                if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##rotation" ), &rotationDegrees, CharacterEditorPanelInternal::kRotationDragSpeed, -SkinLayerValue::kMaxRotation, SkinLayerValue::kMaxRotation ) )
                {
                    value._rotation = Radians::fromDegrees( rotationDegrees );
                    bChanged        = true;
                }
                bool bMirror = value._bMirror == SW_TRUE;
                if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdPlugin", "LayerMirror" ), &bMirror } ) )
                {
                    value._bMirror = bMirror ? SW_TRUE : SW_FALSE;
                    bChanged       = true;
                }
                if ( bChanged )
                    (void)appearance.setSkinLayer( index, value );
            }
        }
    }

    void CharacterEditorPanel::drawBodyDynamicsPreview( const BodyCustomizationViewState& state )
    {
        using PreviewAction = BodyCustomizationViewModel::PreviewAction;
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "BodyDynamics" ) );
        if ( state._bHasBody == SW_FALSE || state._bodyProfile.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPlugin", "BodyDynamicsNoProfile" ) );
            return;
        }
        // 미리보기 단추는 몸만 바꾼다(기록 없음) — 맞음은 지글, 울기 · 침은 체액 방아쇠, 지우기는 화장 번짐.
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "PreviewHit" ) } ) )
            postBodyPreview( { PreviewAction::Hit, {}, SW_FALSE } );
        EditorAutomationMarks::record( "charactereditor.body.hit" );
        for ( const hashed_string& trigger : state._listFluidTrigger )
        {
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, trigger.c_str() } ) ) // 단추 이름은 데이터의 방아쇠 이름(Cry · Drool)이다
                postBodyPreview( { PreviewAction::Fluid, trigger, SW_FALSE } );
        }
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "ClearSmears" ) } ) )
            postBodyPreview( { PreviewAction::ClearSmears, {}, SW_FALSE } );
        // 동작 태그 시험(달리기 · 공격) — 몸에 태그를 켜 지글 동작 배율을 걸고, 켠 동안 걸음 간격마다 착지 충격을 준다.
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "ActionTagTest" ) );
        bool bAnyActive = false;
        for ( const BodyCustomizationViewState::ActionRow& action : state._listAction )
        {
            bool bActive = action._bActive == SW_TRUE;
            ImGui::SameLine();
            bool bToggled{};
            {
                const EditorIDScope idScope( action._tag.c_str() );
                EditorWidgets::drawInlineLabel( action._tag.c_str() ); // 태그 이름은 데이터 이름이다
                bToggled = EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, "##tag", &bActive } );
            }
            if ( bToggled )
                postBodyPreview( { PreviewAction::ActionTag, action._tag, static_cast<uint8>( bActive ? SW_TRUE : SW_FALSE ) } );
            bAnyActive = bAnyActive || bActive;
        }
        EditorAutomationMarks::record( "charactereditor.body.actionTest" );
        (void)_bodyStepTimer.update( RealSeconds{ ImGui::GetIO().DeltaTime } ); // 남았는지는 아래 isActive 로 본다
        if ( bAnyActive && _bodyStepTimer.isActive() == false )
        {
            postBodyPreview( { PreviewAction::Step, {}, SW_FALSE } );
            _bodyStepTimer.start( BodyCustomizationViewModel::kPreviewStepSeconds );
        }
        if ( const EditorTableScope table = EditorWidgets::beginTable( "##BodyDynamicsValues", 2, ImGuiTableFlags_SizingStretchProp ) )
        {
            const auto drawValue = []( const utf8* pLabel, float32 value )
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted( pLabel );
                ImGui::TableNextColumn();
                ImGui::Text( "%.3f", value );
            };
            drawValue( SW_LOCKEY( "EdPlugin", "FootLift" ), state._footLift );
            drawValue( SW_LOCKEY( "EdPlugin", "PupilSize" ), state._pupilSize );
            drawValue( SW_LOCKEY( "EdPlugin", "EyeLight" ), state._eyeLuminance );
            drawValue( SW_LOCKEY( "EdPlugin", "JiggleDisplacement" ), state._jiggleDisplacement );
            drawValue( SW_LOCKEY( "EdPlugin", "FluidWetness" ), state._fluidWetness );
            drawValue( SW_LOCKEY( "EdPlugin", "SmearDilution" ), state._smearDilution );
        }
    }

    void CharacterEditorPanel::drawAppearanceDataRow()
    {
        const AppearanceDatabase& database = _document.getDatabase();
        EditorChrome::setNextItemWidthColumns( -CharacterEditorPanelInternal::kPathButtonsColumns );
        CharacterEditorPaths& paths = _document.editPaths();
        (void)EditorWidgets::drawAssetPathField( "##ItemsPath", paths._itemsPath, "appearance items", nullptr, nullptr );
        EditorChrome::setNextItemWidthColumns( -CharacterEditorPanelInternal::kPathButtonsColumns );
        EditorWidgets::inputText( SW_WIDGET_ID( "##AppearanceFolder" ), paths._appearanceFolder );
        if ( EditorWidgets::drawInlineButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "LoadData" ) } ) )
            _document.loadAppearanceData();
        EditorAutomationMarks::record( "charactereditor.loadData" );
        if ( _document.isDatabaseLoaded() )
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdPluginFormat", "SlotsSetsPresets", TextArgumentList().addInteger( "slotsCount", static_cast<int64>( database.getSlotCatalog().getSlots().size() ) ).addInteger( "setsCount", static_cast<int64>( database.getSets().getSets().size() ) ).addInteger( "presetsCount", static_cast<int64>( database.getPresets().getPresets().size() ) ) ).c_str() );
        else
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "LoadTheItemsFileAndTheAppearanceFolder" ) );
    }

    void CharacterEditorPanel::drawSelectionHeader( const AppearanceSelection& selection )
    {
        const AppearanceDatabase& database   = _document.getDatabase();
        AppearanceEditModel&      appearance = _document.getAppearanceModel();
        string                    text; // 칸의 글이 곧 id 라 길이 상한이 없는 글로 고친다
        if ( _document.isDatabaseLoaded() )
        {
            hashed_string pickedPreset;
            const bool    bPresetPicked = CharacterEditorPanelInternal::drawNameCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "BasePreset" ), "Base preset" ), selection._basePresetID,
                                                                                       [&database]( vector<hashed_string>& outListName )
               {
                for ( const CharacterAppearanceDef& preset : database.getPresets().getPresets() )
                {
                    outListName.push_back( preset._id );
                }
            },
                                                                                       pickedPreset, "charactereditor.basePreset.first" );
            EditorAutomationMarks::record( "charactereditor.basePreset" );
            if ( bPresetPicked )
                (void)appearance.setBasePreset( pickedPreset ); // 같은 값이면 false 이고 그대로 둔다
        }
        else
        {
            text = selection._basePresetID.c_str();
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "BasePreset" ) );
            if ( EditorWidgets::inputText( SW_WIDGET_ID( "##Basepreset" ), text, ImGuiInputTextFlags_EnterReturnsTrue ) )
                (void)appearance.setBasePreset( CharacterEditorPanelInternal::makeName( text.c_str() ) ); // 같은 값이면 false 이고 그대로 둔다
        }
        text = selection._bodyType.c_str();
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "BodyType" ) );
        if ( EditorWidgets::inputText( SW_WIDGET_ID( "##Bodytype" ), text, ImGuiInputTextFlags_EnterReturnsTrue ) )
            (void)appearance.setBodyType( CharacterEditorPanelInternal::makeName( text.c_str() ) ); // 같은 값이면 false 이고 그대로 둔다
        text = selection._bodyShape.c_str();
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "BodyShape" ) );
        if ( EditorWidgets::inputText( SW_WIDGET_ID( "##Bodyshape" ), text, ImGuiInputTextFlags_EnterReturnsTrue ) )
            (void)appearance.setBodyShape( CharacterEditorPanelInternal::makeName( text.c_str() ) ); // 같은 값이면 false 이고 그대로 둔다
        text = selection._face.c_str();
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginField", "Face" ) );
        if ( EditorWidgets::inputText( SW_WIDGET_ID( "##Face" ), text, ImGuiInputTextFlags_EnterReturnsTrue ) )
            (void)appearance.setFace( CharacterEditorPanelInternal::makeName( text.c_str() ) ); // 같은 값이면 false 이고 그대로 둔다
    }

    void CharacterEditorPanel::drawSlotRows( const AppearanceSelection& selection )
    {
        const AppearanceDatabase& database   = _document.getDatabase();
        AppearanceEditModel&      appearance = _document.getAppearanceModel();
        ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "Slots" ) );
        if ( _document.isDatabaseLoaded() == false )
        {
            string text; // 칸의 글이 곧 아이템 id 라 길이 상한이 없는 글로 고친다
            for ( const AppearanceSlotRequest& request : selection._listSlot )
            {
                const EditorIDScope idScope( request._slot.c_str() );
                text = request._itemID.c_str();
                EditorWidgets::drawPropertyRowLabel( request._slot.c_str() ); // 이름표는 칸 앞에(칸에 주면 오른쪽에 붙는다)
                if ( EditorWidgets::inputText( SW_WIDGET_ID( "##item" ), text, ImGuiInputTextFlags_EnterReturnsTrue ) )
                    (void)appearance.setSlotItem( request._slot, CharacterEditorPanelInternal::makeName( text.c_str() ) ); // 같은 값이면 false 이고 그대로 둔다
            }
            EditorWidgets::inputText( SW_WIDGET_ID( "##NewSlot" ), _newName );
            if ( EditorWidgets::drawInlineButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "AddSlot" ) } ) )
                (void)appearance.setSlotItem( CharacterEditorPanelInternal::makeName( _newName.c_str() ), hashed_string{} ); // 이미 있으면 false 이고 그대로 둔다
            return;
        }

        // 세트 고르기는 칸 목록 위에 둔다 — 패널이 낮아도 보이게.
        hashed_string pickedSet;
        const bool    bSetPicked = CharacterEditorPanelInternal::drawNameCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdPluginWidget", "EquipmentSet" ), "Equip set" ), hashed_string{},
                                                                                [&database]( vector<hashed_string>& outListName )
           {
            for ( const EquipmentSetDef& set : database.getSets().getSets() )
            {
                outListName.push_back( set._id );
            }
        },
                                                                                pickedSet, "charactereditor.equipSet.first" );
        EditorAutomationMarks::record( "charactereditor.equipSet" );
        if ( bSetPicked && pickedSet.empty() == false )
            (void)appearance.equipSet( database, pickedSet ); // 이미 입고 있으면 false 이고 그대로 둔다

        // 데이터가 있으면 슬롯 표의 칸마다 그 칸에 낄 수 있는 아이템만 고르게 한다.
        bool bFirstSlot = true;
        for ( const AppearanceSlotDef& def : database.getSlotCatalog().getSlots() )
        {
            hashed_string       picked;
            const EditorIDScope idScope( def._name.c_str() );
            if ( CharacterEditorPanelInternal::drawNameCombo( def._name.c_str(), appearance.findSlotItem( def._name ),
                                                              [&database, &def]( vector<hashed_string>& outListName )
            { AppearanceEditModel::collectSlotItems( database, def._name, outListName ); }, picked ) )
                (void)appearance.setSlotItem( def._name, picked );
            if ( bFirstSlot )
            {
                EditorAutomationMarks::record( "charactereditor.slot.first" );
                bFirstSlot = false;
            }
            // 비움(빈 아이템)과 달리 요청 자체를 빼서 기본 프리셋의 것이 다시 보이게 한다. 요청이 있는 칸에만 버튼을 둔다.
            if ( VectorUtil::findBy<&AppearanceSlotRequest::_slot>( selection._listSlot, def._name ) != nullptr &&
                 EditorWidgets::drawInlineButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
                (void)appearance.removeSlot( def._name );
        }
    }

    void CharacterEditorPanel::drawCustomizationRows( const AppearanceSelection& selection )
    {
        AppearanceEditModel& appearance = _document.getAppearanceModel();
        ImGui::TextUnformatted( SW_LOCKEY( "EdPlugin", "CustomizationValues" ) );
        for ( const CustomizationValue& value : selection._customization.getValues() )
        {
            float32             number = value._number._x;
            const EditorIDScope idScope( value._parameter.c_str() );
            EditorWidgets::drawPropertyRowLabel( value._parameter.c_str() ); // 이름표는 칸 앞에(칸에 주면 오른쪽에 붙는다)
            if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##value" ), &number, CharacterEditorPanelInternal::kDragSpeed ) )
                (void)appearance.setNumber( value._parameter, number ); // 같은 값이면 false 이고 그대로 둔다
        }
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "SlidersColoursAndChoicesOfTheSchemaAre" ) );
    }

    void CharacterEditorPanel::drawCustomizationSliders( const AppearanceSelection& selection )
    {
        // 스키마는 선택의 것, 없으면 기준 프리셋(없으면 미리보기 몸 프리셋)의 것이다(`findCustomizationSchema`).
        AppearanceEditModel&          appearance = _document.getAppearanceModel();
        const CustomizationSchemaDef* pSchema    = _document.findCustomizationSchema( selection );
        if ( pSchema == nullptr )
        {
            _bCustomizationActive = SW_FALSE;
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "NoCustomizationSchemaForThisSelectionLoadThe" ) );
            return;
        }
        CustomizationValueSet normalized;
        (void)pSchema->normalize( selection._customization, normalized, nullptr ); // 옛 판 값도 올려 보인다. 더 새 판이면 기본값
        bool          bAnyActive   = false;
        bool          bFirstSlider = true;
        hashed_string category{};
        bool          bFirst = true;
        for ( const CustomizationParamDef& param : pSchema->_listParameter )
        {
            if ( param.isActive( *pSchema, normalized ) == false )
                continue;
            if ( bFirst || param._category != category )
            {
                category = param._category;
                bFirst   = false;
                ImGui::SeparatorText( category.empty() ? "General" : category.c_str() );
            }
            const CustomizationValue* pValue = normalized.findValue( param._name );
            const EditorIDScope       idScope( param._name.c_str() );
            switch ( param._kind )
            {
                case CustomizationKind::Slider:
                {
                    float32 number = pValue != nullptr ? pValue->_number._x : param._default;
                    EditorWidgets::drawPropertyRowLabel( param._name.c_str() ); // 이름표는 칸 앞에(칸에 주면 오른쪽에 붙는다)
                    if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##value" ), &number, param._min, param._max ) )
                        appearance.setNumberSymmetric( pSchema->_listParameter, param, number );
                    bAnyActive = bAnyActive || ImGui::IsItemActive();
                    if ( bFirstSlider )
                        EditorAutomationMarks::record( "charactereditor.slider.first" ); // 첫 슬라이더 — 자동화가 누를 자리(마지막 것은 스키마가 길면 접힌 아래다)
                    bFirstSlider = false;
                    break;
                }
                case CustomizationKind::Color:
                {
                    const float4 current     = pValue != nullptr ? pValue->_number : param._defaultColor;
                    float32      arrColor[4] = { current._x, current._y, current._z, current._w };
                    EditorWidgets::drawPropertyRowLabel( param._name.c_str() );
                    if ( EditorWidgets::colorEdit4( SW_WIDGET_ID( "##value" ), arrColor ) )
                    {
                        const float4 edited{ arrColor[0], arrColor[1], arrColor[2], arrColor[3] };
                        appearance.setColorSymmetric( pSchema->_listParameter, param, edited );
                    }
                    bAnyActive = bAnyActive || ImGui::IsItemActive();
                    break;
                }
                case CustomizationKind::Choice:
                case CustomizationKind::Attachment:
                {
                    const hashed_string current = pValue != nullptr ? pValue->_option : param._defaultOption;
                    if ( const EditorMenuScope combo = EditorWidgets::beginCombo( param._name.c_str(), current.empty() ? "(none)" : current.c_str() ) )
                    {
                        for ( const CustomizationOptionDef& option : param._listOption )
                        {
                            if ( EditorWidgets::drawSelectable( { option._name.empty() ? "(none)" : option._name.c_str(), option._name == current } ) )
                                (void)appearance.setOption( param._name, option._name ); // 같은 값이면 false 이고 그대로 둔다
                        }
                    }
                    break;
                }
            }
        }
        _bCustomizationActive = bAnyActive;
    }

    void CharacterEditorPanel::drawExplanation()
    {
        const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdPlugin", "WhyDoesItLookLikeThisRules" ), EditorTreeNodeFlags::DefaultOpen } );
        if ( section.isOpen() == false )
            return;
        if ( _document.isDatabaseLoaded() == false )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "LoadAppearanceDataToSeeWhichRulesHid" ) );
            return;
        }
        // 기준 프리셋이 칸 · 몸 종류의 시드라서, 없으면 펼칠 것이 없고 해석기가 칸마다 경고를 낸다 — 고르게 하고 넘어간다.
        if ( _document.hasBasePresetInData() == false )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "PickABasePresetToSeeWhichRules" ) );
            return;
        }
        _document.refreshResolvedPreview(); // 선택 · 데이터가 바뀔 때만 다시 푼다
        const ResolvedAppearance&        resolved = _document.getResolvedPreview();
        const AppearanceSelectionReport& report   = _document.getResolvedReport();

        if ( report._bUnknownBasePreset == SW_TRUE )
            EditorThemeUtil::textWarning( "Base preset is not in the data" );
        for ( const hashed_string& dropped : report._listDroppedParameter )
        {
            EditorThemeUtil::textWarning( SW_LOCKEYFORMAT( "EdPluginFormat", "Dropped", TextArgumentList().addText( "dropped", dropped.c_str() ) ).c_str() );
        }
        for ( const hashed_string& clamped : report._listClampedParameter )
        {
            EditorThemeUtil::textWarning( SW_LOCKEYFORMAT( "EdPluginFormat", "Clamped", TextArgumentList().addText( "clamped", clamped.c_str() ) ).c_str() );
        }
        for ( const AppearanceSelectionReport::SlotFallback& fallback : report._listSlotFallback )
        {
            EditorThemeUtil::textWarning( SW_LOCKEYFORMAT( "EdPluginFormat", "Slot", TextArgumentList().addText( "slot", fallback._slot.c_str() ).addText( "requestedItem", fallback._requestedItem.c_str() ).addText( "fallbackItem", fallback._fallbackItem.c_str() ).addText( "reason", getEnumName( fallback._reason ) ) ).c_str() );
        }
        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##RuleTrace", EditorSize{ EditorWidth::inherit(), EditorHeight::lines( CharacterEditorPanelInternal::kExplanationListLines ) }, ImGuiChildFlags_Borders ) )
        {
            if ( resolved._listTrace.empty() )
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "NoRuleFired" ) );
            for ( const AppearanceTraceEntry& entry : resolved._listTrace )
            {
                ImGui::TextWrapped( "[%s] %s: %s", getEnumName( entry._step ), entry._source.c_str(), entry._message.c_str() );
            }
        }
    }

    void CharacterEditorPanel::drawFitCheck()
    {
        const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdPlugin", "FitCheckViewOnly" ) } );
        if ( section.isOpen() == false )
            return;
        if ( _document.hasFit() == false )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "NoFitResultYetThePreviewSceneSolves" ) );
            return;
        }
        const FitCheckSummary& fit = _document.getFit();
        for ( const FitPartSummary& part : fit._listPart )
        {
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdPluginFormat", "CutVertsMovedMax", TextArgumentList().addText( "name", part._name.c_str() ).addInteger( "cutTriangleCount", static_cast<int64>( part._cutTriangleCount ) ).addInteger( "triangleCount", static_cast<int64>( part._triangleCount ) ).addDecimal( "cutRatio", static_cast<float64>( part._cutRatio * 100.0f ), 0 ).addInteger( "movedVertexCount", static_cast<int64>( part._movedVertexCount ) ).addDecimal( "maxDelta", static_cast<float64>( part._maxDelta ), 3 ) ).c_str() );
        }
        if ( fit.hasPenetration() == false )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "NoPenetration" ) );
        for ( const FitPenetrationSummary& penetration : fit._listPenetration )
        {
            EditorThemeUtil::textWarning( SW_LOCKEYFORMAT( "EdPluginFormat", "PenetrationPointsDepth", TextArgumentList().addText( "partA", penetration._partA.c_str() ).addText( "partB", penetration._partB.c_str() ).addInteger( "vertexCount", static_cast<int64>( penetration._vertexCount ) ).addDecimal( "maxDepth", static_cast<float64>( penetration._maxDepth ), 3 ) ).c_str() );
        }
        for ( const string& message : fit._listMessage )
        {
            ImGui::TextWrapped( "%s", message.c_str() );
        }
    }

    void CharacterEditorPanel::drawPresetRow()
    {
        const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdPlugin", "PresetsUserData" ), EditorTreeNodeFlags::DefaultOpen } );
        if ( section.isOpen() == false )
            return;
        CharacterEditorPaths& paths = _document.editPaths();
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "LoadPresets" ) } ) )
            _document.loadPresets();
        EditorChrome::setNextItemWidthColumns( 24.0f );
        EditorWidgets::inputText( SW_WIDGET_ID( "##PresetName" ), paths._presetName );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _document.isDatabaseLoaded() == false );
            if ( EditorWidgets::drawInlineButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "SaveAsPreset" ) } ) )
                _document.savePreset();
            EditorAutomationMarks::record( "charactereditor.savePreset" );
        }
        if ( _document.getAppearanceModel().isUnsaved() )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "(unsaved)" );
        }
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _document.isDatabaseLoaded() == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "SaveThumbnail" ) } ) )
                saveThumbnail();
        }
        EditorAutomationMarks::record( "charactereditor.saveThumbnail" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "StoresThePreviewTabSPictureIn" ) );

        if ( const EditorChildScope childScope = EditorWidgets::beginChild( "##PresetList", EditorSize{ EditorWidth::inherit(), EditorHeight::lines( CharacterEditorPanelInternal::kPresetListLines ) }, ImGuiChildFlags_Borders ) )
        {
            for ( const UserAppearancePresetRecord& preset : _document.getPresetStore().getPresets() )
            {
                if ( EditorWidgets::drawSelectable( { preset._name.c_str() } ) )
                    _document.applyPreset( string_view( preset._name ) );
            }
        }
    }

    void CharacterEditorPanel::drawDataPresetRow()
    {
        const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdPlugin", "DataPresetSceneUse" ), EditorTreeNodeFlags::DefaultOpen } );
        if ( section.isOpen() == false )
            return;
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdPlugin", "ASceneSCharacterAppearanceComponentNamesThis" ) );
        EditorChrome::setNextItemWidthColumns( -CharacterEditorPanelInternal::kPathButtonsColumns );
        CharacterEditorPaths& paths = _document.editPaths();
        EditorWidgets::inputText( SW_WIDGET_ID( "##ExportFolder" ), paths._exportFolder );
        EditorAutomationMarks::record( "charactereditor.exportFolder" );
        EditorChrome::setNextItemWidthColumns( 24.0f );
        EditorWidgets::inputText( SW_WIDGET_ID( "##ExportID" ), paths._exportID );
        EditorAutomationMarks::record( "charactereditor.exportID" );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _document.isDatabaseLoaded() == false );
            if ( EditorWidgets::drawInlineButton( { EditorButtonShape::Text, SW_LOCKEY( "EdPlugin", "ExportDataPreset" ) } ) && _document.exportDataPreset() )
                ++_published._exportCount;
            EditorAutomationMarks::record( "charactereditor.exportPreset" );
        }
    }

} // namespace sw::editor

namespace sw::editor
{
    // 패널이 그릴 때 게시한 값이라 닫힌 패널도 읽는다(지난 그리기의 값).
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBodyLayerCount, "Editor.CharacterEditorBodyLayerCount", "Skin layers in the Character Editor appearance selection (published while the Body tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_bodyLayerCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBodyHiddenSlots, "Editor.CharacterEditorBodyHiddenSlots", "Slots the player hid in the Character Editor selection (published while the Body tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_bodyHiddenSlotCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBodyDataDirty, "Editor.CharacterEditorBodyDataDirty", "1 while the body data files (channel mapping, body profiles, sections) have unsaved edits",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_bodyDataDirty, Simulation );
    // shortcut: 아래 둘은 참조 0 예외(Scripts/lint/rules/feature_refs/FeatureRefs.json)에 올라 있어 feature-refs 정규식이 읽는 SW_AUTOMATION_WATCH 꼴로 둔다. 정규식이 패널 매크로를 읽게 되면 옮긴다.
    SW_AUTOMATION_WATCH( editorCharacterEditorBodyDataSerializeMicros, "Editor.CharacterEditorBodyDataSerializeMicros",
                         "Microseconds the last body data edit spent writing the file text again (largest of the three files, published while the Body tab draws)",
                         (&EditorPanelWatch::readField<CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_bodyDataSerializeMicros, false>), Simulation );
    SW_AUTOMATION_WATCH( editorCharacterEditorPenetrationMarks, "Editor.CharacterEditorPenetrationMarks", "Penetration points the Character Editor preview drew last frame (red crosses on the body)",
                         (&EditorPanelWatch::readField<CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_penetrationMarkCount, false>), Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBoneCount, "Editor.CharacterEditorBoneCount", "Bones of the skeleton the Character Editor has loaded",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_boneCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorStatusSet, "Editor.CharacterEditorStatusSet", "1 while the Character Editor status line holds a message (an edit error or progress)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_statusSet, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorSocketCount, "Editor.CharacterEditorSocketCount", "Sockets in the socket file the Character Editor has loaded",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_socketCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorEquippedSlotCount, "Editor.CharacterEditorEquippedSlotCount", "Slots that hold an item in the appearance selection",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_equippedSlotCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorExportCount, "Editor.CharacterEditorExportCount", "Data presets the Character Editor exported in this run",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_exportCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorPresetCount, "Editor.CharacterEditorPresetCount", "Presets in the Character Editor's preset store",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_presetCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorPreviewAssembleCount, "Editor.CharacterEditorPreviewAssembleCount",
                                         "Times the Character Editor preview body was assembled (published while the Preview tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_previewAssembleCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorPreviewPickVertices, "Editor.CharacterEditorPreviewPickVertices",
                                         "Mesh vertices of the Character Editor preview body and its part objects (published while the Preview tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_previewPickVertexCount, Render );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorBodyPickCount, "Editor.CharacterEditorBodyPickCount", "Surface picks (skin layer placement or section) the Character Editor hit on the posed body or a part in the preview viewport",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_bodyPickCount, Render );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorSocketGizmoPlaced, "Editor.CharacterEditorSocketGizmoPlaced", "1 while the Character Editor preview holds the gizmo on the selected socket",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_socketGizmoPlaced, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorSelectedSocketX, "Editor.CharacterEditorSelectedSocketX", "Local translation x (m) of the socket selected in the Character Editor",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_selectedSocketX, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorCharacterEditorPreviewClipPlaying, "Editor.CharacterEditorPreviewClipPlaying", "1 while the Character Editor preview body plays the selected clip (published while the Preview tab draws)",
                                         CharacterEditorPanel, &CharacterEditorPanel::getPublished, &CharacterEditorPanel::Published::_clipPlaying, Simulation );
    SW_AUTOMATION_WATCH( editorPreviewViewportOrbitDistance, "Editor.PreviewViewportOrbitDistance",
                         "Orbit distance of the Character Editor preview viewport camera (wheel zoom shrinks it)", &CharacterEditorPanelInternal::readPreviewOrbitDistance, Simulation );
} // namespace sw::editor
