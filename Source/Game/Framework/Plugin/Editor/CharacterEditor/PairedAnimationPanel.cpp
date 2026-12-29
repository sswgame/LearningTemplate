#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/PairedAnimationPanel.h"

#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorTimeline.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationDef.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct PairedAnimationPanelInternal
        {
            static constexpr float32          kTimeFieldColumns   = 16.0f; ///< 글자 칸 수
            static constexpr float32          kBlendFieldColumns  = 27.0f;
            static constexpr float32          kOffsetFieldColumns = 32.0f;
            static constexpr float32          kYawFieldColumns    = 13.0f;
            static constexpr float32          kNotifyTimeColumns  = 27.0f;
            static constexpr float32          kRoleComboColumns   = 19.0f;
            static constexpr float32          kNotifyNameColumns  = 21.0f;
            static constexpr Duration         kMinDuration        = Duration::fromMilliseconds( 10 ); ///< 길이 · 블렌드 · 워프 끝 칸의 범위
            static constexpr Duration         kMaxDuration        = Duration::fromSeconds( 60 );
            static constexpr Duration         kMaxBlend           = Duration::fromSeconds( 5 );
            static constexpr Duration         kMaxWarpEnd         = Duration::fromSeconds( 10 );
            static constexpr float32          kMaxOffsetMeters    = 10.0f; ///< 역할 오프셋 칸의 범위(±)
            static constexpr float32          kMaxYawDegrees      = 180.0f;
            static constexpr EditorTextExtent kInitialSize        = EditorTextExtent::ofText( 120.0f, 40.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            /// @brief 화면에 담을 반지름(미터)입니다 — 두 사람이 1 ~ 2 m 떨어져 선다.
            static constexpr float32 kFrameRadius       = 2.5f;
            static constexpr float32 kTrackLabelColumns = 14.0f; ///< 역할 트랙 이름 열 폭(글자 칸)
            static constexpr float32 kNotifyTimeDrag    = 0.01f; ///< 알림 시각 값 칸의 끌기 걸음(초)

            /** @brief 감시 값 `Editor.PairedAnimationRoleCount` — 연 파일의 역할 수입니다(창이 닫혔거나 파일을 읽지 못했으면 실패). */
            [[nodiscard]] static bool readRoleCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return EditorPanelWatch::readPanel<PairedAnimationPanel>( [&outValue]( const PairedAnimationPanel& panel )
                {
                    if ( panel.getModel().getContent()._listRole.empty() ) // 읽은 파일은 역할이 하나 이상이다(PairedAnimationDef 검사)
                        return false;
                    outValue = static_cast<float64>( panel.getModel().getContent()._listRole.size() );
                    return true;
                } );
            }
        };
    } // namespace

    SW_EDITOR_PANEL( PairedAnimationPanel, PairedAnimationPanel::kPanelID, EditorPanelCategory::Custom, Extension );
    SW_AUTOMATION_WATCH( editorPairedAnimationRoleCount, "Editor.PairedAnimationRoleCount", "Roles in the paired animation file the Paired Animation panel has open (fails while the panel is closed or has no file)",
                         &PairedAnimationPanelInternal::readRoleCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorPairedAnimationSceneFrames, "Editor.PairedAnimationSceneFrames", "Frames the Paired Animation panel asked the renderer to draw its preview scene",
                               PairedAnimationPanel, &EditorPreviewPanel::getPreviewSceneFrameCount, Render );

    PairedAnimationPanel::PairedAnimationPanel()
        : EditorPreviewPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnFocus, PairedAnimationPanelInternal::kInitialSize }
        , _model{ getDocumentCommandStack(), SW_DELEGATE_LAMBDA( PairedAnimationEditModel::InteractionDelegate, [this]()
    { return readEditInteraction(); } ) } // 기반이 먼저 섰다. 편집이 이 창의 문서 스택에 올라 Ctrl+Z · History 창이 닿는다
        , _gizmo{}
        , _previewController{}
        , _listFiredNotify{}
        , _status{}
        , _editError{}
        , _newNotifyName{ "Notify" }
        , _previousScrubTime{ 0.0f }
        , _timelineState{}
    {
    }

    /**
     * @brief 역할마다 한 행입니다. 구간은 역할이 공유 시간축에 머무는 [start, start + 클립 길이)(모르면 끝까지), 키는 그 역할의 공유 알림입니다.
     * @details 언리얼 Persona 노티파이 트랙과 같은 꼴이다. 키를 누르면 그 알림을 고르고, 끌어 놓으면 고른 알림의 시각이 한 단계로 옮겨 간다.
     */
    struct PairedAnimationPanel::RoleTracks final : IEditorTimelineTrackSource
    {
        PairedAnimationPanel& _panel;

        explicit RoleTracks( PairedAnimationPanel& panel )
            : _panel{ panel }
        {
        }

        int32 getRowCount() const override { return static_cast<int32>( _panel._model.getContent()._listRole.size() ); }
        void  drawRowLabel( int32 row, float32 /*width*/ ) override { ImGui::TextUnformatted( _panel._model.getContent()._listRole[static_cast<size_t>( row )]._name.c_str() ); }

        void collectRow( int32 row, vector<EditorTimelineKey>& outListKey, vector<EditorTimelineSection>& outListSection ) override
        {
            const PairedAnimationContentDef&                          content    = _panel._model.getContent();
            const PairedAnimationRoleDef&                             role       = content._listRole[static_cast<size_t>( row )];
            const float32                                             begin      = role._bAnchor ? 0.0f : role._startSeconds;
            const vector<PairedAnimationPreviewController::RoleSlot>& listSlot   = _panel._previewController.getMutableSlots();
            const Duration                                            clipLength = static_cast<size_t>( row ) < listSlot.size() ? listSlot[static_cast<size_t>( row )]._clipLength : Duration::zero();
            const float32                                             end        = clipLength > Duration::zero() ? begin + clipLength.toSecondsFloat32() : content._duration.toSecondsFloat32();
            outListSection.emplace_back( static_cast<float64>( begin ), static_cast<float64>( end ), ImGui::GetColorU32( ImGuiCol_Header ), role._clip.c_str(), false );
            for ( size_t notifyIndex = 0; notifyIndex < content._listNotify.size(); ++notifyIndex )
            {
                const PairedAnimationNotifyDef& notify = content._listNotify[notifyIndex];
                if ( notify._role == role._name )
                    outListKey.emplace_back( static_cast<float64>( notify._time ), static_cast<int32>( notifyIndex ) == _panel._model.getSelectedNotify() );
            }
        }

        void onRowPressed( int32 row, const IEditorTimelineTrackSource::Press& press ) override
        {
            // 키가 아닌 곳을 누르면 고름을 풀고, 공유 시각을 옮기는 것은 위젯 결과(패널)가 한다.
            _panel._model.selectNotify( press._keyIndex >= 0 ? findNotifyIndex( row, press._keyIndex ) : constant::invalid_index::kInt32 );
        }

        void onKeysMoved( float64 delta ) override
        {
            const vector<PairedAnimationNotifyDef>& listNotify = _panel._model.getContent()._listNotify;
            const int32                             selected   = _panel._model.getSelectedNotify();
            if ( selected < 0 )
                return;
            const uint32  notifyIndex = static_cast<uint32>( selected );
            const float32 time        = MathUtil::clamp( listNotify[notifyIndex]._time + static_cast<float32>( delta ), 0.0f, _panel._model.getContent()._duration.toSecondsFloat32() );
            _panel.reportEdit( _panel._model.setNotifyTime( notifyIndex, time ) );
        }

        void recordRowMark( int32 row ) const override
        {
            EditorAutomationTags::recordFormat( "pairedanim.track.%#", _panel._model.getContent()._listRole[static_cast<size_t>( row )]._name.c_str() );
        }

        /** @brief 행 @p row 의 @p keyIndex 번째 키(`collectRow` 순서)가 가리키는 알림 번호입니다. */
        int32 findNotifyIndex( int32 row, int32 keyIndex ) const
        {
            const PairedAnimationContentDef& content = _panel._model.getContent();
            const hashed_string&             role    = content._listRole[static_cast<size_t>( row )]._name;
            int32                            seen    = 0;
            for ( size_t notifyIndex = 0; notifyIndex < content._listNotify.size(); ++notifyIndex )
            {
                if ( ( content._listNotify[notifyIndex]._role == role ) == false )
                    continue;
                if ( seen == keyIndex )
                    return static_cast<int32>( notifyIndex );
                ++seen;
            }
            return constant::invalid_index::kInt32;
        }
    };

    EditInteraction PairedAnimationPanel::readEditInteraction() const
    {
        // 위젯 끌기와 오프셋 기즈모 끌기 가운데 하나라도 쥐고 있으면 편집이 한 구간이다
        const bool bHolding = EditorWidgets::getEditInteraction() == EditInteraction::Continuous || _gizmo.isDragging();
        return bHolding ? EditInteraction::Continuous : EditInteraction::Commit;
    }

    void PairedAnimationPanel::drawDocumentContent()
    {
        _model.flushEdit(); // 지난 그리기에 놓은 끌기는 여기서 되돌리기 한 단계로 오른다
        updateFocusedDocument();
        ensureDocumentLoaded();
        beginPreviewFrame();
        drawDocumentOpenBar( "pairedanim" );

        if ( getLoadedAssetPath().empty() )
        {
            drawEmptyState( SW_LOCKEY( "EdPlugin", "OpenAPairedanimXmlToScrubItsRoles" ) );
            return;
        }
        ImGui::TextDisabled( "%s%s", getLoadedAssetPath().c_str(), _model.isUnsaved() ? "  (modified)" : "" );
        drawHistoryRow();
        drawTimeline();
        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EdPlugin", "Roles" ), EditorTreeNodeFlags::DefaultOpen } ) )
            drawRoleRows();
        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeType::Header, SW_LOCKEY( "EdPlugin", "SharedNotifies" ), EditorTreeNodeFlags::DefaultOpen } ) )
            drawNotifyRows();

        {
            bool           bEdited = false;
            expected<void> edit{};
            _previewController.sync( getPreviewScene(), _model, _status, bEdited, edit );
            if ( bEdited )
                reportEdit( edit );
        }
        const float2 viewSize = computeViewportFillSize();
        drawPreviewViewport( viewSize, _gizmo.hasMouse() );
        _gizmo.draw( *this );
        EditorAutomationTags::record( "pairedanim.previewScene" );
        EditorWidgets::drawPanelStatus( _editError.empty() ? _status.c_str() : _editError.c_str() );
    }

    bool PairedAnimationPanel::saveDocument( AssetWriter& writer )
    {
        const optional<DiskPath> writePath = getDocumentDiskPath(); // 읽은 그 자리
        if ( writePath.has_value() == false )
        {
            _status = SW_LOCKEY( "EdPlugin", "StatusNoWritePath" );
            return false;
        }
        const expected<void> saved = _model.saveDocument( writer, *writePath );
        if ( saved.has_value() == false )
        {
            _status = StringUtil::toString( saved.error() );
            return false;
        }
        SW_LOG_INFO_ID( "PairedAnimationPanel.PairedAnimationSaved", "Paired animation saved to %#", writePath->c_str() );
        _status = SW_LOCKEY( "EdPlugin", "PairedAnimSaved" );
        return true;
    }

    bool PairedAnimationPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, PairedAnimationDef::kAssetType );
    }

    ReadResult PairedAnimationPanel::loadDocument( string_view path )
    {
        if ( path.empty() )
            return ReadResult::Missing;

        // 읽지 못하면 모델 · 미리보기 · 기록은 앞 문서 그대로다. 상태 줄만 까닭으로 바꾼다.
        const ReadResult result = _model.loadDocument( path );
        _status                 = _model.getStatus();
        if ( result == ReadResult::Invalid )
            return result;
        // 역할 수가 바뀌었을 수 있다 — 미리보기 오브젝트를 새로 놓는다(프리팹 경로는 같은 인덱스면 남긴다).
        _previewController.destroySpawned( getPreviewScene() );
        _previewController.getMutableSlots().resize( _model.getContent()._listRole.size() );
        _listFiredNotify.clear();
        _previousScrubTime = 0.0f;
        resetDocumentHistory();
        _editError.clear();
        return result;
    }

    void PairedAnimationPanel::populatePreviewScene( Scene& /*scene*/ )
    {
        // 역할 오브젝트는 프리팹을 고른 뒤 놓는다(`PairedAnimationPreviewController::sync`)
        _previewController.clearSpawned();
    }

    void PairedAnimationPanel::syncDocumentDirty()
    {
        if ( _model.isUnsaved() == false )
            clearDocumentDirty();
    }

    void PairedAnimationPanel::drawHistoryRow()
    {
        drawUndoRedoButtons( "pairedanim" );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Check" ) } ) )
            _status = _model.isValid() ? SW_LOCKEY( "EdPlugin", "PairedAnimRulesPassed" ) : SW_LOCKEY( "EdPlugin", "PairedAnimRulesBroken" );
        EditorAutomationTags::record( "pairedanim.check" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "ReadTheEditedContentWithTheRuntime" ) );
    }

    void PairedAnimationPanel::drawTimeline()
    {
        float32 duration = _model.getContent()._duration.toSecondsFloat32();
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "DurationS" ) );
        EditorChrome::setNextItemWidthColumns( PairedAnimationPanelInternal::kTimeFieldColumns );
        if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##Durations" ), &duration, EditorWidgets::kFineDragSpeed, PairedAnimationPanelInternal::kMinDuration.toSecondsFloat32(), PairedAnimationPanelInternal::kMaxDuration.toSecondsFloat32(), "%.3f" ) )
            reportEdit( _model.setDuration( duration ) );
        EditorAutomationTags::record( "pairedanim.duration" );

        // 공유 시간축의 문지르기는 뷰포트 위 공통 재생 막대가 맡는다(tryGetPreviewTimeline · seekPreviewTimeline).
        // 앞으로 지났으면 울린 알림을 보인다(뒤로 가면 지운다 — 세션은 되감지 않는다).
        const float32 now = _model.getScrubTime();
        if ( now > _previousScrubTime )
            _model.collectNotifiesBetween( _previousScrubTime, now, _listFiredNotify );
        else if ( now < _previousScrubTime )
            _listFiredNotify.clear();
        _previousScrubTime = now;
        for ( const uint32 notifyIndex : _listFiredNotify )
        {
            if ( notifyIndex < _model.getContent()._listNotify.size() )
            {
                const PairedAnimationNotifyDef& notify = _model.getContent()._listNotify[notifyIndex];
                ImGui::SameLine();
                const ScopedEditorStyle textColor{
                    { ImGuiCol_Text, SW_THEME_COLOR( "Signal", "Warning" ) }
                };
                ImGui::Text( "[%s -> %s]", notify._name.c_str(), notify._role.c_str() );
            }
        }
        ImGui::NewLine();

        // 역할 트랙: 눈금자와 역할마다 한 행. 누르면 공유 시각이 그리로 가고 키를 끌면 알림이 옮겨 간다. 보이는 범위는 길이 전체로 고정한다.
        EditorTimeline timeline;
        timeline._pID              = "##pairedanimTracks";
        timeline._viewEnd          = _model.getContent()._duration.toSeconds();
        timeline._rangeEnd         = _model.getContent()._duration.toSeconds();
        timeline._time             = static_cast<float64>( now );
        timeline._labelWidth       = EditorWidth::columns( PairedAnimationPanelInternal::kTrackLabelColumns );
        timeline._pValueFormat     = "%.2f";
        timeline._pTimeLabelFormat = "%.2f s";
        timeline._pMark            = "pairedanim.timeline";
        RoleTracks                  roleTracks{ *this };
        const EditorTimelineResult  rulerResult = timeline.drawRuler( _timelineState );
        const EditorTimelineResult  trackResult = timeline.drawTracks( _timelineState, roleTracks );
        const EditorTimelineResult& result      = rulerResult._bTimeChanged != SW_FALSE ? rulerResult : trackResult;
        if ( result._bTimeChanged != SW_FALSE )
            seekPreviewTimeline( static_cast<float32>( result._time ) );
    }

    void PairedAnimationPanel::drawRoleRows()
    {
        const vector<PairedAnimationRoleDef>& listRole = _model.getContent()._listRole;
        _previewController.getMutableSlots().resize( listRole.size() );
        for ( uint32 roleIndex = 0; roleIndex < static_cast<uint32>( listRole.size() ); ++roleIndex )
        {
            const PairedAnimationRoleDef&               role    = listRole[roleIndex];
            const PairedAnimationEditModel::RolePreview preview = _model.computeRolePreview( roleIndex, _previewController.getMutableSlots()[roleIndex]._clipLength );
            const utf8*                                 pStage  = preview._phase == PairedAnimationRolePhase::Waiting ? "waiting"
                                                                : preview._phase == PairedAnimationRolePhase::Playing ? "playing"
                                                                                                                      : "exited";
            const ScopedEditorID                        idScope( static_cast<int32>( roleIndex ) );
            ImGui::SeparatorText( role._name.c_str() );
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdPluginFormat", "ClipS", TextArgumentList().addText( "role", role._bAnchor ? "anchor" : ( role._bRequired ? "required" : "optional" ) ).addText( "clip", role._clip.c_str() ).addText( "stage", pStage ).addDecimal( "clipSeconds", static_cast<float64>( preview._clipTime ), 3 ).addText( "clipLength", _previewController.getMutableSlots()[roleIndex]._clipLength > Duration::zero() ? "known" : "unknown" ) ).c_str() );

            PairedAnimationPreviewController::RoleSlot& slot = _previewController.getMutableSlots()[roleIndex];
            EditorWidth::fill().applyToNextItem();
            StringBuilder<constant::buffer::kMax128> prefabMark;
            prefabMark.appendFormat( "pairedanim.role.%#.prefab", role._name.c_str() );
            (void)EditorWidgets::drawAssetPathField( "##Prefab", slot._body.editInputPath(), "Preview prefab (asset id, not saved)", ".prefab.xml",
                                                     prefabMark.c_str() );

            if ( role._bAnchor == false )
            {
                float32 start = role._startSeconds;
                EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "StartS" ) );
                EditorChrome::setNextItemWidthColumns( PairedAnimationPanelInternal::kTimeFieldColumns );
                if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##Starts" ), &start, EditorWidgets::kFineDragSpeed, 0.0f, _model.getContent()._duration.toSecondsFloat32(), "%.3f" ) )
                    reportEdit( _model.setRoleStart( roleIndex, start ) );
                ImGui::SameLine();
            }
            float32 arrBlend[2] = { role._enterBlend.toSecondsFloat32(), role._exitBlend.toSecondsFloat32() };
            EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "EnterExitBlendS" ) );
            EditorChrome::setNextItemWidthColumns( PairedAnimationPanelInternal::kBlendFieldColumns );
            if ( EditorWidgets::dragFloat2( SW_WIDGET_ID( "##Enterexitblends" ), arrBlend, EditorWidgets::kFineDragSpeed, 0.0f, PairedAnimationPanelInternal::kMaxBlend.toSecondsFloat32(), "%.3f" ) )
                reportEdit( _model.setRoleBlend( roleIndex, Duration::fromSeconds( arrBlend[0] ), Duration::fromSeconds( arrBlend[1] ) ) );

            const bool bAligned = role._bAnchor == false && role._align != PairedAnimationAlign::None;
            if ( bAligned )
            {
                float3  offset     = role._offset;
                float32 yawDegrees = role._yaw.degrees();
                EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "OffsetM" ) );
                EditorChrome::setNextItemWidthColumns( PairedAnimationPanelInternal::kOffsetFieldColumns );
                const bool bOffsetChanged = EditorWidgets::dragFloat3( SW_WIDGET_ID( "##Offsetm" ), offset.data(), EditorWidgets::kFineDragSpeed, -PairedAnimationPanelInternal::kMaxOffsetMeters, PairedAnimationPanelInternal::kMaxOffsetMeters, "%.3f" );
                ImGui::SameLine();
                EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "YawDeg" ) );
                EditorChrome::setNextItemWidthColumns( PairedAnimationPanelInternal::kYawFieldColumns );
                const bool bYawChanged = EditorWidgets::dragFloat( SW_WIDGET_ID( "##Yawdeg" ), &yawDegrees, 0.5f, -PairedAnimationPanelInternal::kMaxYawDegrees, PairedAnimationPanelInternal::kMaxYawDegrees, "%.1f" );
                if ( bOffsetChanged || bYawChanged )
                    reportEdit( _model.setRoleOffset( roleIndex, offset, Radians::fromDegrees( yawDegrees ) ) );
                EditorAutomationTags::recordFormat( "pairedanim.role.%#.offset", role._name.c_str() );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdPluginTip", "AnchorRelativeRootPositionAndYawAt" ) );
            }
            if ( role._bAnchor == false && role._align == PairedAnimationAlign::Warp )
            {
                float32 warpEnd = role._warpEndSeconds;
                EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdPluginField", "WarpEndS" ) );
                EditorChrome::setNextItemWidthColumns( PairedAnimationPanelInternal::kTimeFieldColumns );
                if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##Warpends" ), &warpEnd, EditorWidgets::kFineDragSpeed, 0.0f, PairedAnimationPanelInternal::kMaxWarpEnd.toSecondsFloat32(), "%.3f" ) )
                    reportEdit( _model.setRoleWarpEnd( roleIndex, warpEnd ) );
            }
        }
    }

    void PairedAnimationPanel::drawNotifyRows()
    {
        const PairedAnimationContentDef& content     = _model.getContent();
        uint32                           removeIndex = constant::invalid_index::kUint32;
        for ( uint32 notifyIndex = 0; notifyIndex < static_cast<uint32>( content._listNotify.size() ); ++notifyIndex )
        {
            const PairedAnimationNotifyDef& notify = content._listNotify[notifyIndex];
            const ScopedEditorID            idScope( static_cast<int32>( notifyIndex ) );
            ImGui::Text( "%s", notify._name.c_str() );
            ImGui::SameLine();
            float32 time = notify._time;
            EditorChrome::setNextItemWidthColumns( PairedAnimationPanelInternal::kNotifyTimeColumns );
            if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##Time" ), &time, PairedAnimationPanelInternal::kNotifyTimeDrag, 0.0f, content._duration.toSecondsFloat32(), "%.3f s" ) ) // 시간축 위치는 역할 트랙의 키가 맡고 여기는 값 칸이다
                reportEdit( _model.setNotifyTime( notifyIndex, time ) );
            EditorAutomationTags::recordFormat( "pairedanim.notify.%#.time", notify._name.c_str() );
            ImGui::SameLine();
            EditorChrome::setNextItemWidthColumns( PairedAnimationPanelInternal::kRoleComboColumns );
            if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##Role", notify._role.c_str() ) )
            {
                for ( const PairedAnimationRoleDef& role : content._listRole )
                {
                    if ( EditorWidgets::drawSelectable( { role._name.c_str(), role._name == notify._role } ) )
                        reportEdit( _model.setNotifyRole( notifyIndex, role._name ) );
                }
            }
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdPlugin", "Remove" ) } ) )
                removeIndex = notifyIndex;
        }
        if ( removeIndex != constant::invalid_index::kUint32 )
            reportEdit( _model.removeNotify( removeIndex ) );

        EditorChrome::setNextItemWidthColumns( PairedAnimationPanelInternal::kNotifyNameColumns );
        EditorWidgets::inputText( SW_WIDGET_ID( "##NewNotify" ), _newNotifyName );
        ImGui::SameLine();
        const bool bCanAdd = content._listRole.empty() == false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bCanAdd == false );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "AddNotifyAtT" ) } ) )
            {
                // 새 알림은 첫 역할로 받는다 — 역할은 콤보로 바꾼다.
                reportEdit( _model.addNotify( hashed_string( _newNotifyName.c_str() ), content._listRole[0]._name, _model.getScrubTime() ) );
            }
        }
        EditorAutomationTags::record( "pairedanim.addNotify" );
    }

    void PairedAnimationPanel::reportEdit( const expected<void>& result )
    {
        if ( result.has_value() == false )
        {
            _editError = StringUtil::toString( result.error() );
            return;
        }
        _editError.clear(); // 미저장은 문서 스택의 판 번호다. 편집이 그 스택에 올라 되돌리면 저장 지점으로 돌아온다
    }

    bool PairedAnimationPanel::tryGetPreviewFrameSphere( float3& outCenter, float32& outRadius ) const
    {
        outCenter = float3{ 0.0f, 1.0f, 0.5f };
        outRadius = PairedAnimationPanelInternal::kFrameRadius;
        return true;
    }

    bool PairedAnimationPanel::tryGetPreviewTimeline( float32& outTime, float32& outDuration ) const
    {
        if ( _model.getContent()._duration <= Duration::zero() )
            return false;
        outTime     = _model.getScrubTime();
        outDuration = _model.getContent()._duration.toSecondsFloat32();
        return true;
    }

    void PairedAnimationPanel::seekPreviewTimeline( float32 seconds )
    {
        _model.setScrubTime( seconds );
    }
} // namespace sw::editor
