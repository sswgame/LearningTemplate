#include "pch.h"

#include "Editor/Panels/Asset/Animation/SequencerPanel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Localization/EditorDataLocalization.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridLayout.h"

#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequencePlayer.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw::editor
{
    SW_EDITOR_PANEL( SequencerPanel, SequencerPanel::kPanelID, EditorPanelCategory::Tool, Sequencer );

    namespace
    {
        /** @brief 항목의 글 칸 하나를 그리는 법입니다(종류 표가 허용한 칸만 그린다 — 칸을 더하면 이 표에 한 줄). 글은 `SequenceItemField` 의 DisplayName · Tooltip 이다. */
        struct SequenceItemFieldView
        {
            SequenceItemField _field;
            const utf8*       _pStableID;
            const utf8*       _pDropExtension; ///< 끌어 놓기로 받을 확장자(없으면 nullptr)
            const utf8*       _pMark;
        };

        constexpr SequenceItemFieldView kArrItemFieldView[] = {
            {SequenceItemField::Prefab, "Prefab", ".prefab.xml", "sequencer.item.prefab"},
            {SequenceItemField::Preset, "Preset",       nullptr, "sequencer.item.preset"},
            {  SequenceItemField::Clip,   "Clip",       nullptr,   "sequencer.item.clip"},
            { SequenceItemField::Sound,  "Sound",       nullptr,  "sequencer.item.sound"},
            {  SequenceItemField::Text,   "Text",       nullptr,   "sequencer.item.text"},
        };

        struct SequencerPanelInternal
        {
            static constexpr float32 kValueDragSpeed = 0.05f;

            /** @brief 트랙 이름 필드의 폭(글자 칸 수)입니다. 나머지 폭이 키 띠다. */
            static constexpr float32 kTrackLabelColumns = 26.0f;
            /** @brief 커브 편집기 구역의 높이(글자 줄 수)입니다. */
            static constexpr float32 kCurveAreaLines = 12.0f;
            /** @brief 컷 차선의 높이(글자 줄 수)입니다. */
            static constexpr float32 kCutLaneLines = 1.5f;
            /** @brief 섞임 칸을 끌 때 픽셀당 프레임입니다(기본 1 은 짧은 구간에서 너무 빠르다). */
            static constexpr float32 kEaseDragSpeed = 0.25f;

            /**
             * @brief 항목의 글 칸 하나입니다. 칸을 떠나며 고쳤거나 애셋을 끌어 놓았으면 true 입니다.
             * @param pExpectedExt 끌어 놓기로 받을 애셋의 확장자입니다. nullptr 이면 끌어 놓기를 받지 않습니다(이름 · 프리셋 id).
             * @param pMark 자체 시험 표시입니다.
             */
            [[nodiscard]] static bool drawItemField( const utf8* pLabel, string& text, const utf8* pTooltip, const utf8* pExpectedExt, const utf8* pMark )
            {
                ScopedEditorChrome resetGroup = EditorWidgets::beginResetToDefaultGroup();
                (void)EditorWidgets::drawTextField( pLabel, text ); // 적용은 칸을 떠날 때다 — 치는 동안 비는 값은 사본에만 있다
                bool       bEdited  = ImGui::IsItemDeactivatedAfterEdit();
                bool       bHovered = false;
                const bool bReset   = resetGroup.finishResetToDefaultGroup( text.empty() == false, bHovered ); // R10 — 휠클릭은 빈 글로(필수 칸이면 커밋이 거절해 값이 돌아온다)
                if ( bReset )
                {
                    text.clear();
                    bEdited = true;
                }
                EditorInputGUI::DropResult drop{};
                if ( pExpectedExt != nullptr && EditorInputGUI::acceptDrop( EditorInputGUI::DropTargetDesc{ EditorPayloadTypeSet{ EditorPayloadType::Asset }, EditorDropPhase::Delivered, pExpectedExt }, drop ) )
                {
                    text    = drop._name;
                    bEdited = true;
                }
                EditorAutomationTags::record( pMark );
                if ( pTooltip != nullptr && pTooltip[0] != 0 ) // 툴팁이 없는 칸은 빈 글이다(`EditorDataLocalization::findEnumTooltip`)
                    EditorWidgets::drawTooltip( pTooltip );
                return bEdited;
            }

            /** @brief 섞임 길이 칸입니다(0..@p maxFrames). 끌기를 놓거나 친 값을 확정할 때 true 입니다(끌기 한 번이 되돌리기 한 단계). */
            [[nodiscard]] static bool drawEaseField( EditorWidgets::WidgetID id, const utf8* pLabel, int32& frames, int32 maxFrames, const utf8* pTooltip, const utf8* pMark )
            {
                EditorWidgets::drawInlineLabel( pLabel, pTooltip );
                (void)EditorWidgets::dragInt( id, &frames, kEaseDragSpeed, 0, maxFrames );
                const bool bEdited = ImGui::IsItemDeactivatedAfterEdit();
                // 최소 = 최대 = 0 은 ImGui 가 "범위 없음" 으로 읽고, 친 값은 범위를 넘을 수 있다.
                frames = MathUtil::clamp( frames, 0, MathUtil::max( maxFrames, 0 ) );
                EditorAutomationTags::record( pMark );
                EditorWidgets::drawTooltip( pTooltip );
                return bEdited;
            }
        };
    } // namespace

    struct SequencerPanel::CameraCutTracks final : IEditorTimelineTrackSource
    {
        SequencerPanel& _panel;

        explicit CameraCutTracks( SequencerPanel& panel )
            : _panel{ panel }
        {
        }

        int32   getRowCount() const override { return 1; }
        float32 getRowHeightLines( int32 /*row*/ ) const override { return SequencerPanelInternal::kCutLaneLines; }
        void    drawRowLabel( int32 /*row*/, float32 /*width*/ ) override { ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorSequencer", "CameraCutsSection" ) ); }

        void collectRow( int32 /*row*/, vector<EditorTimelineKey>& /*outListKey*/, vector<EditorTimelineSection>& outListSection ) override
        {
            const SequenceEditModel& document = _panel._document;
            for ( const int32 cutIndex : _panel._listCutItem )
            {
                // 컷 이름이 아니라 카메라(바인딩) 이름을 적는다 — 촬영자가 보는 것은 어느 카메라인지다.
                const SequenceTrackItem& cut = document._asset._listItem[static_cast<size_t>( cutIndex )];
                outListSection.emplace_back( static_cast<float64>( cut._start ), static_cast<float64>( cut._end + 1 ), cut._color, _panel.findBindingName( cut._binding ),
                                             cutIndex == document.getSelectedItem() );
            }
        }

        void onRowPressed( int32 /*row*/, const IEditorTimelineTrackSource::Press& press ) override
        {
            // 누른 프레임을 덮는 컷을 고른다(언리얼 컷 트랙의 섹션 고르기). 그 프레임으로 가는 것은 위젯이 한다.
            if ( press._sectionIndex >= 0 )
                _panel._document.selectItem( _panel._listCutItem[static_cast<size_t>( press._sectionIndex )] );
        }

        void        recordRowMark( int32 /*row*/ ) const override { EditorAutomationTags::record( "sequencer.cutLane" ); }
        const utf8* findRowTooltip( int32 /*row*/ ) const override { return SW_LOCKEY( "EditorSequencer", "CutLaneTip" ); }
        const utf8* findRowEmptyHint( int32 /*row*/ ) const override { return SW_LOCKEY( "EditorSequencer", "NoCutsHint" ); }
    };

    struct SequencerPanel::KeyTracks final : IEditorTimelineTrackSource
    {
        SequencerPanel& _panel;

        explicit KeyTracks( SequencerPanel& panel )
            : _panel{ panel }
        {
        }

        int32 getRowCount() const override { return static_cast<int32>( _panel._document._asset._listTrack.size() ); }

        void drawRowLabel( int32 row, float32 width ) override
        {
            SequenceEditModel&      document = _panel._document;
            const SequenceKeyTrack& track    = document._asset._listTrack[static_cast<size_t>( row )];
            const float32           startX   = ImGui::GetCursorScreenPos().x;
            // 오류 배지: 트랙마다 빨간 표식 하나와 이유 · 고칠 일(색만으로 알리지 않는다 — 풀이가 글로 있다). 배지가 없는 줄도 같은 폭을 비워 이름 열을 맞춘다.
            const SequenceTrackIssue issue = document.findTrackIssue( row );
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", issue != SequenceTrackIssue::None ? "!" : " " );
            if ( issue != SequenceTrackIssue::None )
            {
                EditorWidgets::drawTooltip( LocalizedText::findEnum( issue ) );
                EditorAutomationTags::recordFormat( "sequencer.trackIssue.%#", row );
            }
            ImGui::SameLine();
            fixed_string<constant::buffer::kMax256> label;
            formatstring( label, "%# (%#)", track._name.empty() ? "Track" : track._name.c_str(), _panel.findBindingName( track._binding ) );
            const float32 labelWidth = MathUtil::max( width - ( ImGui::GetCursorScreenPos().x - startX ), 1.0f );
            if ( EditorWidgets::drawSelectable( { label.c_str(), row == document.getSelectedTrack(), EditorSelectableFlags::None, EditorWidth::measured( labelWidth ) } ) )
                document.selectTrack( row );
            EditorAutomationTags::recordFormat( "sequencer.track.%#", row );
        }

        void collectRow( int32 row, vector<EditorTimelineKey>& outListKey, vector<EditorTimelineSection>& /*outListSection*/ ) override
        {
            const SequenceEditModel& document = _panel._document;
            document._asset._listTrack[static_cast<size_t>( row )].collectKeyFrames( _panel._listKeyFrame );
            for ( const float32 keyFrame : _panel._listKeyFrame )
            {
                outListKey.emplace_back( static_cast<float64>( keyFrame ), document.isKeySelected( row, keyFrame ) );
            }
        }

        void onRowPressed( int32 row, const IEditorTimelineTrackSource::Press& press ) override
        {
            // 누른 자리에 키가 있으면 수정 키의 모드로 고르고 위젯이 끌기를 시작한다. 없으면 그 트랙을 고르고 위젯이 그 프레임으로 간다.
            SequenceEditModel& document = _panel._document;
            document.selectTrack( row );
            if ( press._keyIndex >= 0 )
                document.selectKey( row, static_cast<float32>( press._keyTime ), press._selectionMode );
            else if ( press._selectionMode == SelectionMode::Replace )
                document.clearKeySelection();
        }

        void onKeysMoved( float64 delta ) override
        {
            // 타임라인 밖으로 나가는 끌기는 모델이 옮기지 않는다.
            if ( _panel._document.moveSelectedKeys( MathUtil::roundToInt<int32>( delta ) ) )
                _panel.previewCurrentFrame();
        }

        void        recordRowMark( int32 row ) const override { EditorAutomationTags::recordFormat( "sequencer.keyStrip.%#", row ); }
        const utf8* findRowTooltip( int32 /*row*/ ) const override { return SW_LOCKEY( "EditorSequencer", "KeyStripTip" ); }
    };

    struct SequencerPanel::ItemTracks final : IEditorTimelineTrackSource
    {
        SequencerPanel& _panel;

        explicit ItemTracks( SequencerPanel& panel )
            : _panel{ panel }
        {
        }

        int32 getRowCount() const override { return static_cast<int32>( _panel._document._asset._listItem.size() ); }

        void drawRowLabel( int32 row, float32 width ) override
        {
            SequenceEditModel&                      document = _panel._document;
            const SequenceTrackItem&                item     = document._asset._listItem[static_cast<size_t>( row )];
            fixed_string<constant::buffer::kMax256> label;
            formatstring( label, "%# (%#)", item._name.empty() ? "Item" : item._name.c_str(), EnumNameCache::getEnumName( item._type ) );
            if ( EditorWidgets::drawSelectable( { label.c_str(), row == document.getSelectedItem(), EditorSelectableFlags::None, EditorWidth::measured( width ) } ) )
                document.selectItem( row );
        }

        void collectRow( int32 row, vector<EditorTimelineKey>& /*outListKey*/, vector<EditorTimelineSection>& outListSection ) override
        {
            const SequenceEditModel& document = _panel._document;
            const SequenceTrackItem& item     = document._asset._listItem[static_cast<size_t>( row )];
            // 끝 프레임까지 칠한다(컷 차선과 같다)
            outListSection.emplace_back( static_cast<float64>( item._start ), static_cast<float64>( item._end + 1 ), item._color, nullptr, row == document.getSelectedItem() );
        }

        void onRowPressed( int32 row, const IEditorTimelineTrackSource::Press& /*press*/ ) override { _panel._document.selectItem( row ); }

        bool allowsSectionDrag( int32 /*row*/ ) const override { return true; }

        void onSectionMoved( int32 row, int32 /*sectionIndex*/, EditorTimelineDragTarget target, float64 delta ) override
        {
            // 문서를 바로 고친다. 되돌리기 한 단계는 그린 뒤 배치를 견주어 남긴다(`drawItemTracks`). 시퀀스 범위 밖으로는 옮기지 않는다.
            const SequenceAsset& asset = _panel._document._asset;
            SequenceTrackItem&   item  = _panel._document._asset._listItem[static_cast<size_t>( row )];
            const int32          shift = static_cast<int32>( MathUtil::round( delta ) );
            if ( target == EditorTimelineDragTarget::SectionBegin )
            {
                item.setSpan( MathUtil::clamp( item._start + shift, asset._frameMin, item._end ), item._end );
            }
            else if ( target == EditorTimelineDragTarget::SectionEnd )
            {
                item.setSpan( item._start, MathUtil::clamp( item._end + shift, item._start, asset._frameMax ) );
            }
            else
            {
                const int32 clamped = MathUtil::clamp( shift, asset._frameMin - item._start, asset._frameMax - item._end );
                item.setSpan( item._start + clamped, item._end + clamped );
            }
        }

        void recordRowMark( int32 row ) const override { EditorAutomationTags::recordFormat( "sequencer.itemStrip.%#", row ); }
    };

    SequencerPanel::SequencerPanel()
        : EditorDocumentPanel{ SequencerViewModel::getDocumentType(), EditorDocumentLoadPolicy::OnFocus }
        , _document{}
        , _previewPlayer{ make_unique<sw::SequencePlayer>() }
        , _listTimingBefore{}
        , _listKeyFrame{}
        , _listCutItem{}
        , _viewModel{}
        , _sceneState{}
        , _curveState{}
        , _timeline{}
        , _currentFrame{ 0 }
        , _bRulerVisible{ SW_FALSE }
    {
        _document.setDocumentEditRecorder( getDocumentEditRecorder() ); // 문서 편집 알림은 모델이 낸다(감사 E-16)
        // 빈 문서의 이벤트는 바인딩 · 필수 칸이 없어 늘 들어간다. 초안으로 빠지면 목록이 비어 있으니 번호를 가정하지 않는다.
        const optional<int32> intro = _document.addItem( SequenceItemType::Event, "Event" );
        SW_ASSERT( intro.has_value() );
        if ( intro.has_value() )
            _document._asset._listItem[static_cast<size_t>( *intro )]._name = "Intro";
    }

    SequencerPanel::~SequencerPanel() = default;

    void SequencerPanel::drawDocumentContent()
    {
        updateFocusedDocument();
        ensureDocumentLoaded();
        drawDocumentOpenBar( "sequencer" );

        if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
        {
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Load" ) } ) )
                reloadDocument();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "LoadTip" ) );
            (void)drawDocumentFileButton( EditorDocumentFileAction::Save, "sequencer", SW_LOCKEY( "EditorSequencer", "SaveTip" ) );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Play" ), SW_LOCKEY( "EditorSequencer", "PlayTip" ) ) ) )
                playPreview( PlayDirection::Forward );
            EditorAutomationTags::record( "sequencer.play" );
            // 거꾸로 재생 — 언리얼 Sequencer 의 Play Reverse 단추 자리(재생 단추 곁).
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdVerb", "PlayReverse" ), SW_LOCKEY( "EditorSequencer", "PlayReverseTip" ) ) ) )
                playPreview( PlayDirection::Reverse );
            EditorAutomationTags::record( "sequencer.playReverse" );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "Pause" ), SW_LOCKEY( "EditorSequencer", "PauseTip" ) ) ) )
                _previewPlayer->pause();
            EditorAutomationTags::record( "sequencer.pause" );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Stop" ) } ) )
            {
                _previewPlayer->stop();
                _currentFrame = _document._asset._frameMin;
                previewCurrentFrame();
                releasePreview();
            }
            EditorAutomationTags::record( "sequencer.stop" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "StopTip" ) );
            ImGui::SameLine();
            if ( getLoadedAssetPath().empty() )
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "NoSeqFileFocused" ) );
            else
                ImGui::TextDisabled( "%s", getLoadedAssetPath().c_str() );
        }

        updatePreview( ImGui::GetIO().DeltaTime );

        // 끄는 동안에도 적용한다 — 눈금자를 문지르면 뷰포트가 따라온다(언리얼 Sequencer · 유니티 Timeline 의 스크럽).
        EditorTimeline ruler    = makeTimeline( "##sequencerRuler" );
        ruler._pTimeLabelFormat = "Frame %.0f";
        ruler._pMark            = "sequencer.scrub";
        ruler._pTooltip         = SW_LOCKEY( "EditorSequencer", "ScrubTip" );
        applyTimelineResult( ruler.drawRuler( _timeline ) );
        _bRulerVisible = ImGui::IsItemVisible() ? SW_TRUE : SW_FALSE;
        drawViewControls();

        // 전송 줄 · 눈금자 · 보기 조절은 위에 고정하고 그 아래만 스크롤한다(언리얼 Sequencer · 유니티 Timeline 의 머리 영역).
        // 아래 항목을 눌러 스크롤이 움직여도 눈금자는 화면에 남는다.
        const ScopedEditorChild body = EditorWidgets::beginChild( "##sequencerBody", EditorSize::inherit() );
        if ( body.isVisible() == false )
            return;

        // 바인딩이 맨 위다 — 트랙 · 컷 · 항목이 모두 바인딩을 대상으로 고른다(언리얼 Sequencer 의 바인딩 줄 아래 트랙).
        drawBindings();
        drawCameraCutTrack();
        drawShotTools();
        // 키 트랙이 항목 위다 — 자주 고치는 쪽(키 · 커브)이 패널이 낮아도 보인다.
        drawKeyTracks();

        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "ClipsEventsAndCameraCuts" ) );
        // 고른 구간 항목을 지금 프레임에 붙인다(언리얼 Sequencer 의 섹션 복사 · 붙여넣기). 클립보드는 문서 안에 있어 다른 시퀀스로는 옮기지 않는다.
        const utf8* const pCopyItem = SW_LOCKEY( "EditorSequencer", "CopyItem" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.getSelectedItem() < 0 );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, pCopyItem } ) )
                (void)_document.copySelectedItem(); // 클립보드만 바뀐다 — 문서 편집이 아니다
        }
        EditorAutomationTags::record( "sequencer.copyItem" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "CopyItemTip" ) );
        const utf8* const pPasteItem = SW_LOCKEY( "EditorSequencer", "PasteItem" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.hasCopiedItem() == false );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pPasteItem, SW_LOCKEY( "EditorSequencer", "PasteItemTip" ) ) ) && _document.pasteItem( _currentFrame ).has_value() )
                previewCurrentFrame();
        }
        EditorAutomationTags::record( "sequencer.pasteItem" );
        drawItemProperties();
        drawItemTracks();

        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "CinematicNote" ) );                  // 폭 전체 칸이라 이름표는 위에(오른쪽 이름표는 창 밖으로 잘린다)
        (void)EditorWidgets::drawTextFieldMultiline( "##CinematicNote", _document._note, 2 ); // 바뀐 때는 아래 IsItemDeactivatedAfterEdit 가 본다
        if ( ImGui::IsItemDeactivatedAfterEdit() )
            _document.commitNote();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "CinematicNoteTip" ) );
    }

    const utf8* SequencerPanel::findBindingName( uint32 bindingID ) const
    {
        const SequenceBinding* pBinding = _document._asset.findBinding( bindingID );
        return pBinding != nullptr ? pBinding->_name.c_str() : "?";
    }

    uint32 SequencerPanel::countUnboundBindings() const
    {
        return _viewModel.countUnboundBindings( _document._asset, getLoadedAssetPath() );
    }

    size_t SequencerPanel::countCuts() const
    {
        vector<int32> listCut;
        _document.collectCameraCutTrack( listCut );
        return listCut.size();
    }

    void SequencerPanel::bindSelectionTo( uint32 bindingID )
    {
        if ( _viewModel.bindSelection( getLoadedAssetPath(), bindingID ) )
            previewCurrentFrame();
    }

    void SequencerPanel::drawBindings()
    {
        ImGui::SeparatorText( SW_LOCKEY( "EditorSequencer", "BindingsSection" ) );
        // 바인딩 줄 바로 앞에서 모은다 — 위 도구줄 · 타임라인이 같은 프레임에 문서를 다시 읽거나 바꿀 수 있다
        gatherViewState( _viewModel, getLoadedAssetPath(), _sceneState );
        const bool bHasContext   = _sceneState._bHasContext != SW_FALSE;
        const bool bHasSelection = _sceneState._bHasSelection != SW_FALSE;
        if ( bHasContext == false )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSequencer", "NoBindingContextHint" ) );
        else
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EditorSequencer", "BindingContextFormat", TextArgumentList().addText( "player", _sceneState._contextName.c_str() ) ).c_str() );

        const float32 labelWidth = EditorChrome::measureColumns( SequencerPanelInternal::kTrackLabelColumns );
        // 바인딩은 `kSequenceMaxBindings`(1024)까지 늘고 줄마다 항목 표를 훑는다(`findSpawnItem` · `countBindingUses`) — 보이는 줄만 그린다.
        EditorVirtualList bindingList( static_cast<int32>( _document._asset._listBinding.size() ) );
        while ( bindingList.step() )
        {
            for ( int32 visibleIndex = bindingList.getBegin(); visibleIndex < bindingList.getEnd(); ++visibleIndex )
            {
                const size_t           bindingIndex = static_cast<size_t>( visibleIndex );
                const SequenceBinding& binding      = _document._asset._listBinding[bindingIndex];
                const ScopedEditorID   idScope( static_cast<int32>( binding._id ) );
                if ( EditorWidgets::drawSelectable( { binding._name.c_str(), binding._id == _document.getSelectedBinding(), EditorSelectableFlags::None, EditorWidth::measured( labelWidth ) } ) )
                    _document.selectBinding( binding._id );
                EditorAutomationTags::recordFormat( "sequencer.binding.%#", bindingIndex );
                ImGui::SameLine();
                // 묶인 오브젝트 · 스폰 · 묶이지 않음(오류 색 하나 — 고칠 일이 있는 줄)입니다.
                const auto itBoundName = _sceneState._boundName.find( binding._id );
                const bool bSpawned    = _document._asset.findSpawnItem( binding._id ) != nullptr;
                if ( bSpawned )
                    ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorSequencer", "SpawnedBinding" ) );
                else if ( itBoundName != _sceneState._boundName.end() && itBoundName->second.empty() == false )
                    ImGui::TextUnformatted( itBoundName->second.c_str() );
                else
                    ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", SW_LOCKEY( "EditorSequencer", "UnboundBinding" ) );
                ImGui::SameLine();
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EditorSequencer", "BindingUsesFormat", TextArgumentList().addInteger( "count", static_cast<int64>( _document._asset.countBindingUses( binding._id ) ) ) ).c_str() );
            }
        }
        if ( _document._asset._listBinding.empty() )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSequencer", "NoBindingsHint" ) );

        const utf8* const pAdd = SW_LOCKEY( "EditorSequencer", "AddBindingFromSelection" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bHasSelection == false );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, pAdd } ) && bHasSelection )
            {
                const uint32 bindingID = _document.addBinding( _sceneState._selectionName.c_str() );
                bindSelectionTo( bindingID );
            }
        }
        EditorAutomationTags::record( "sequencer.addBindingFromSelection" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "AddBindingFromSelectionTip" ) );

        const utf8* const pBind = SW_LOCKEY( "EditorSequencer", "BindSelection" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bHasContext == false || bHasSelection == false || _document._asset.findBinding( _document.getSelectedBinding() ) == nullptr );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pBind, SW_LOCKEY( "EditorSequencer", "BindSelectionTip" ) ) ) )
                bindSelectionTo( _document.getSelectedBinding() );
        }
        EditorAutomationTags::record( "sequencer.bindSelection" );

        const utf8* const pDelete = SW_LOCKEY( "EditorSequencer", "DeleteBinding" );
        const bool        bUsed   = _document._asset.countBindingUses( _document.getSelectedBinding() ) > 0;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document._asset.findBinding( _document.getSelectedBinding() ) == nullptr || bUsed );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pDelete, SW_LOCKEY( "EditorSequencer", "DeleteBindingTip" ) ) ) )
                (void)_document.removeBinding( _document.getSelectedBinding() ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        }

        // 고른 바인딩의 이름(표시용 — 오브젝트를 찾는 데 쓰지 않는다)입니다.
        for ( SequenceBinding& binding : _document._asset._listBinding )
        {
            if ( binding._id != _document.getSelectedBinding() )
                continue;
            string name = binding._name;
            EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorSequencer", "BindingNameLabel" ), SW_LOCKEY( "EditorSequencer", "BindingNameTip" ) );
            (void)EditorWidgets::drawTextField( "##bindingName", name, EditorWidth::fill() );
            if ( ImGui::IsItemDeactivatedAfterEdit() && _document.renameBinding( binding._id, name ) )
                break;
        }
    }

    void SequencerPanel::drawCameraCutTrack()
    {
        ImGui::SeparatorText( SW_LOCKEY( "EditorSequencer", "CameraCutsSection" ) );
        const utf8* const pAddCut = SW_LOCKEY( "EditorSequencer", "AddCutButton" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document._asset.findBinding( _document.getSelectedBinding() ) == nullptr );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, pAddCut } ) && _document.addCameraCut( _currentFrame ).has_value() )
                previewCurrentFrame();
        }
        EditorAutomationTags::record( "sequencer.addCut" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "AddCutTip" ) );

        _document.collectCameraCutTrack( _listCutItem );
        CameraCutTracks cutLane{ *this };
        applyTimelineResult( makeTimeline( "##cutLane" ).drawTracks( _timeline, cutLane ) );
    }

    void SequencerPanel::drawShotTools()
    {
        // 컷 차선이 쇼트 목록이다(언리얼 Camera Cut 트랙 · Shot 트랙의 쇼트 하나 = 컷 하나). 하위 시퀀스(Shot 트랙)는 두지 않는다 — 쇼트를 따로 저작할 요구가 확인되기 전까지 한 시퀀스의 컷으로 짠다.
        const utf8* const pSplit      = SW_LOCKEY( "EditorSequencer", "SplitCut" );
        bool              bCutsEdited = false; // 컷을 나누거나 지웠을 때만 아래에서 번호를 다시 모은다(`drawCameraCutTrack` 이 이 프레임에 모았다)
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, pSplit } ) && _document.splitCameraCut( _currentFrame ).has_value() )
        {
            bCutsEdited = true;
            previewCurrentFrame();
        }
        EditorAutomationTags::record( "sequencer.splitCut" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "SplitCutTip" ) );

        const SequenceTrackItem*    pSelected     = _document.findSelectedItem();
        const SequenceItemTypeInfo* pSelectedType = pSelected != nullptr ? SequenceAsset::findItemTypeInfo( pSelected->_type ) : nullptr;
        const bool                  bCutSelected  = pSelectedType != nullptr && pSelectedType->_bCutsCamera;
        const uint32                cutBinding    = bCutSelected ? pSelected->_binding : kSequenceNoBinding; // 아래 지우기가 항목을 없앤다 - 그 뒤에는 항목을 보지 않는다

        const utf8* const pDelete = SW_LOCKEY( "EditorSequencer", "DeleteCut" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bCutSelected == false );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pDelete, SW_LOCKEY( "EditorSequencer", "DeleteCutTip" ) ) ) && _document.removeCameraCut( _document.getSelectedItem() ) )
            {
                bCutsEdited = true;
                previewCurrentFrame();
            }
        }
        EditorAutomationTags::record( "sequencer.deleteCut" );

        const utf8* const pCamera = SW_LOCKEY( "EditorSequencer", "CutCamera" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bCutSelected == false || cutBinding == _document.getSelectedBinding() || _document._asset.findBinding( _document.getSelectedBinding() ) == nullptr );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pCamera, SW_LOCKEY( "EditorSequencer", "CutCameraTip" ) ) ) && _document.setCutCamera( _document.getSelectedItem(), _document.getSelectedBinding() ) )
                previewCurrentFrame();
        }
        EditorAutomationTags::record( "sequencer.cutCamera" );

        if ( bCutsEdited )
            _document.collectCameraCutTrack( _listCutItem ); // 위 단추가 컷을 나누거나 지웠다 — 옛 번호로 그리지 않는다
        if ( _listCutItem.empty() )
            return; // 빈 차선은 컷 차선이 이유와 할 일을 적는다
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH;
        const ScopedEditorTable   table  = EditorWidgets::beginHeaderTable( "##shotList",
                                                                            { { SW_LOCKEY( "EditorSequencer", "ShotCameraColumn" ) },
                                                                              { SW_LOCKEY( "EditorSequencer", "ShotStartColumn" ) },
                                                                              { SW_LOCKEY( "EditorSequencer", "ShotEndColumn" ) },
                                                                              { SW_LOCKEY( "EditorSequencer", "ShotLengthColumn" ) } },
                                                                            kFlags );
        if ( table.isOpen() == false )
            return;
        EditorVirtualList shotList( static_cast<int32>( _listCutItem.size() ) ); // 컷은 항목 상한(`kSequenceMaxItems`)까지 늘 수 있다 — 보이는 줄만 그린다
        while ( shotList.step() )
        {
            for ( int32 visibleIndex = shotList.getBegin(); visibleIndex < shotList.getEnd(); ++visibleIndex )
            {
                const size_t             shotIndex = static_cast<size_t>( visibleIndex );
                const int32              cutIndex  = _listCutItem[shotIndex];
                const SequenceTrackItem& cut       = _document._asset._listItem[static_cast<size_t>( cutIndex )];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                {
                    const ScopedEditorID idScope( cutIndex );
                    // 줄을 누르면 그 컷을 고르고 첫 프레임으로 간다(쇼트 목록에서 쇼트로 가기).
                    if ( EditorWidgets::drawSelectable( { findBindingName( cut._binding ), cutIndex == _document.getSelectedItem(), EditorSelectableFlags::SpanAllColumns } ) )
                    {
                        _document.selectItem( cutIndex );
                        _currentFrame = cut._start;
                        previewCurrentFrame();
                    }
                    EditorAutomationTags::recordFormat( "sequencer.shot.%#", shotIndex );
                }
                // 숫자는 오른쪽 맞춤(표는 규칙과 정렬).
                const int32 arrValue[] = { cut._start, cut._end, cut._end - cut._start + 1 };
                for ( const int32 value : arrValue )
                {
                    ImGui::TableNextColumn();
                    fixed_string<constant::buffer::kMax32> text;
                    formatstring( text, "%#", value );
                    EditorChrome::alignNextRight( ImGui::CalcTextSize( text.c_str() ).x );
                    ImGui::TextUnformatted( text.c_str() );
                }
            }
        }
    }

    void SequencerPanel::drawViewControls()
    {
        constexpr float32 kZoomStep = 0.5f; // 단추 한 번에 폭이 반(확대) · 두 배(축소)
        const utf8* const pZoomIn   = SW_LOCKEY( "EditorSequencer", "ZoomIn" );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, pZoomIn } ) )
            _document.zoomView( kZoomStep, _document.computeRatioAtFrame( static_cast<float32>( _currentFrame ) ) ); // 보기만 바뀐다 — 되돌리기에 남기지 않는다
        EditorAutomationTags::record( "sequencer.zoomIn" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "ZoomInTip" ) );
        const utf8* const pZoomOut = SW_LOCKEY( "EditorSequencer", "ZoomOut" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.isViewFitted() );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pZoomOut, SW_LOCKEY( "EditorSequencer", "ZoomOutTip" ) ) ) )
                _document.zoomView( 1.0f / kZoomStep, _document.computeRatioAtFrame( static_cast<float32>( _currentFrame ) ) );
            EditorAutomationTags::record( "sequencer.zoomOut" );
            const utf8* const pFit = SW_LOCKEY( "EditorSequencer", "ZoomFit" );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pFit, SW_LOCKEY( "EditorSequencer", "ZoomFitTip" ) ) ) )
                _document.fitView();
            EditorAutomationTags::record( "sequencer.zoomFit" );
        }

        // 확대한 동안만 스크롤 막대가 뜻이 있다 — 막대 값은 보이는 첫 프레임이다.
        if ( _document.isViewFitted() )
            return;
        ImGui::SameLine();
        const int32 firstFrame = _document.getViewFirstFrame();
        const int32 lastFirst  = _document._asset._frameMax - _document.getViewFrameSpan();
        int32       scroll     = firstFrame;
        EditorWidth::fill().applyToNextItem();
        if ( EditorWidgets::sliderInt( SW_WIDGET_ID( "##viewScroll" ), &scroll, _document._asset._frameMin, MathUtil::max( lastFirst, _document._asset._frameMin ), SW_LOCKEY( "EditorSequencer", "ViewRangeFormat" ) ) )
            _document.setViewFirstFrame( scroll );
        EditorAutomationTags::record( "sequencer.viewScroll" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "ViewScrollTip" ) );
    }

    EditorTimeline SequencerPanel::makeTimeline( const utf8* pID ) const
    {
        const int32    firstFrame = _document.getViewFirstFrame();
        EditorTimeline timeline;
        timeline._pID        = pID;
        timeline._viewBegin  = static_cast<float64>( firstFrame );
        timeline._viewEnd    = static_cast<float64>( firstFrame + _document.getViewFrameSpan() );
        timeline._rangeBegin = static_cast<float64>( _document._asset._frameMin );
        timeline._rangeEnd   = static_cast<float64>( _document._asset._frameMax );
        timeline._time       = static_cast<float64>( _currentFrame );
        timeline._snap       = 1.0; // 정수 프레임
        timeline._labelWidth = EditorWidth::columns( SequencerPanelInternal::kTrackLabelColumns );
        return timeline;
    }

    void SequencerPanel::applyTimelineResult( const EditorTimelineResult& result )
    {
        // 보기(확대 · 이동)는 되돌리기에 남기지 않는다
        if ( result._zoomFactor != 1.0f )
            _document.zoomView( result._zoomFactor, result._zoomAnchor );
        if ( result._scrollDelta != 0.0 )
            _document.scrollView( MathUtil::roundToInt<int32>( result._scrollDelta ) );
        if ( result._bTimeChanged == SW_FALSE )
            return;
        _currentFrame = MathUtil::roundToInt<int32>( result._time );
        if ( _previewPlayer->isPlaying() )
            _previewPlayer->seekToFrame( _currentFrame );
        previewCurrentFrame();
    }

    bool SequencerPanel::drawItemBindingCombo( SequenceTrackItem& edit, const SequenceItemTypeInfo& typeInfo )
    {
        bool        bEdited   = false;
        const bool  bRequired = typeInfo.needsField( SequenceItemField::Binding );
        const utf8* pPreview  = edit._binding == kSequenceNoBinding ? SW_LOCKEY( "EditorSequencer", "NoBindingChoice" ) : findBindingName( edit._binding );
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EditorSequencer", "BindingLabel" ), "Binding" ), pPreview ) )
        {
            if ( bRequired == false && EditorWidgets::drawSelectable( { SW_LOCKEY( "EditorSequencer", "NoBindingChoice" ), edit._binding == kSequenceNoBinding } ) )
            {
                edit._binding = kSequenceNoBinding;
                bEdited       = true;
            }
            for ( const SequenceBinding& binding : _document._asset._listBinding )
            {
                const ScopedEditorID idScope( static_cast<int32>( binding._id ) );
                if ( EditorWidgets::drawSelectable( { binding._name.c_str(), binding._id == edit._binding } ) )
                {
                    edit._binding = binding._id;
                    bEdited       = true;
                }
            }
        }
        EditorAutomationTags::record( "sequencer.item.binding" );
        EditorWidgets::drawTooltip( typeInfo._bSpawns ? SW_LOCKEY( "EditorSequencer", "SpawnBindingTip" ) : SW_LOCKEY( "EditorSequencer", "ItemBindingTip" ) );
        return bEdited;
    }

    void SequencerPanel::drawItemProperties()
    {
        constexpr float32 kClipFieldRowCount = 7.0f; // 이름 · 바인딩 · 종류의 칸 · 섞임 둘 · 섞임 미리보기 · 안내(초안이면 만들기 단추)
        // 고른 항목의 편집 필드는 늘 같은 높이의 구역에 그린다 — 고를 때만 필드가 생기면 그만큼 타임라인이 밀려 내려간다.
        EditorChrome::SectionDesc clipDesc{};
        clipDesc._pID                = "##sequence_clip";
        clipDesc._childSize          = EditorSize{ EditorWidth::inherit(), EditorHeight::measured( ImGui::GetFrameHeightWithSpacing() * kClipFieldRowCount ) };
        const ScopedEditorChild clip = EditorChrome::beginSection( clipDesc );
        // 입력 중이 아니면 문서에서 다시 뜬다(되돌리기 · 선택 변경이 칸에 보인다) — 커브 편집기의 사본과 같은 규칙이다.
        if ( ImGui::IsAnyItemActive() == false )
            _document.syncItemEdit();
        const SequenceItemTypeInfo* pTypeInfo = _document.hasEditedItem() ? SequenceAsset::findItemTypeInfo( _document._itemEdit._type ) : nullptr;
        if ( pTypeInfo == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSequencer", "SelectItemHint" ) );
        }
        else
        {
            SequenceTrackItem& edit    = _document._itemEdit;
            bool               bEdited = SequencerPanelInternal::drawItemField( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "ItemName" ), "Item Name" ), edit._name, nullptr, nullptr, "sequencer.item.name" );
            if ( pTypeInfo->allowsField( SequenceItemField::Binding ) )
                bEdited = drawItemBindingCombo( edit, *pTypeInfo ) || bEdited;
            // 종류가 쓰는 칸만 그린다 — 칸 목록은 종류 표 한 곳이다(`SequenceItemTypeInfo::_allowedProperties`).
            for ( const SequenceItemFieldView& view : kArrItemFieldView )
            {
                if ( pTypeInfo->allowsField( view._field ) == false )
                    continue;
                string     text       = edit.getFieldText( view._field );
                const bool bCommitted = SequencerPanelInternal::drawItemField( EditorThemeUtil::makeStableLabel( LocalizedText::findEnum( view._field ), view._pStableID ), text,
                                                                               EditorDataLocalization::findEnumTooltip( EnumNameCache::findEnumInfo<SequenceItemField>(), static_cast<int64>( view._field ) ), view._pDropExtension, view._pMark );
                // 에셋 칸은 반쯤 친 경로가 값이 될 수 없다 — 칸을 떠날 때 넣는다(받지 않는 경로면 값이 그대로다). 글 칸은 치는 동안에도 사본이 따라가 필수 칸 안내가 바로 바뀐다.
                if ( bCommitted || view._field != SequenceItemField::Prefab )
                    (void)edit.setFieldText( view._field, text );
                bEdited = bCommitted || bEdited;
            }
            if ( pTypeInfo->_bUsesEase )
            {
                const int32 maxFrames = edit.getMaxEaseFrames();
                bEdited               = SequencerPanelInternal::drawEaseField( SW_WIDGET_ID( "##easeIn" ), SW_LOCKEY( "EditorSequencer", "EaseInLabel" ), edit._easeInFrames,
                                                                               maxFrames, SW_LOCKEY( "EditorSequencer", "EaseInTip" ), "sequencer.item.easeIn" ) ||
                                        bEdited;
                bEdited               = SequencerPanelInternal::drawEaseField( SW_WIDGET_ID( "##easeOut" ), SW_LOCKEY( "EditorSequencer", "EaseOutLabel" ), edit._easeOutFrames,
                                                                               maxFrames, SW_LOCKEY( "EditorSequencer", "EaseOutTip" ), "sequencer.item.easeOut" ) ||
                                        bEdited;
            }

            // Ease In · Out 이 있는 항목만 구간의 섞임 가중치를 그린다(언리얼 Sequencer 섹션 위의 이징 곡선).
            const FloatCurve easeWeight = SequenceEditModel::makeEaseWeightPreview( edit );
            if ( easeWeight._listKey.empty() == false )
            {
                EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdText", "Easing" ) );
                EditorCurveEditorState::drawReadOnlyPreview( easeWeight, EditorWidth::fill(), EditorHeight::measured( ImGui::GetFrameHeight() ) );
            }

            if ( _document.isDraftingItem() )
            {
                drawItemDraftButtons();
            }
            else
            {
                // 거절되면 칸이 항목의 값으로 돌아간다. 비운 채 치는 동안에는 아래 안내가 그 사실을 미리 알린다.
                if ( bEdited && _document.commitItemEdit() )
                    previewCurrentFrame();
                if ( _document.isItemAcceptable( edit ) == false )
                    ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", SW_LOCKEY( "EditorSequencer", "RequiredFieldHint" ) );
            }
        }
    }

    void SequencerPanel::drawItemDraftButtons()
    {
        const utf8* const pCreate = SW_LOCKEY( "EditorSequencer", "CreateItemButton" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.isItemAcceptable( _document._itemEdit ) == false );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, pCreate } ) )
                (void)_document.commitItemDraft(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        }
        EditorAutomationTags::record( "sequencer.item.create" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "CreateItemTip" ) );
        const utf8* const pCancel = SW_LOCKEY( "EdVerb", "Cancel" );
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pCancel, SW_LOCKEY( "EditorSequencer", "CancelItemTip" ) ) ) )
            _document.cancelItemDraft();
        EditorAutomationTags::record( "sequencer.item.cancel" );
        if ( _document.isDraftingItem() )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorSequencer", "DraftHint" ) );
        }
    }

    void SequencerPanel::drawItemTracks()
    {
        // 더하기 · 지우기 · 사본 · 띠 끌기가 문서를 바로 고친다. 그리기 전후의 배치를 견주어 바뀌었으면 되돌리기 한 단계로 남긴다.
        const vector<SequenceTrackItem>& listItem = _document._asset._listItem;
        SequenceClipTiming::captureTiming( listItem, _listTimingBefore );

        // 더하기는 종류를 고른다(언리얼 Sequencer 의 + Track 메뉴). 필수 칸이 빈 종류는 항목 대신 초안을 연다.
        const utf8* const pAdd = SW_LOCKEY( "EdText", "Add" );
        EditorWidth::measured( ImGui::CalcTextSize( pAdd ).x + ImGui::GetFrameHeight() * 2.0f ).applyToNextItem();
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##addItem", pAdd ) )
        {
            for ( const SequenceItemType type : EnumRange<SequenceItemType>{} )
            {
                if ( EditorWidgets::drawSelectable( { EnumNameCache::getEnumName( type ), false } ) )
                {
                    const optional<int32> added = _document.addItem( type, EnumNameCache::getEnumName( type ) );
                    if ( added.has_value() )
                        _document.selectItem( *added );
                }
            }
        }
        EditorAutomationTags::record( "sequencer.addItem" );
        const utf8* const pDuplicate = SW_LOCKEY( "EdVerb", "Duplicate" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.getSelectedItem() < 0 );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, pDuplicate } ) )
            {
                const expected<int32> copied = _document.duplicateItem( _document.getSelectedItem() ); // 스폰 항목은 사본을 거절한다(한 바인딩을 둘이 채운다)
                if ( copied.has_value() )
                    _document.selectItem( *copied );
            }
        }
        EditorAutomationTags::record( "sequencer.duplicateItem" );
        const utf8* const pDelete = SW_LOCKEY( "EdVerb", "Delete" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.getSelectedItem() < 0 );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, pDelete } ) )
                (void)_document.removeItem( _document.getSelectedItem() ); // 고른 번호는 문서가 당긴다
        }
        EditorAutomationTags::record( "sequencer.deleteItem" );

        ItemTracks itemTracks{ *this };
        applyTimelineResult( makeTimeline( "##itemTracks" ).drawTracks( _timeline, itemTracks ) );
        if ( SequenceClipTiming::hasTimingChanged( _listTimingBefore, listItem ) )
        {
            _document.commitTimelineEdit();
            previewCurrentFrame();
        }
    }

    void SequencerPanel::drawKeyTracks()
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "KeyTracks" ) );
        // 트랙은 고른 바인딩에 붙는다 — 고른 바인딩이 없으면 더할 대상이 없다.
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document._asset.findBinding( _document.getSelectedBinding() ) == nullptr );
            // 종류 표를 돈다 — 새 트랙 종류는 엔진 표(`SequenceAsset::findTrackTypeInfo`)의 한 줄이고 여기를 고치지 않는다.
            for ( int32 typeIndex = 0; typeIndex < static_cast<int32>( SequenceTrackType::Count ); ++typeIndex )
            {
                const SequenceTrackType             type  = static_cast<SequenceTrackType>( typeIndex );
                const SequenceAsset::TrackTypeInfo* pInfo = SequenceAsset::findTrackTypeInfo( type );
                if ( pInfo == nullptr )
                    continue;
                fixed_string<constant::buffer::kMax64> label;
                formatstring( label, "+ %# Track", pInfo->_pNamePrefix );
                const EditorWidgets::ButtonDesc addDesc{ EditorButtonType::Text, label.c_str() };
                const bool                      bAdd = typeIndex > 0 ? EditorWidgets::drawInlineButton( addDesc ) : EditorWidgets::drawButton( addDesc ); // 첫 단추는 새 줄에서 시작한다
                if ( bAdd )
                    addKeyTrack( type );
                EditorAutomationTags::recordFormat( "sequencer.addTrack.%#", EnumNameCache::getEnumName( type ) );
                if ( EditorWidgets::isTooltipHovered() )
                    EditorWidgets::showTooltip( SW_LOCKEYFORMAT( "EditorSequencer", "AddTrackTipFormat", TextArgumentList().addText( "type", pInfo->_pNamePrefix ) ).c_str() );
            }
        }
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.getSelectedTrack() < 0 );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "DeleteTrack" ), SW_LOCKEY( "EditorSequencer", "DeleteTrackTip" ) ) ) )
                (void)_document.removeSelectedTrack(); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        }
        // 순서는 파일의 트랙 순서다(재생 결과는 같다 — 트랙은 서로 다른 값을 몬다). 언리얼 Sequencer 는 트리 줄을 끌어 바꾼다.
        const int32       trackCount = static_cast<int32>( _document._asset._listTrack.size() );
        const utf8* const pMoveUp    = SW_LOCKEY( "EditorSequencer", "MoveTrackUp" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.getSelectedTrack() <= 0 || _document.getSelectedTrack() >= trackCount );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pMoveUp, SW_LOCKEY( "EditorSequencer", "MoveTrackUpTip" ) ) ) )
                (void)_document.moveTrack( _document.getSelectedTrack(), _document.getSelectedTrack() - 1 ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        }
        EditorAutomationTags::record( "sequencer.moveTrackUp" );
        const utf8* const pMoveDown = SW_LOCKEY( "EditorSequencer", "MoveTrackDown" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.getSelectedTrack() < 0 || _document.getSelectedTrack() + 1 >= trackCount );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pMoveDown, SW_LOCKEY( "EditorSequencer", "MoveTrackDownTip" ) ) ) )
                (void)_document.moveTrack( _document.getSelectedTrack(), _document.getSelectedTrack() + 1 ); // 바꿨으면 모델이 되돌리기 이름으로 알린다(감사 E-16)
        }
        EditorAutomationTags::record( "sequencer.moveTrackDown" );
        const utf8* const pCopyKeys = SW_LOCKEY( "EditorSequencer", "CopyKeys" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.getSelectedKeys().empty() );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pCopyKeys, SW_LOCKEY( "EditorSequencer", "CopyKeysTip" ) ) ) )
                (void)_document.copySelectedKeys(); // 클립보드만 바뀐다 — 문서 편집이 아니다
        }
        EditorAutomationTags::record( "sequencer.copyKeys" );
        const utf8* const pPasteKeys = SW_LOCKEY( "EditorSequencer", "PasteKeys" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.hasCopiedKeys() == false || _document.getSelectedTrack() < 0 );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pPasteKeys, SW_LOCKEY( "EditorSequencer", "PasteKeysTip" ) ) ) && _document.pasteKeys( _currentFrame ) > 0 )
                previewCurrentFrame();
        }
        EditorAutomationTags::record( "sequencer.pasteKeys" );
        const utf8* const pDeleteKeys = SW_LOCKEY( "EditorSequencer", "DeleteSelectedKeys" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _document.getSelectedKeys().empty() );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pDeleteKeys, SW_LOCKEY( "EditorSequencer", "DeleteSelectedKeysTip" ) ) ) && _document.removeSelectedKeys() > 0 )
                previewCurrentFrame();
        }
        EditorAutomationTags::record( "sequencer.deleteSelectedKeys" );

        const vector<SequenceKeyTrack>& listTrack = _document._asset._listTrack;
        if ( listTrack.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorSequencer", "NoKeyTracksHint" ) );
            return;
        }

        // 칸은 키 띠를 그리기 전에 고른 트랙을 그린다. 키 띠를 누르면 고름은 바로 바뀌지만 치던 칸은 이 프레임에 비활성이 되며 글을 넣는다 — 새로 고른 트랙으로 그리면 앞 트랙의 글이 새 트랙에 들어간다.
        const int32 shownTrack = _document.getSelectedTrack();
        KeyTracks   keyTracks{ *this };
        applyTimelineResult( makeTimeline( "##keyTracks" ).drawTracks( _timeline, keyTracks ) );

        if ( VectorUtil::isValidIndex( listTrack, shownTrack ) )
        {
            const ScopedEditorID trackID( shownTrack ); // 트랙마다 다른 칸이다 — ImGui 가 한 칸의 입력을 다음 트랙으로 잇지 않는다
            drawSelectedTrack( _document._asset._listTrack[static_cast<size_t>( shownTrack )] );
        }
        drawChannelCurve();
    }

    void SequencerPanel::drawTrackTextField( const utf8* pLabel, string& inoutText, const utf8* pTooltip, const utf8* pMark, bool bPreviewOnEdit )
    {
        // 이름표는 왼쪽 열(인스펙터와 같은 `drawPropertyRowLabel`), 칸은 남은 폭 — ImGui 기본(오른쪽 이름표)은 칸이 창 폭을 따라 늘고 이름표가 줄 끝으로 밀렸다.
        {
            const ScopedEditorID idScope( pLabel );
            EditorWidgets::drawPropertyRowLabel( pLabel );
            EditorWidgets::drawTextField( "##value", inoutText, EditorWidth::fill() );
        }
        EditorAutomationTags::record( pMark );
        if ( pTooltip != nullptr )
            EditorWidgets::drawTooltip( pTooltip );
        if ( ImGui::IsItemDeactivatedAfterEdit() == false )
            return;
        _document.commitTrackEdit();
        if ( bPreviewOnEdit )
            previewCurrentFrame();
    }

    void SequencerPanel::drawSelectedTrack( SequenceKeyTrack& track )
    {
        ImGui::Separator();
        drawTrackTextField( SW_LOCKEY( "EditorSequencer", "TrackNameLabel" ), track._name, nullptr, "sequencer.trackName", false );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EditorSequencer", "TrackTargetLabel" ) );
        ImGui::TextUnformatted( findBindingName( track._binding ) );
        if ( track._type == SequenceTrackType::Property )
            drawTrackTextField( SW_LOCKEY( "EditorSequencer", "PropertyLabel" ), track._propertyPath, SW_LOCKEY( "EditorSequencer", "PropertyPathTip" ), "sequencer.trackPath", true );
        else if ( track._type == SequenceTrackType::RigSlot )
            drawTrackTextField( SW_LOCKEY( "EditorSequencer", "RigSlotLabel" ), track._propertyPath, SW_LOCKEY( "EditorSequencer", "RigSlotTip" ), "sequencer.trackPath", true );

        const float32 frame = static_cast<float32>( _currentFrame );
        float32       arrCurrent[kSequenceMaxChannelCount]{};
        const bool    bTargetFound = _viewModel.readTrackValues( _document._asset, getLoadedAssetPath(), track, arrCurrent, kSequenceMaxChannelCount );

        if ( track._type == SequenceTrackType::Property )
            drawPropertyChannelFit( track );
        drawKeyButtons( track, frame, arrCurrent, bTargetFound );
        drawChannelRows( track, frame, arrCurrent );
    }

    void SequencerPanel::drawPropertyChannelFit( SequenceKeyTrack& track )
    {
        const uint32 targetCount = _viewModel.findPropertyChannelCount( _document._asset, getLoadedAssetPath(), track );
        if ( targetCount == 0 || targetCount == track._listChannel.size() )
            return;
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorSequencer", "FitChannelsButton" ) } ) )
            (void)_document.setPropertyChannelCount( track, targetCount );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "FitChannelsTip" ) );
        EditorAutomationTags::record( "sequencer.fitChannels" );
    }

    void SequencerPanel::drawKeyButtons( SequenceKeyTrack& track, float32 frame, const float32* pArrCurrent, bool bTargetFound )
    {
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bTargetFound == false );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorSequencer", "KeyButton" ) } ) )
            {
                // 채널 수만큼 읽었으므로(`readTrackValues`) 지면 트랙 채널이 그 사이 바뀐 것이다.
                if ( _document.addKey( track, frame, span<const float32>( pArrCurrent, track._listChannel.size() ) ) == false )
                    SW_LOG_WARNING_ID( "SequencerPanel.KeyNotAdded", "Sequencer: the key at frame %# was not added to track '%#' (value count differs from its channels)", frame, track._name.c_str() );
            }
        }
        EditorAutomationTags::record( "sequencer.addKey" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "AddKeyTip" ) );
        const utf8* const pDeleteKey = SW_LOCKEY( "EditorSequencer", "DeleteKeyButton" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( track.hasKeyAt( frame ) == false );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, pDeleteKey, SW_LOCKEY( "EditorSequencer", "DeleteKeyTip" ) ) ) && _document.removeKeysAt( track, frame ) )
                previewCurrentFrame();
        }
        track.collectKeyFrames( _listKeyFrame );
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::arrow( "##previousKey", ImGuiDir_Left ) ) )
        {
            const optional<int32> previousFrame = _document.findPreviousKeyFrame( _listKeyFrame, _currentFrame );
            if ( previousFrame.has_value() )
            {
                _currentFrame = *previousFrame;
                previewCurrentFrame();
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "PreviousKeyTip" ) );
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::arrow( "##nextKey", ImGuiDir_Right ) ) )
        {
            const optional<int32> nextFrame = _document.findNextKeyFrame( _listKeyFrame, _currentFrame );
            if ( nextFrame.has_value() )
            {
                _currentFrame = *nextFrame;
                previewCurrentFrame();
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "NextKeyTip" ) );
        if ( bTargetFound == false )
        {
            ImGui::SameLine();
            const utf8* pMissing = SW_LOCKEY( "EditorSequencer", "TargetNotFound" );
            if ( track._type == SequenceTrackType::Property )
                pMissing = SW_LOCKEY( "EditorSequencer", "PropertyTargetNotFound" );
            else if ( track._type == SequenceTrackType::RigSlot )
                pMissing = SW_LOCKEY( "EditorSequencer", "RigSlotTargetNotFound" );
            else if ( track._type == SequenceTrackType::CameraLens )
                pMissing = SW_LOCKEY( "EditorSequencer", "LensTargetNotFound" );
            ImGui::TextDisabled( "%s", pMissing );
        }
    }

    void SequencerPanel::drawChannelRows( SequenceKeyTrack& track, float32 frame, const float32* pArrCurrent )
    {
        const uint32 channelCount = static_cast<uint32>( track._listChannel.size() );
        for ( uint32 channelIndex = 0; channelIndex < channelCount; ++channelIndex )
        {
            const ScopedEditorID idScope( static_cast<int32>( channelIndex ) );
            const bool           bKeyed    = track.findChannelKey( channelIndex, frame ).has_value();
            const bool           bRotation = SequenceEditModel::isRotationChannel( track, channelIndex );
            // 키가 없는 채널은 대상의 지금 값을 보인다.
            const float32 currentValue = channelIndex < kSequenceMaxChannelCount ? pArrCurrent[channelIndex] : 0.0f;
            float32       value        = SequenceEditModel::computeChannelDisplayValue( track, channelIndex, frame, currentValue );
            // 키가 있는 프레임이면 표식을 강조색으로 — 언리얼 Sequencer 채널 줄의 키 마름모에 해당한다.
            ImGui::TextColored( bKeyed ? ImGui::GetStyleColorVec4( ImGuiCol_CheckMark ) : ImGui::GetStyleColorVec4( ImGuiCol_TextDisabled ), bKeyed ? "<>" : "--" );
            ImGui::SameLine();
            // 이름표 열 · 값 · 커브 단추 순서(인스펙터 줄과 같다) — 값 칸은 단추 몫을 뺀 남은 폭이다.
            const utf8* const pCurve = SW_LOCKEY( "EditorSequencer", "CurveButton" );
            EditorWidgets::drawPropertyRowLabel( track.getChannelName( channelIndex ) );
            EditorWidth::fillLeaving( EditorChrome::measureSmallButton( pCurve ) + ImGui::GetStyle().ItemSpacing.x ).applyToNextItem();
            const float32 speed = bRotation ? PropertyGridLayout::kAngleDragSpeed : SequencerPanelInternal::kValueDragSpeed;
            if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##value" ), &value, speed, 0.0f, 0.0f, bRotation ? "%.2f deg" : "%.3f" ) )
            {
                (void)_document.setChannelValue( track, channelIndex, frame, value ); // 끄는 동안의 알림은 상호작용 구간 하나 — 되돌리기 한 단계
                previewCurrentFrame();
            }
            EditorAutomationTags::recordFormat( "sequencer.channel.%#", channelIndex );
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, pCurve } ) )
            {
                _document._curveTrack    = _document.getSelectedTrack();
                _document._curveChannel  = static_cast<int32>( channelIndex );
                _curveState              = EditorCurveEditorState{};
                _curveState._working     = track._listChannel[channelIndex];
                _curveState._bFitPending = true;
            }
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSequencer", "OpenCurveTip" ) );
            EditorAutomationTags::recordFormat( "sequencer.curve.%#", channelIndex );
        }
    }

    void SequencerPanel::drawChannelCurve()
    {
        FloatCurve* pChannel = _document.findCurveChannel();
        if ( pChannel == nullptr )
            return;
        const SequenceKeyTrack& track   = *_document.findCurveTrack();
        FloatCurve&             channel = *pChannel;

        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Curve" ) );
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Frames", TextArgumentList().addText( "name", track._name.c_str() ).addText( "curveChannel", track.getChannelName( static_cast<uint32>( _document._curveChannel ) ) ) ).c_str() );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "Close" ) } ) )
        {
            _document._curveTrack = constant::InvalidIndex::kInt32;
            return;
        }
        // 끄는 중 · 필드 입력 중이 아니면 채널에서 다시 뜬다(되돌리기 · 값 필드의 편집이 편집기에 보인다).
        if ( _curveState._drag == EditorCurveDrag::None && ImGui::IsAnyItemActive() == false )
            _curveState._working = channel;
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##sequencerCurve", EditorSize{ EditorWidth::inherit(), EditorHeight::lines( SequencerPanelInternal::kCurveAreaLines ) }, ImGuiChildFlags_Borders ) )
        {
            if ( EditorCurveEditorState::drawEditor( _curveState, "sequencer.curve" ) )
            {
                _document.setCurveChannel( channel, _curveState._working );
                previewCurrentFrame();
            }
        }
    }

    void SequencerPanel::addKeyTrack( SequenceTrackType type )
    {
        (void)_document.addTrack( type ); // 알림 · 되돌리기 이름은 Model 이 낸다
    }

    bool SequencerPanel::tryGetSelectedTrackKeyFrameCount( uint32& outCount ) const
    {
        const SequenceKeyTrack* pTrack = _document.findSelectedTrack();
        if ( pTrack == nullptr )
            return false;
        vector<float32> listFrame;
        pTrack->collectKeyFrames( listFrame );
        outCount = static_cast<uint32>( listFrame.size() );
        return true;
    }

    void SequencerPanel::previewCurrentFrame()
    {
        // 미리보기는 메모(`_note`)를 읽지 않는다 — 저장 글을 짓는 `captureAsset` 의 통째 사본을 프레임마다 만들지 않는다.
        applyPreviewFrame( _document._asset, _currentFrame );
    }

    void SequencerPanel::applyPreviewFrame( const SequenceAsset& asset, int32 frame )
    {
        _viewModel.applyPreviewFrame( asset, getLoadedAssetPath(), frame );
    }

    void SequencerPanel::releasePreview()
    {
        _viewModel.releasePreview( _document._asset, getLoadedAssetPath() );
    }

    ReadResult SequencerPanel::loadDocument( string_view path )
    {
        if ( path.empty() )
            return ReadResult::Missing;

        // 읽지 못하면 문서 · 고름 · 미리보기가 그대로다 — 결과를 돌려주므로 기반이 표시하고 저장을 막는다(표시 없이 돌아가면 프레임마다 다시 읽는다).
        const SequenceAsset previous = _document._asset; // 미리보기 구간은 앞 문서의 번호라 앞 문서로 푼다(읽기가 문서를 덮으므로 사본)
        const ReadResult    result   = _document.loadDocument( path );
        if ( result == ReadResult::Invalid )
            return result;
        _viewModel.releasePreview( previous, getLoadedAssetPath() ); // 열린 경로는 기반이 아직 앞 문서로 든다
        _currentFrame = _document._asset._frameMin;
        _viewModel.resetContext( path );
        return result;
    }

    bool SequencerPanel::saveDocument( AssetWriter& writer )
    {
        return getLoadedAssetPath().empty() == false && SequencerViewModel::saveSequence( writer, captureAsset(), getLoadedAssetPath() );
    }

    SequenceAsset SequencerPanel::captureAsset() const
    {
        SequenceAsset asset = _document._asset;
        asset._note         = _document._note;
        return asset;
    }

    void SequencerPanel::applyAsset( const SequenceAsset& asset )
    {
        _document.restoreAsset( asset );
        _document._note = asset._note;
    }

    string SequencerPanel::captureDocumentText() const
    {
        return captureAsset().toXML();
    }

    bool SequencerPanel::applyDocumentText( string_view text )
    {
        SequenceAsset restored;
        // 읽지 못한 스냅숏으로 문서를 비우면 다음 저장이 내용을 잃는다 — 지금 문서를 그대로 둔다.
        if ( text.empty() == false && restored.loadFromDetachedText( text ) == false )
        {
            SW_LOG_WARNING_ID( "SequencerPanel.SequenceUndoSnapshotCould", "Sequence undo snapshot could not be read - keeping the current sequence" );
            return false;
        }
        applyAsset( restored );
        return true;
    }

    bool SequencerPanel::isPreviewPlaying() const
    {
        return _previewPlayer != nullptr && _previewPlayer->isPlaying() && _previewPlayer->isPaused() == false;
    }

    bool SequencerPanel::isPreviewReversed() const
    {
        return _previewPlayer != nullptr && _previewPlayer->isPlaying() && _previewPlayer->isReversed();
    }

    void SequencerPanel::playPreview( PlayDirection direction )
    {
        syncPreviewPlayer();
        _previewPlayer->playFromFrame( _currentFrame, direction );
    }

    void SequencerPanel::syncPreviewPlayer()
    {
        if ( _previewPlayer == nullptr )
            return;
        _previewPlayer->setAsset( _document._asset );
        _previewPlayer->setLoopMode( LoopMode::Loop );
    }

    void SequencerPanel::updatePreview( float32 deltaSeconds )
    {
        if ( _previewPlayer == nullptr || _previewPlayer->isPlaying() == false )
            return;
        (void)_previewPlayer->update( deltaSeconds ); // 미리보기는 지금 프레임만 적용한다 — 이벤트를 내지 않으니 지난 구간은 쓰지 않는다
        _currentFrame = _previewPlayer->getCurrentFrame();
        applyPreviewFrame( _previewPlayer->getAsset(), _currentFrame );
    }
} // namespace sw::editor
