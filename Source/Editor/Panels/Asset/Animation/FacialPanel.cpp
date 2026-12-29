/**
 * @file FacialPanel.cpp
 * @brief 얼굴 리그(`*.facial.xml`)의 표정 · 비즘 포즈를 고치고 미리보기 머리에서 바로 보는 창입니다(언리얼 Pose Asset 에디터 · 모프 타깃 미리보기, 유니티 블렌드셰이프 슬라이더에 해당합니다).
 * @details 포즈 표 · 타깃 가중 편집 · 미리보기 머리 · 비즘 트랙은 `FacialEditModel`(Model/, ImGui 없음)이 들고, 이 창은 그리기와 미리보기 씬 · 뷰포트만 쥔다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Panels/Asset/Animation/Model/FacialEditModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/PropertyGrid/EditorPropertyGrid.h"

#include "Engine/Animation/Facial/FacialRig.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/Object/GameObject/Subsystem/ScenePreviewPolicy.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class FacialPanel
     * @brief 연 얼굴 리그의 포즈(표정 · 비즘)를 표에서 골라 타깃 가중치를 고치고, 미리보기 씬의 머리(프리팹 루트의 `SkeletalMeshComponent`)에 그 포즈나 비즘 트랙의 한 시각을 겁니다.
     * @details 리그는 메시를 모르므로 머리(프리팹)를 사람이 고른다 — 리그의 타깃 이름이 그 메시의 모프 타깃에 있어야 움직인다(없는 타깃은 얼굴 컴포넌트가 오류로 알린다).
     *          머리에 `FacialAnimationComponent` 가 없으면 창이 붙이고, 있어도 그 리그 경로는 비우고 열린 문서의 편집 중인 원문으로 바꾼다(저장하기 전에도 고친 값이 보이고, 저장해도 디스크의 리그로 돌아가지 않는다).
     *          비즘 트랙(`*.visemes.xml`)은 음성 임포트의 산출물이라 고치지 않는다 — 음성 경로로 읽어, 재생 막대의 문지르기나 시각 칸으로 고른 시각의 입 모양을 본다.
     */
    class FacialPanel : public EditorPreviewPanel
    {
    private:
        /// @brief 화면에 담을 중심 높이(미터)입니다 — 사람 크기 몸의 머리 높이다.
        static constexpr float32 kFrameCenterHeight = 1.6f;
        /// @brief 화면에 담을 반지름(미터)입니다 — 머리 하나가 들어간다.
        static constexpr float32 kFrameRadius = 0.5f;
        /// @brief 포즈 표의 높이(96 DPI 기준 픽셀)입니다.
        static constexpr EditorPx kTableHeight{ 120.0f };
        /// @brief 포즈 편집 칸의 폭(글자 수)입니다. 창 폭이 이 두 배보다 좁으면 편집 칸이 뷰포트 아래로 내려간다.
        static constexpr float32 kEditorColumns = 48.0f;
        /// @brief 가중 슬라이더 · 시각 칸의 폭(글자 칸)입니다.
        static constexpr float32 kWeightColumns     = 24.0f;
        static constexpr float32 kValueFieldColumns = 16.0f;
        /// @brief 트랙 시각 칸의 끌기 걸음(초)입니다.
        static constexpr float32 kTimeDragStep = 0.01f;

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "facial";

        FacialPanel();

        const utf8* getPanelTitle() const override { return "Facial Rig"; }

        /** @brief 연 리그의 포즈 수(표정 + 비즘)입니다. 리그를 열지 못했으면 false 입니다(감시 값 `Editor.FacialPoseCount`). */
        [[nodiscard]] bool tryGetPoseCount( uint32& outCount ) const;
        /** @brief 미리보기 머리에서 지금 보이는 포즈의 첫 타깃의 모프 가중치입니다. 머리나 보이는 포즈가 없으면 false 입니다(감시 값 `Editor.FacialPreviewMorphWeight`). */
        [[nodiscard]] bool tryGetPreviewMorphWeight( float32& outWeight ) const { return _model.tryGetPreviewMorphWeight( getPreviewScene(), outWeight ); }
        /** @brief 읽은 비즘 트랙의 프레임 수입니다. 읽지 않았으면 0 입니다(감시 값 `Editor.FacialTrackFrameCount`). */
        uint32 getTrackFrameCount() const { return _model.getTrackFrameCount(); }
        /** @brief 트랙의 문지른 시각에 가장 큰 무음 아닌 비즘의 트랙 안 번호입니다(무음뿐이면 0). 트랙을 읽지 않았으면 false 입니다(감시 값 `Editor.FacialTrackViseme`). */
        [[nodiscard]] bool tryGetTrackViseme( uint32& outViseme ) const;

    protected:
        /** @brief 틱 + 플레이 — 얼굴 컴포넌트가 게임과 같은 길(`onBeginPlay` 뒤 유닛의 단계 일)로 돈다(래그돌 창과 같다). */
        ScenePreviewPolicy getPreviewPolicy() const override;
        void               drawDocumentContent() override;

        /** @brief 고친 리그 원문을 씁니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override { return _model.saveDocument( writer ); }
        /** @brief 읽기가 지지 않았고 편집 사본이 열렸을 때만 저장할 수 있습니다(`RagdollPreviewPanel` 과 같다). */
        bool               canSaveDocument() const override { return EditorPreviewPanel::canSaveDocument() && _model.isEditable(); }
        bool               canAcceptDocumentPath( string_view assetPath ) const override;
        string             captureDocumentText() const override { return _model.captureText(); }
        [[nodiscard]] bool applyDocumentText( string_view text ) override { return _model.applyText( text ); }

        /** @brief 미리보기 씬은 조명과 바닥뿐이다 — 머리는 "Spawn" 을 누르면 놓는다. */
        void populatePreviewScene( Scene& scene ) override;
        /** @brief 맞춤(F)과 창을 처음 열 때의 카메라가 담을 구입니다. */
        bool tryGetPreviewFrameSphere( float3& outCenter, float32& outRadius ) const override;
        /** @brief 문지르기 막대의 시각 · 길이 — 읽은 비즘 트랙입니다. */
        bool tryGetPreviewTimeline( float32& outTime, float32& outDuration ) const override;
        /** @brief 문지르기 막대가 고른 시각의 입 모양을 머리에 겁니다. */
        void seekPreviewTimeline( float32 seconds ) override { _model.setTrackTime( seconds ); }

    private:
        ReadResult loadDocument( string_view path ) override;
        /** @brief 포즈 표(표정 줄 다음에 비즘 줄)를 그립니다. 줄을 누르면 그 포즈를 고르고 미리보기에 건다. */
        void drawPoseTable();
        /** @brief 고른 포즈의 미리보기 가중 슬라이더와 타깃마다의 가중 슬라이더를 그립니다. */
        void drawTargetWeights();
        /** @brief 음성 경로 칸 · 트랙 읽기 · 말하기 단추와 트랙 시각 칸을 그립니다. */
        void drawVisemeTrack();
        /** @brief 포즈 편집 칸(고른 포즈의 프로퍼티 · 복사 · 빼기)을 그립니다. 고칠 수 없는 리그면 까닭을 보인다. */
        void drawPoseEditor();

    private:
        FacialEditModel    _model;
        EditorPropertyGrid _grid;
    };

    SW_EDITOR_PANEL( FacialPanel, FacialPanel::kPanelID, EditorPanelCategory::Tool, Facial );
    SW_AUTOMATION_PANEL_WATCH( editorFacialPoseCount, "Editor.FacialPoseCount", "Poses (expressions and visemes) of the facial rig open in the Facial Rig panel (fails while the panel is closed or the rig was not read)",
                               FacialPanel, &FacialPanel::tryGetPoseCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorFacialPreviewMorphWeight, "Editor.FacialPreviewMorphWeight",
                               "Morph weight on the Facial Rig panel's preview head of the first target of the pose it shows (fails while there is no head or no pose shown)", FacialPanel,
                               &FacialPanel::tryGetPreviewMorphWeight, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorFacialTrackFrameCount, "Editor.FacialTrackFrameCount", "Frames of the viseme track the Facial Rig panel read (0 before a track is read)", FacialPanel,
                               &FacialPanel::getTrackFrameCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorFacialTrackViseme, "Editor.FacialTrackViseme",
                               "Index in the viseme track of the strongest non-silent viseme at the time scrubbed in the Facial Rig panel - 0 is silence (fails before a track is read)", FacialPanel,
                               &FacialPanel::tryGetTrackViseme, Simulation );

    FacialPanel::FacialPanel()
        : EditorPreviewPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnFocus }
        , _model{}
        , _grid{}
    {
        _model.setDocumentEditRecorder( getDocumentEditRecorder() );
    }

    ScenePreviewPolicy FacialPanel::getPreviewPolicy() const
    {
        ScenePreviewPolicy policy = EditorPreviewPanel::getPreviewPolicy();
        policy._bPlay             = true; // 얼굴 컴포넌트의 onBeginPlay 가 돈다 — 표정 · 립싱크 무대(maps/motion/facial)와 같은 길이다
        return policy;
    }

    void FacialPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        beginPreviewFrame();
        drawDocumentOpenBar( "facial" );

        if ( getLoadedAssetPath().empty() )
        {
            drawEmptyState( SW_LOCTEXT( "EdFacial", "OpenHint", "Open a .facial.xml facial rig, pick a head prefab and press Spawn" ) );
            return;
        }

        ImGui::TextDisabled( "%s", getLoadedAssetPath().c_str() );
        ImGui::TextUnformatted( SW_LOCTEXT( "EdFacial", "HeadPrefab", "Head prefab (skeletal mesh with morph targets on its root)" ) );
        (void)EditorWidgets::drawTextField( "##facial.body", _model.editBodyPrefabPath(), EditorWidth::fill() );
        EditorAutomationTags::record( "facial.bodyField" );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Spawn" ) } ) )
            _model.commitBodyPrefabPath();
        EditorAutomationTags::record( "facial.spawn" );
        EditorWidgets::drawTooltip( SW_LOCTEXT( "EdFacial", "SpawnTip", "Place the head in the preview scene - the edited rig drives its morph targets" ) );

        if ( _model.isEditable() ) // 편집 사본이 없으면 걸 리그가 없다
            _model.syncPreview( getPreviewScene() );
        drawPoseTable();
        drawTargetWeights();
        drawVisemeTrack();

        // 왼쪽은 미리보기, 오른쪽은 고른 포즈의 편집 칸 — 좁은 창에서는 편집 칸이 뷰포트 아래로 내려간다.
        float2        viewSize    = computeViewportFillSize();
        const float32 editWidth   = EditorChrome::measureTextExtent( EditorTextExtent::ofText( kEditorColumns, 0.0f ) ).x;
        const bool    bSideBySide = viewSize._x > editWidth * 2.0f;
        if ( bSideBySide )
            viewSize._x -= editWidth + ImGui::GetStyle().ItemSpacing.x;
        else
            viewSize._y *= 0.5f;
        drawPreviewViewport( viewSize, false ); // 기즈모가 없다
        EditorAutomationTags::record( "facial.previewScene" );
        if ( bSideBySide )
            ImGui::SameLine();
        {
            const ScopedEditorChild childScope = EditorWidgets::beginChild( "##facialPoseEditor", EditorSize{ EditorWidth::inherit(), EditorHeight::measured( viewSize._y ) }, ImGuiChildFlags_Borders );
            drawPoseEditor();
        }
        EditorWidgets::drawPanelStatus( _model.getStatus().c_str() );
    }

    void FacialPanel::drawPoseTable()
    {
        const vector<FacialEditModel::PoseRow>& listPoseRow = _model.getPoseRows();
        if ( listPoseRow.empty() )
            return;
        const utf8* const pExpressionLabel = SW_LOCTEXT( "EdFacial", "TypeExpression", "Expression" );
        const utf8* const pVisemeLabel     = SW_LOCTEXT( "EdFacial", "TypeViseme", "Viseme" );
        // 줄 전체가 고르기다 — 몸의 칸 경계가 누름을 먹지 않게 칸 폭은 머리에서만 끈다(래그돌 바디 표와 같다).
        constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##facial.poses", { { "Pose" }, { "Type" }, { "Targets" } }, kTableFlags,
                                                                              EditorSize{ EditorWidth::inherit(), EditorHeight::measured( kTableHeight.toScreen() ) } ) )
        {
            for ( size_t rowIndex = 0; rowIndex < listPoseRow.size(); ++rowIndex )
            {
                const FacialEditModel::PoseRow& row = listPoseRow[rowIndex];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex( 0 );
                {
                    const ScopedEditorID idScope( static_cast<int>( rowIndex ) );
                    const bool           bSelected = _model.getSelectedPose() == static_cast<int32>( rowIndex );
                    if ( EditorWidgets::drawSelectable( { row._name.c_str(), bSelected, EditorSelectableFlags::SpanAllColumns } ) )
                        _model.togglePose( static_cast<int32>( rowIndex ) );
                    EditorAutomationTags::recordFormat( "facial.pose.%#", rowIndex );
                }
                ImGui::TableSetColumnIndex( 1 );
                ImGui::TextUnformatted( row._type == FacialPoseType::Expression ? pExpressionLabel : pVisemeLabel );
                ImGui::TableSetColumnIndex( 2 );
                ImGui::Text( "%u", row._targetCount );
            }
        }
        EditorAutomationTags::record( "facial.poseTable" );
    }

    void FacialPanel::drawTargetWeights()
    {
        if ( _model.getSelectedPose() == ListSelection::kNone )
            return;
        EditorWidgets::drawInlineLabel( SW_LOCTEXT( "EdFacial", "PreviewWeight", "Preview weight" ),
                                        SW_LOCTEXT( "EdFacial", "PreviewWeightTip", "Weight the picked pose is shown at on the preview head - not saved" ) );
        EditorChrome::setNextItemWidthColumns( kWeightColumns );
        (void)EditorWidgets::sliderFloat( SW_WIDGET_ID( "##FacialPreviewWeight" ), &_model.editPreviewWeight(), 0.0f, 1.0f, "%.2f" ); // 모델이 프레임마다 견줘 건다
        EditorAutomationTags::record( "facial.previewWeight" );

        // 타깃 줄은 편집마다 모델이 다시 채운다(수는 그대로) — 줄을 참조로 쥐지 않고 번호로 읽는다.
        const vector<FacialEditModel::TargetRow>& listTargetRow = _model.getTargetRows();
        for ( size_t targetIndex = 0; targetIndex < listTargetRow.size(); ++targetIndex )
        {
            const ScopedEditorID idScope( static_cast<int>( targetIndex ) );
            float32              weight = listTargetRow[targetIndex]._weight;
            EditorWidgets::drawInlineLabel( listTargetRow[targetIndex]._target.c_str() );
            EditorChrome::setNextItemWidthColumns( kWeightColumns );
            if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##FacialTargetWeight" ), &weight, 0.0f, 1.0f, "%.2f" ) )
                _model.setTargetWeight( static_cast<uint32>( targetIndex ), weight );
            EditorAutomationTags::recordFormat( "facial.target.%#.weight", targetIndex );
        }
    }

    void FacialPanel::drawVisemeTrack()
    {
        ImGui::Separator();
        ImGui::TextUnformatted( SW_LOCTEXT( "EdFacial", "Voice", "Voice (its imported viseme track drives the visemes)" ) );
        (void)EditorWidgets::drawTextField( "##facial.voice", _model.editVoicePath(), EditorWidth::fill() );
        EditorAutomationTags::record( "facial.voiceField" );
        if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCTEXT( "EdFacial", "LoadTrack", "Load Track" ),
                                                                            SW_LOCTEXT( "EdFacial", "LoadTrackTip", "Read the viseme track of this voice - scrub it with the playback bar or the time field" ) ) ) )
            _model.loadVoiceTrack();
        EditorAutomationTags::record( "facial.loadTrack" );
        {
            const bool               bCannotSpeak  = _model.hasBody( getPreviewScene() ) == false || _model.editVoicePath().empty(); // 머리나 음성이 없으면 말할 것이 없다
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bCannotSpeak );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCTEXT( "EdFacial", "Speak", "Speak" ),
                                                                                      SW_LOCTEXT( "EdFacial", "SpeakTip", "Let the head speak this voice the way the game does" ) ) ) )
                _model.speakVoice( getPreviewScene() );
        }
        EditorAutomationTags::record( "facial.speak" );

        if ( _model.getTrackFrameCount() == 0 )
            return;
        float32 time = _model.getTrackTime();
        EditorWidgets::drawInlineLabel( SW_LOCTEXT( "EdFacial", "TrackTime", "Track time (s)" ) );
        EditorChrome::setNextItemWidthColumns( kValueFieldColumns );
        if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##FacialTrackTime" ), &time, kTimeDragStep, 0.0f, _model.getTrackDuration().toSecondsFloat32(), "%.3f" ) )
            _model.setTrackTime( time );
        EditorAutomationTags::record( "facial.trackTime" );
        ImGui::SameLine();
        ImGui::TextUnformatted( SW_LOCFORMAT( "EdFacial", "TrackViseme", "Strongest viseme: {viseme}", TextArgumentList().addText( "viseme", _model.getTrackVisemeName() ) ).c_str() );
    }

    void FacialPanel::drawPoseEditor()
    {
        EditorPropertyGrid::ItemEditorDesc desc{};
        desc._bEditable         = _model.isEditable();
        desc._pBaseID           = _model.getBaseID().c_str();
        desc._pNotEditableText  = SW_LOCTEXT( "EdFacial", "NotEditable", "This facial rig cannot be edited - its file could not be opened as an edit copy" );
        desc._pSelectText       = SW_LOCTEXT( "EdFacial", "SelectPose", "Pick a pose in the table to edit its name and morph targets" );
        desc._pDuplicateTip     = SW_LOCTEXT( "EdFacial", "DuplicatePoseTip", "Copy the picked pose right after it - rename the copy to make a new pose" );
        desc._pDuplicateID      = "DuplicatePose";
        desc._pRemoveID         = "RemovePose";
        desc._pDuplicateMark    = "facial.duplicatePose";
        desc._pRemoveMark       = "facial.removePose";
        desc._pSearchMark       = "facial.search";
        desc._bCanRemove        = _model.canRemoveSelectedPose();
        desc._target._pInstance = _model.editSelectedPose();
        desc._target._pType     = FacialEditModel::getPoseType();
        desc._target._onEdited  = SW_DELEGATE_METHOD( Delegate<void( const PropertyInfo& )>, &FacialEditModel::commitPoseProperty, &_model );
        desc._hiddenProperty    = _model.findHiddenProperty();
        switch ( _grid.drawItemEditor( desc ) )
        {
            case EditorItemEdit::Duplicate:
                _model.duplicateSelectedPose();
                break;
            case EditorItemEdit::Remove:
                _model.removeSelectedPose();
                break;
            case EditorItemEdit::None:
                break;
        }
    }

    bool FacialPanel::tryGetPoseCount( uint32& outCount ) const
    {
        if ( getLoadedAssetPath().empty() || isDocumentLoadFailed() )
            return false;
        outCount = static_cast<uint32>( _model.getPoseRows().size() );
        return true;
    }

    bool FacialPanel::tryGetTrackViseme( uint32& outViseme ) const
    {
        if ( _model.getTrackFrameCount() == 0 )
            return false;
        outViseme = _model.getTrackViseme();
        return true;
    }

    bool FacialPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, FacialRig::kAssetType );
    }

    ReadResult FacialPanel::loadDocument( string_view path )
    {
        return loadModelDocument( _model, path );
    }

    void FacialPanel::populatePreviewScene( Scene& /*scene*/ )
    {
        _model.resetForNewScene();
    }

    bool FacialPanel::tryGetPreviewFrameSphere( float3& outCenter, float32& outRadius ) const
    {
        outCenter = float3{ 0.0f, kFrameCenterHeight, 0.0f };
        outRadius = kFrameRadius;
        return true;
    }

    bool FacialPanel::tryGetPreviewTimeline( float32& outTime, float32& outDuration ) const
    {
        if ( _model.getTrackFrameCount() == 0 )
            return false;
        outTime     = _model.getTrackTime();
        outDuration = _model.getTrackDuration().toSecondsFloat32();
        return true;
    }
} // namespace sw::editor
