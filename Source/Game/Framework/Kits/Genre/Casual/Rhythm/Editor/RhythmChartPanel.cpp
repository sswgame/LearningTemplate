/**
 * @file RhythmChartPanel.cpp
 * @brief 리듬 채보 편집 창입니다. 채보(`*.chart.xml`)의 노트를 레인마다 한 행인 박 시간축에 놓고 지우고 옮기며, 롱노트의 길이를 가장자리로 끕니다.
 *        레인 아래 세 행에 변속 · 정지 · 변박(`<Bpm>` · `<Stop>` · `<Measure>`)을 놓고 옮기고, 음악을 재생 머리 자리부터 들으며 재생 머리가 따라가는 것을 봅니다.
 * @details StepMania 편집 모드 · ArrowVortex · osu!mania 편집기의 자리다 — 레인의 빈 자리를 누르면 박 맞춤 걸음에 탭 노트가 놓이고, 노트를 누르면 골라지며 끌면 옮겨진다.
 *          문서 · 되돌리기 · 저장 · 검증은 틀(`CatalogDomainPanel`)이, 노트 행과 편집 명령은 `RhythmChartEditModel`(Model/, ImGui 없음)이 든다. 이 파일은 그리기와 누름 · 끌기 결과를 명령으로 넘기는 일만 한다.
 *          노트 놓기는 누를 때, 옮기기 · 길이 바꾸기는 놓을 때 한 번 명령을 불러 한 번이 되돌리기 한 단계다. 미리 듣기는 보기라 문서에 남지 않는다 — 오디오 서비스는 모델이 찾는다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Panels/Asset/Catalog/CatalogDomainPanel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorTimeline.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Casual/Rhythm/Editor/Model/RhythmChartEditModel.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw
{
    // Rhythm 키트의 에디터 확장 글(에디터 현지화 폴더의 `plugins/rhythm/`) — 이 모듈이 올라온 동안만 조회 사슬에 든다. 에디터 모듈이라 배포 팩에 담지 않는다.
    SW_STATIC_REGISTRATION( LocalizationModuleProject, RhythmKitEditor, "editor/localization/plugins/rhythm/rhythm.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    /**
     * @class RhythmChartPanel
     * @brief 파일 머리말 참고.
     */
    class RhythmChartPanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize     = EditorTextExtent::ofText( 150.0f, 30.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32          kListColumns     = 32.0f;                                     ///< 채보 정보 칸 폭(글자 칸 수)
        static constexpr float32          kLabelColumns    = 4.0f;                                      ///< 시간축의 레인 번호 열 폭(글자 칸 수)
        static constexpr float32          kLaneLines       = 1.5f;                                      ///< 레인 행 높이(글자 줄)
        static constexpr float32          kSnapColumns     = 10.0f;                                     ///< 맞춤 걸음 콤보 폭(글자 칸 수)
        static constexpr float64          kTailBeats       = 8.0;                                       ///< 마지막 노트 뒤로 더 갈 수 있는 박 — 곡 끝에 노트를 이어 놓을 자리
        static constexpr float32          kMeasureLineSize = 2.0f;                                      ///< 마디선 굵기(박 선은 1)
        static constexpr float32          kBeatLineAlpha   = 0.25f;                                     ///< 박 선의 불투명도(흐린 글자색 기준)
        static constexpr float32          kTapMarkRatio    = 0.25f;                                     ///< 탭 노트 표시의 반 폭(글자 줄 높이 비 — 키 마름모 크기쯤)
        static constexpr int32            kDefaultSnap     = 4;                                         ///< 처음 맞춤 걸음(한 박을 넷으로 — 16 분음표)
        /** @brief 고를 수 있는 맞춤 걸음(한 박을 나누는 수)입니다. 3 · 6 은 셋잇단이다. */
        static constexpr int32 kArrSnapDivision[] = { 1, 2, 3, 4, 6, 8 };

        /** @brief 레인의 빈 자리를 누른 자리입니다(박은 맞춘 값). */
        struct LanePress
        {
            int32   _lane{ 0 };
            float32 _beat{ 0.0f };
        };

        /** @brief 노트를 끌어 놓은 결과입니다. */
        struct NoteDrag
        {
            uint32                   _note{ 0 };
            float32                  _deltaBeat{ 0.0f };
            EditorTimelineDragTarget _target{ EditorTimelineDragTarget::Section };
        };

        /** @brief 빠르기 표지 행의 빈 자리를 누른 자리입니다(박은 맞춘 값). */
        struct TimingPress
        {
            RhythmTimingType _type{ RhythmTimingType::Bpm };
            float32          _beat{ 0.0f };
        };

        /**
         * @brief 레인마다 한 행인 시간축 행입니다 — 탭 노트는 키, 롱노트는 구간이다. 레인 아래로 빠르기 표지(변속 · 정지 · 변박) 종류마다 한 행이 선다(키).
         *        누름 · 끌기는 적어 두고 시간축을 다 그린 뒤 창이 명령으로 넘긴다(그리는 중에 행을 다시 짓지 않는다).
         */
        struct LaneTrack final : IEditorTimelineTrackSource
        {
            const vector<RhythmChartEditModel::NoteRow>&   _listNote;
            const vector<RhythmChartEditModel::TimingRow>& _listTiming;
            const vector<float32>&                         _listMeasureBeat;
            optional<uint32>                               _selectedNote;
            optional<uint32>                               _selectedTiming;
            int32                                          _laneCount;
            vector<uint32>                                 _listRowKeyNote{};     ///< 지금 행의 키 → 노트 번호(`collectRow` 순서)
            vector<uint32>                                 _listRowSectionNote{}; ///< 지금 행의 구간 → 노트 번호
            vector<uint32>                                 _listRowKeyTiming{};   ///< 지금 행의 키 → 빠르기 표지 번호
            optional<uint32>                               _pressedNote{};        ///< 누른 노트(고른다)
            optional<uint32>                               _pressedTiming{};      ///< 누른 빠르기 표지(고른다)
            optional<LanePress>                            _place{};              ///< 레인의 빈 자리를 눌렀다(노트를 놓는다)
            optional<TimingPress>                          _placeTiming{};        ///< 빠르기 표지 행의 빈 자리를 눌렀다(표지를 놓는다)
            optional<NoteDrag>                             _drag{};               ///< 롱노트를 끌어 놓았다
            float32                                        _keysDelta{ 0.0f };    ///< 고른 키(탭 노트 · 빠르기 표지)를 끌어 놓았다(0 이면 없다)

            LaneTrack( const RhythmChartEditModel& model, const vector<float32>& listMeasureBeat, const optional<uint32> selectedNote, const optional<uint32> selectedTiming )
                : _listNote{ model.getNoteRows() }
                , _listTiming{ model.getTimingRows() }
                , _listMeasureBeat{ listMeasureBeat }
                , _selectedNote{ selectedNote }
                , _selectedTiming{ selectedTiming }
                , _laneCount{ model.getLaneCount() }
            {
            }

            bool isSelected( uint32 note ) const { return _selectedNote.has_value() && *_selectedNote == note; }
            /** @brief 행 @p row 가 레인 아래의 빠르기 표지 행이면 true 입니다. 그 종류는 `getTimingType` 다. */
            bool             isTimingRow( int32 row ) const { return row >= _laneCount; }
            RhythmTimingType getTimingType( int32 row ) const { return RhythmChartEditModel::getTimingTypeAt( static_cast<uint32>( row - _laneCount ) ); }

            int32   getRowCount() const override { return _laneCount + static_cast<int32>( RhythmChartEditModel::getTimingTypeCount() ); }
            float32 getRowHeightLines( int32 row ) const override { return isTimingRow( row ) ? 1.0f : kLaneLines; }

            void drawRowLabel( int32 row, float32 /*width*/ ) override
            {
                // 빠르기 표지 행의 이름표는 원소 이름(데이터 철자)이라 번역하지 않는다
                if ( isTimingRow( row ) )
                    ImGui::TextUnformatted( EnumNameCache::getEnumName( getTimingType( row ) ) );
                else
                    ImGui::Text( "%d", row );
            }

            void collectRow( int32 row, vector<EditorTimelineKey>& outListKey, vector<EditorTimelineSection>& outListSection ) override
            {
                _listRowKeyNote.clear();
                _listRowSectionNote.clear();
                _listRowKeyTiming.clear();
                if ( isTimingRow( row ) )
                {
                    const RhythmTimingType type = getTimingType( row );
                    for ( uint32 timing = 0; timing < static_cast<uint32>( _listTiming.size() ); ++timing )
                    {
                        if ( _listTiming[timing]._type != type )
                            continue;
                        const bool bSelected = _selectedTiming.has_value() && *_selectedTiming == timing;
                        outListKey.emplace_back( static_cast<float64>( _listTiming[timing]._beat ), bSelected );
                        _listRowKeyTiming.push_back( timing );
                    }
                    return;
                }
                const uint32 color = ImGui::GetColorU32( ImGuiCol_PlotHistogram );
                for ( uint32 note = 0; note < static_cast<uint32>( _listNote.size() ); ++note )
                {
                    const RhythmChartEditModel::NoteRow& item = _listNote[note];
                    if ( item._lane != row )
                        continue;
                    if ( item._bLong )
                    {
                        outListSection.emplace_back( static_cast<float64>( item._beat ), static_cast<float64>( item._endBeat ), color, nullptr, isSelected( note ) );
                        _listRowSectionNote.push_back( note );
                    }
                    else
                    {
                        outListKey.emplace_back( static_cast<float64>( item._beat ), isSelected( note ) );
                        _listRowKeyNote.push_back( note );
                    }
                }
            }

            void drawRowGraph( int32 row, const IEditorTimelineTrackSource::RowArea& area ) override
            {
                // 박 선(흐리게)과 마디선(굵게) — 노트를 놓을 격자다
                ImDrawList*   pDrawList = ImGui::GetWindowDrawList();
                const uint32  beatColor = ImGui::GetColorU32( ImGuiCol_TextDisabled, kBeatLineAlpha );
                const int32   firstBeat = MathUtil::roundToInt<int32>( MathUtil::ceil( area._viewBegin ) );
                const int32   lastBeat  = MathUtil::roundToInt<int32>( MathUtil::floor( area._viewEnd ) );
                const float32 halfMark  = ImGui::GetTextLineHeight() * kTapMarkRatio;
                for ( int32 beat = firstBeat; beat <= lastBeat; ++beat )
                {
                    const float32 x = area.computeX( static_cast<float64>( beat ) );
                    pDrawList->AddLine( ImVec2( x, area._top ), ImVec2( x, area._bottom ), beatColor );
                }
                for ( const float32 measureBeat : _listMeasureBeat )
                {
                    const float64 beat     = static_cast<float64>( measureBeat );
                    const bool    bVisible = area._viewBegin <= beat && beat <= area._viewEnd;
                    if ( bVisible == false )
                        continue;
                    const float32 x = area.computeX( beat );
                    pDrawList->AddLine( ImVec2( x, area._top ), ImVec2( x, area._bottom ), ImGui::GetColorU32( ImGuiCol_TextDisabled ), kMeasureLineSize );
                }

                // 시나리오가 박 칸을 눌러 노트를 놓고 노트를 눌러 고르게 자리를 남긴다(자동화가 꺼져 있으면 글을 짓지 않는다).
                if ( EditorAutomationTags::isEnabled() == false )
                    return;
                for ( int32 beat = firstBeat; beat < lastBeat; ++beat )
                {
                    EditorAutomationTags::recordRectFormat( float2{ area.computeX( static_cast<float64>( beat ) ), area._top }, float2{ area.computeX( static_cast<float64>( beat + 1 ) ), area._bottom },
                                                            "rhythmChart.cell.%#.%#", row, beat );
                }
                for ( const uint32 timing : _listRowKeyTiming )
                {
                    const float32 x = area.computeX( static_cast<float64>( _listTiming[timing]._beat ) );
                    EditorAutomationTags::recordRectFormat( float2{ x - halfMark, area._top }, float2{ x + halfMark, area._bottom }, "rhythmChart.timingKey.%#", timing );
                }
                for ( uint32 note = 0; note < static_cast<uint32>( _listNote.size() ); ++note )
                {
                    const RhythmChartEditModel::NoteRow& item = _listNote[note];
                    if ( item._lane != row )
                        continue;
                    if ( item._bLong )
                    {
                        fixed_string<constant::buffer::kMax64> name;
                        formatstring( name, "rhythmChart.note.%#", note );
                        area.recordSectionMarks( static_cast<float64>( item._beat ), static_cast<float64>( item._endBeat ), name.c_str() );
                    }
                    else
                    {
                        const float32 x = area.computeX( static_cast<float64>( item._beat ) );
                        EditorAutomationTags::recordRectFormat( float2{ x - halfMark, area._top }, float2{ x + halfMark, area._bottom }, "rhythmChart.note.%#", note );
                    }
                }
            }

            void onRowPressed( int32 row, const IEditorTimelineTrackSource::Press& press ) override
            {
                if ( isTimingRow( row ) )
                {
                    const bool bTimingKey = 0 <= press._keyIndex && static_cast<size_t>( press._keyIndex ) < _listRowKeyTiming.size();
                    if ( bTimingKey )
                        _pressedTiming = _listRowKeyTiming[static_cast<size_t>( press._keyIndex )];
                    else
                        _placeTiming = TimingPress{ getTimingType( row ), static_cast<float32>( press._time ) };
                    return;
                }
                const bool bKey     = 0 <= press._keyIndex && static_cast<size_t>( press._keyIndex ) < _listRowKeyNote.size();
                const bool bSection = 0 <= press._sectionIndex && static_cast<size_t>( press._sectionIndex ) < _listRowSectionNote.size();
                if ( bKey )
                    _pressedNote = _listRowKeyNote[static_cast<size_t>( press._keyIndex )];
                else if ( bSection )
                    _pressedNote = _listRowSectionNote[static_cast<size_t>( press._sectionIndex )];
                else
                    _place = LanePress{ row, static_cast<float32>( press._time ) };
            }

            void onKeysMoved( float64 delta ) override { _keysDelta = static_cast<float32>( delta ); }
            bool allowsSectionDrag( int32 /*row*/ ) const override { return true; }

            void onSectionMoved( int32 /*row*/, int32 sectionIndex, EditorTimelineDragTarget target, float64 delta ) override
            {
                const bool bSection = 0 <= sectionIndex && static_cast<size_t>( sectionIndex ) < _listRowSectionNote.size();
                if ( bSection == false )
                    return;
                _drag = NoteDrag{ _listRowSectionNote[static_cast<size_t>( sectionIndex )], static_cast<float32>( delta ), target };
            }

            void recordRowMark( int32 row ) const override
            {
                if ( isTimingRow( row ) )
                    EditorAutomationTags::recordFormat( "rhythmChart.timingRow.%#", EnumNameCache::getEnumName( getTimingType( row ) ) );
                else
                    EditorAutomationTags::recordFormat( "rhythmChart.lane.%#", row );
            }
        };

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "rhythm_chart";

        RhythmChartPanel();

        void        shutdown() override { _model.stopPreview(); }
        const utf8* getPanelTitle() const override { return "Rhythm Chart Editor"; }

        /** @brief 연 채보의 노트 수입니다(감시 값 `Editor.RhythmNoteCount`). */
        uint32 getNoteCount() const { return static_cast<uint32>( _model.getNoteRows().size() ); }
        /** @brief 연 채보의 롱노트 수입니다(감시 값 `Editor.RhythmLongNoteCount`). */
        uint32 getLongNoteCount() const { return _model.getLongNoteCount(); }
        /** @brief 고른 노트의 박입니다(감시 값 `Editor.RhythmSelectedBeat`). 고른 노트가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetSelectedBeat( float32& outValue ) const;
        /** @brief 고른 노트의 끝 박입니다(감시 값 `Editor.RhythmSelectedEndBeat` — 탭 노트는 박과 같다). 고른 노트가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetSelectedEndBeat( float32& outValue ) const;

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override;
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdRhythmChart", "NoFileHint" ); }

    private:
        /** @brief 고른 노트입니다. 없거나 사라졌으면 nullptr 입니다(포인터는 다음 편집 명령까지 유효하다). */
        const RhythmChartEditModel::NoteRow* findSelectedNote() const;
        /** @brief 맞춤 걸음(박)입니다. */
        float32 getSnapBeats() const { return 1.0f / static_cast<float32>( _snapDivision ); }
        /** @brief 고른 노트의 값과 롱노트 바꾸기 · 빼기 단추입니다. */
        void drawNoteBar();
        void drawLaneTimeline();
        /** @brief 시간축이 적어 둔 누름 · 끌기를 모델 명령으로 넘깁니다. */
        void applyLaneInput( const LaneTrack& track );
        /** @brief 고른 빠르기 표지의 빼기 단추와 칸(박 · 빠르기 · 정지 길이 · 마디 길이 — 반사 칸 줄)입니다. 고른 표지가 없으면 아무것도 그리지 않는다. */
        void drawTimingBar();
        /** @brief 미리 듣기의 음악 칸과 듣기 · 멈춤 단추입니다. 음악 경로는 보기 상태라 문서에 적지 않는다 — 처음 값은 채보와 같은 줄기의 `*.music.xml` 이다. */
        void drawPreviewBar();

    private:
        RhythmChartEditModel _model;
        EditorTimelineState  _timelineState;       ///< 레인 시간축의 끌기 · 입력 칸 상태
        RhythmChartViewRange _view;                ///< 보이는 박 범위(보기 상태)
        EditorTextFieldDraft _musicDraft;          ///< 음악 경로 칸의 초안
        vector<float32>      _listMeasureBeat;     ///< 보이는 범위의 마디선 박(그릴 때마다 채운다 — 저장 공간을 다시 쓴다)
        string               _previewMusic;        ///< 미리 듣기가 내는 음악(`*.music.xml` 에셋 경로, 보기 상태)
        string               _previewChartPath;    ///< `_previewMusic` 의 처음 값을 정한 채보 경로 — 다른 채보를 열면 다시 정한다
        optional<uint32>     _selectedNote;        ///< 고른 노트. 없으면 비어 있다
        optional<uint32>     _selectedTiming;      ///< 고른 빠르기 표지. 노트와 함께 고르지 않는다
        float64              _previewBeat;         ///< 시간축의 재생 머리(보기 상태). 미리 듣는 동안은 음악이 흐른 자리다
        int32                _snapDivision;        ///< 맞춤 걸음 — 한 박을 나누는 수
        uint8                _bPreviewRefused : 1; ///< 마지막 듣기 요청이 거절됐다(음악을 읽지 못했다 · 오디오가 없다)
    };

    SW_EDITOR_PANEL( RhythmChartPanel, RhythmChartPanel::kPanelID, EditorPanelCategory::Custom, Extension );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorRhythmNoteCount, "Editor.RhythmNoteCount", "Notes of the chart open in the Rhythm Chart Editor window", RhythmChartPanel, &RhythmChartPanel::getNoteCount,
                                   Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorRhythmLongNoteCount, "Editor.RhythmLongNoteCount", "Long notes of the chart open in the Rhythm Chart Editor window", RhythmChartPanel,
                                   &RhythmChartPanel::getLongNoteCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorRhythmSelectedBeat, "Editor.RhythmSelectedBeat", "Beat of the note selected in the Rhythm Chart Editor window", RhythmChartPanel,
                                   &RhythmChartPanel::tryGetSelectedBeat, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorRhythmSelectedEndBeat, "Editor.RhythmSelectedEndBeat", "End beat of the note selected in the Rhythm Chart Editor window", RhythmChartPanel,
                                   &RhythmChartPanel::tryGetSelectedEndBeat, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorRhythmChartValidation, "Editor.RhythmChartValidation", "CatalogValidationState name of the last game-loader check of the Rhythm Chart Editor window",
                                   RhythmChartPanel, &RhythmChartPanel::getValidationState, Simulation );

    RhythmChartPanel::RhythmChartPanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "rhythmChart", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack(), SW_DELEGATE_FUNCTION( CatalogDocument::InteractionDelegate, &EditorWidgets::getEditInteraction ) } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _timelineState{}
        , _view{}
        , _musicDraft{}
        , _listMeasureBeat{}
        , _previewMusic{}
        , _previewChartPath{}
        , _selectedNote{}
        , _selectedTiming{}
        , _previewBeat{ 0.0 }
        , _snapDivision{ kDefaultSnap }
        , _bPreviewRefused{ SW_FALSE }
    {
    }

    const RhythmChartEditModel::NoteRow* RhythmChartPanel::findSelectedNote() const
    {
        const bool bSelected = _selectedNote.has_value() && *_selectedNote < _model.getNoteRows().size();
        return bSelected ? &_model.getNoteRows()[*_selectedNote] : nullptr;
    }

    bool RhythmChartPanel::tryGetSelectedBeat( float32& outValue ) const
    {
        const RhythmChartEditModel::NoteRow* pNote = findSelectedNote();
        if ( pNote == nullptr )
            return false;
        outValue = pNote->_beat;
        return true;
    }

    bool RhythmChartPanel::tryGetSelectedEndBeat( float32& outValue ) const
    {
        const RhythmChartEditModel::NoteRow* pNote = findSelectedNote();
        if ( pNote == nullptr )
            return false;
        outValue = pNote->_endBeat;
        return true;
    }

    void RhythmChartPanel::onDomainDocumentLoaded()
    {
        _model.stopPreview(); // 앞 채보의 음악을 듣던 중이면 멈춘다
        _view        = RhythmChartViewRange{};
        _previewBeat = 0.0;
        _selectedNote.reset();
        _selectedTiming.reset();
    }

    void RhythmChartPanel::drawCatalogList()
    {
        if ( hasFile() == false || _model.isRuntimeLoaded() == false )
            return;
        const RhythmChart& chart = _model.getChart();
        ImGui::TextUnformatted( chart.getTitle().c_str() );
        ImGui::TextDisabled( "%s", chart.getArtist().c_str() );
        ImGui::Separator();
        // `lanes` · `level` · `bpm` 은 데이터 철자라 번역하지 않는다
        ImGui::Text( "lanes %d   level %d   bpm %.0f", chart.getLaneCount(), chart.getLevel(), static_cast<float64>( chart.findBpmAt( 0.0f ) ) );
        ImGui::Text( "%s %u   %s %u", SW_LOCKEY( "EdRhythmChart", "Notes" ), getNoteCount(), SW_LOCKEY( "EdRhythmChart", "LongNotes" ), getLongNoteCount() );
        ImGui::Text( "%s %d   %s %.1f s", SW_LOCKEY( "EdRhythmChart", "Judgments" ), chart.getJudgmentCount(), SW_LOCKEY( "EdRhythmChart", "Length" ), static_cast<float64>( chart.getEndTime() ) );
        ImGui::Separator();

        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdRhythmChart", "Snap" ), SW_LOCKEY( "EdRhythmChart", "SnapTip" ) );
        fixed_string<constant::buffer::kMax16> preview;
        formatstring( preview, "1/%#", _snapDivision );
        EditorChrome::setNextItemWidthColumns( kSnapColumns );
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##rhythmSnap", preview.c_str() ) )
        {
            for ( const int32 division : kArrSnapDivision )
            {
                const ScopedEditorID                   idScope( division );
                fixed_string<constant::buffer::kMax16> label;
                formatstring( label, "1/%#", division );
                if ( EditorWidgets::drawSelectable( { label.c_str(), division == _snapDivision } ) )
                    _snapDivision = division; // 보기만 바꾼다 — 기록하지 않는다
            }
        }
        ImGui::Separator();
        drawPreviewBar();
    }

    void RhythmChartPanel::drawPreviewBar()
    {
        // 다른 채보를 열었으면 음악의 처음 값을 다시 정한다(그 뒤로 친 경로는 그대로 둔다)
        if ( _previewChartPath != getLoadedAssetPath() )
        {
            _previewChartPath = getLoadedAssetPath();
            _previewMusic     = RhythmChartEditModel::makeSiblingMusicPath( _previewChartPath );
            _bPreviewRefused  = SW_FALSE;
        }
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdRhythmChart", "Music" ), SW_LOCKEY( "EdRhythmChart", "MusicTip" ) );
        string entered;
        if ( EditorWidgets::drawCommittedText( "##rhythmMusic", _musicDraft, _previewMusic, entered, EditorWidth::inherit() ) )
            _previewMusic = entered; // 보기만 바꾼다 — 기록하지 않는다
        EditorAutomationTags::record( "rhythmChart.music" );

        const bool bPreviewActive = _model.isPreviewActive();
        const bool bToggle        = EditorWidgets::drawButton( { EditorButtonType::Text, bPreviewActive ? SW_LOCKEY( "EdRhythmChart", "StopListening" ) : SW_LOCKEY( "EdRhythmChart", "Listen" ) } );
        EditorAutomationTags::record( "rhythmChart.listen" );
        if ( bToggle && bPreviewActive )
            _model.stopPreview();
        else if ( bToggle )
            _bPreviewRefused = _model.startPreview( _previewMusic, static_cast<float32>( _previewBeat ) ) ? SW_FALSE : SW_TRUE; // 재생 머리 자리부터 듣는다
        if ( _bPreviewRefused == SW_TRUE )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdRhythmChart", "ListenRefused" ) );
    }

    void RhythmChartPanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        // 편집 명령은 노트 행을 다시 짓는다 — 구역마다 행을 새로 읽고, 명령을 부른 뒤에는 앞서 읽은 행을 쓰지 않는다.
        drawNoteBar();
        drawLaneTimeline();
        drawTimingBar();
    }

    void RhythmChartPanel::drawTimingBar()
    {
        const bool bAlive = _selectedTiming.has_value() && *_selectedTiming < _model.getTimingRows().size();
        if ( bAlive == false )
        {
            _selectedTiming.reset(); // 되돌리기 · 다른 문서로 사라진 표지
            return;
        }
        ImGui::SeparatorText( EnumNameCache::getEnumName( _model.getTimingRows()[*_selectedTiming]._type ) ); // 원소 이름은 데이터 철자다
        const bool bRemove = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdRhythmChart", "RemoveTiming" ) } );
        EditorAutomationTags::record( "rhythmChart.removeTiming" );
        if ( bRemove )
        {
            const bool bRemoved = _model.removeTiming( *_selectedTiming );
            reportEdit( bRemoved );
            if ( bRemoved )
                _selectedTiming.reset(); // 뺀 표지 뒤의 번호가 하나씩 당겨진다
            return;
        }
        const optional<CatalogFieldSource> params = _model.findTimingParams( *_selectedTiming );
        if ( params.has_value() )
            drawFieldRows( "timingValue", params->_element, *params->_pType, params->_pValue );
    }

    void RhythmChartPanel::drawNoteBar()
    {
        if ( findSelectedNote() == nullptr )
            _selectedNote.reset(); // 되돌리기 · 다른 문서로 사라진 노트
        const RhythmChartEditModel::NoteRow* pNote = findSelectedNote();
        const bool                           bLong = pNote != nullptr && pNote->_bLong;
        if ( pNote == nullptr )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdRhythmChart", "PickNoteHint" ) );
        else if ( bLong )
            ImGui::Text( "lane %d   beat %.3f - %.3f", pNote->_lane, static_cast<float64>( pNote->_beat ), static_cast<float64>( pNote->_endBeat ) );
        else
            ImGui::Text( "lane %d   beat %.3f", pNote->_lane, static_cast<float64>( pNote->_beat ) );

        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( pNote == nullptr );
        const bool               bToggleLong   = EditorWidgets::drawButton( { EditorButtonType::Text, bLong ? SW_LOCKEY( "EdRhythmChart", "MakeTap" ) : SW_LOCKEY( "EdRhythmChart", "MakeLong" ) } );
        EditorAutomationTags::record( "rhythmChart.longNote" );
        const bool bRemove = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdRhythmChart", "RemoveNote" ) } );
        EditorAutomationTags::record( "rhythmChart.removeNote" );
        if ( _selectedNote.has_value() == false )
            return;
        if ( bToggleLong )
        {
            reportEdit( _model.setLongNote( *_selectedNote, bLong == false ) );
        }
        else if ( bRemove )
        {
            const bool bRemoved = _model.removeNote( *_selectedNote );
            reportEdit( bRemoved );
            if ( bRemoved )
                _selectedNote.reset(); // 뺀 노트 뒤의 번호가 하나씩 당겨진다
        }
    }

    void RhythmChartPanel::drawLaneTimeline()
    {
        const float64 totalBeats = MathUtil::max( static_cast<float64>( _model.getEndBeat() ) + kTailBeats, RhythmChartViewRange::kDefaultBeats );
        // 미리 듣는 동안 재생 머리는 음악이 흐른 자리다. 보이는 범위를 벗어나면 그 자리가 범위의 처음이 되게 넘긴다(악보 넘기기).
        const optional<float32> heardBeat = _model.updatePreview();
        if ( heardBeat.has_value() )
        {
            _previewBeat          = MathUtil::clamp( static_cast<float64>( *heardBeat ), 0.0, totalBeats );
            const bool bOutOfView = _previewBeat < _view._begin || _previewBeat > _view._end;
            if ( bOutOfView )
                _view.scroll( _previewBeat - _view._begin, totalBeats );
        }
        _model.getChart().fillMeasureLineBeats( static_cast<float32>( _view._end ), _listMeasureBeat );

        EditorTimeline timeline;
        timeline._pID              = "##rhythmLanes";
        timeline._viewBegin        = _view._begin;
        timeline._viewEnd          = _view._end;
        timeline._rangeEnd         = totalBeats;
        timeline._time             = _previewBeat;
        timeline._snap             = static_cast<float64>( getSnapBeats() );
        timeline._labelWidth       = EditorWidth::columns( kLabelColumns );
        timeline._pTimeLabelFormat = "%.2f";
        timeline._pMark            = "rhythmChart.ruler";
        LaneTrack                  track{ _model, _listMeasureBeat, _selectedNote, _selectedTiming };
        const EditorTimelineResult rulerResult = timeline.drawRuler( _timelineState );
        const EditorTimelineResult trackResult = timeline.drawTracks( _timelineState, track );
        for ( const EditorTimelineResult* pResult : { &rulerResult, &trackResult } )
        {
            // 보기만 바꾼다 — 기록하지 않는다
            if ( pResult->_bTimeChanged != SW_FALSE )
                _previewBeat = pResult->_time;
            if ( pResult->_zoomFactor != 1.0f )
                _view.zoom( pResult->_zoomFactor, pResult->_zoomAnchor, totalBeats );
            if ( pResult->_scrollDelta != 0.0 )
                _view.scroll( pResult->_scrollDelta, totalBeats );
        }
        applyLaneInput( track );
    }

    void RhythmChartPanel::applyLaneInput( const LaneTrack& track )
    {
        // 고르기는 보기만 바꾼다 — 기록하지 않는다. 노트와 빠르기 표지는 하나만 고른다(끌어 놓은 키가 어느 쪽인지 고른 것으로 가른다).
        if ( track._pressedNote.has_value() )
        {
            _selectedNote = *track._pressedNote;
            _selectedTiming.reset();
        }
        if ( track._pressedTiming.has_value() )
        {
            _selectedTiming = *track._pressedTiming;
            _selectedNote.reset();
        }
        if ( track._place.has_value() )
        {
            // 맞춘 박에 이미 노트가 있으면(키 옆을 눌렀다) 그 노트를 고른다 — 겹치는 노트는 로더가 거절한다
            const optional<uint32> existing = _model.findNoteAt( track._place->_lane, track._place->_beat );
            const optional<uint32> placed   = existing.has_value() ? existing : _model.addNote( track._place->_lane, track._place->_beat );
            if ( existing.has_value() == false )
                reportEdit( placed.has_value() );
            if ( placed.has_value() )
            {
                _selectedNote = *placed;
                _selectedTiming.reset();
            }
            return;
        }
        if ( track._placeTiming.has_value() )
        {
            const optional<uint32> placed = _model.addTiming( track._placeTiming->_type, track._placeTiming->_beat );
            reportEdit( placed.has_value() );
            if ( placed.has_value() )
            {
                _selectedTiming = *placed;
                _selectedNote.reset();
            }
            return;
        }
        const bool bKeysMoved = track._keysDelta != 0.0f;
        if ( bKeysMoved && _selectedTiming.has_value() )
        {
            reportEdit( _model.moveTiming( *_selectedTiming, track._keysDelta ) );
        }
        else if ( bKeysMoved && _selectedNote.has_value() )
        {
            reportEdit( _model.moveNoteEdge( *_selectedNote, EditorTimelineDragTarget::Keys, track._keysDelta, getSnapBeats() ) );
        }
        else if ( track._drag.has_value() )
        {
            _selectedNote = track._drag->_note;
            _selectedTiming.reset();
            reportEdit( _model.moveNoteEdge( track._drag->_note, track._drag->_target, track._drag->_deltaBeat, getSnapBeats() ) );
        }
    }
} // namespace sw::editor
