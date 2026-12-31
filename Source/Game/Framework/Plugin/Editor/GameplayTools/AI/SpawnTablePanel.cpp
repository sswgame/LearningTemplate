/**
 * @file SpawnTablePanel.cpp
 * @brief 스폰 표 편집 창입니다. 스폰 표(`*.spawns.xml`)의 예산이 쌓이는 빠르기를 시간축에 그래프로 보고, 곡선의 키와 항목이 나오기 시작하는 시각을 그 위에서 끕니다.
 * @details L4D 감독 식 페이싱을 언리얼 커브 에디터 · Sequencer 처럼 한 축에서 맞추는 자리다. 간격 방식(`pacing="Interval"`)은 예산을 쓰지 않아 그래프 행이 없다.
 *          문서 · 되돌리기 · 저장 · 검증은 틀(`CatalogDomainPanel`)이, 편집 명령은 `SpawnTableEditModel`(Model/, ImGui 없음)이 든다. 옮기기는 놓을 때 한 번 명령을 불러 한 번이 되돌리기 한 단계다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Editor/Panels/Asset/Catalog/CatalogDomainPanel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorTimeline.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/AI/Model/SpawnTableEditModel.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class SpawnTablePanel
     * @brief 파일 머리말 참고.
     */
    class SpawnTablePanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize  = EditorTextExtent::ofText( 130.0f, 42.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32          kListColumns  = 28.0f;                                     ///< 항목 목록 폭(글자 칸 수)
        static constexpr float32          kLabelColumns = 16.0f;                                     ///< 시간축의 이름 열 폭(글자 칸 수)
        static constexpr float32          kGraphLines   = 5.0f;                                      ///< 예산 그래프 행의 높이(글자 줄)
        static constexpr float32          kGraphSize    = 2.0f;                                      ///< 예산 그래프 선의 굵기
        static constexpr int32            kGraphSamples = 64;                                        ///< 예산 그래프를 그리는 선분 수
        static constexpr float64          kTimeSnap     = 1.0;                                       ///< 시간축의 맞춤 걸음(초)
        static constexpr int32            kMarkCells    = 10;                                        ///< 시나리오 표시가 보이는 시간축을 나누는 칸 수
        static constexpr float32          kKeyMarkRatio = 0.25f;                                     ///< 키 표시의 반 폭(글자 줄 높이 비 — 키 마름모 크기쯤)

        /**
         * @brief 시간축 행입니다 — 예산 방식이면 첫 행이 예산 그래프와 곡선의 키이고, 그 아래로 항목마다 한 행(나올 수 있는 구간)이다. 끌기는 적어 두고 다 그린 뒤 창이 명령으로 넘긴다
         *        (그리는 중에 행을 다시 짓지 않는다).
         */
        struct SpawnTrack final : IEditorTimelineTrackSource
        {
            const SpawnTableEditModel& _model;
            optional<uint32>&          _selectedKey;
            uint32&                    _selectedEntry;
            float64                    _viewEnd;
            int32                      _graphRowCount; ///< 예산 그래프 행의 수(0 · 1)
            optional<uint32>           _draggedEntry{};
            float32                    _entryDelta{ 0.0f };
            float32                    _keyDelta{ 0.0f }; ///< 고른 키를 끌어 놓았다(0 이면 없다)

            SpawnTrack( const SpawnTableEditModel& model, optional<uint32>& selectedKey, uint32& selectedEntry, float64 viewEnd )
                : _model{ model }
                , _selectedKey{ selectedKey }
                , _selectedEntry{ selectedEntry }
                , _viewEnd{ viewEnd }
                , _graphRowCount{ model.getTable().getPacing() == SpawnPacing::Budget ? 1 : 0 }
            {
            }

            bool   isGraphRow( int32 row ) const { return row < _graphRowCount; }
            uint32 getEntryIndex( int32 row ) const { return static_cast<uint32>( row - _graphRowCount ); }

            int32   getRowCount() const override { return _graphRowCount + static_cast<int32>( _model.getEntryElements().size() ); }
            float32 getRowHeightLines( int32 row ) const override { return isGraphRow( row ) ? kGraphLines : 1.0f; }

            void drawRowLabel( int32 row, float32 width ) override
            {
                const utf8* pLabel = isGraphRow( row ) ? SW_LOCKEY( "EdSpawnTable", "BudgetRate" ) : _model.getTable().getEntries()[getEntryIndex( row )]._id.c_str();
                EditorWidgets::drawClampedLabel( pLabel, EditorWidth::measured( width ), 1 );
            }

            void collectRow( int32 row, vector<EditorTimelineKey>& outListKey, vector<EditorTimelineSection>& outListSection ) override
            {
                if ( isGraphRow( row ) )
                {
                    const vector<FloatCurveKey>& listKey = _model.getTable().getCurve()._listKey;
                    for ( uint32 key = 0; key < static_cast<uint32>( listKey.size() ); ++key )
                    {
                        outListKey.emplace_back( static_cast<float64>( listKey[key]._time ), _selectedKey.has_value() && *_selectedKey == key );
                    }
                    return;
                }
                const uint32 entry = getEntryIndex( row );
                outListSection.emplace_back( static_cast<float64>( _model.getTable().getEntries()[entry]._minTime.toSecondsFloat32() ), _viewEnd, ImGui::GetColorU32( ImGuiCol_Header ), nullptr,
                                             _selectedEntry == entry );
            }

            void drawRowGraph( int32 row, const IEditorTimelineTrackSource::RowArea& area ) override
            {
                if ( isGraphRow( row ) )
                    drawBudgetGraph( area );
                // 시나리오가 시간축의 칸으로 키 · 시작 시각을 끌게 자리를 남긴다(자동화가 꺼져 있으면 글을 짓지 않는다)
                if ( EditorAutomationTags::isEnabled() == false )
                    return;
                const float64 cellSpan = _viewEnd / static_cast<float64>( kMarkCells );
                for ( int32 cell = 0; cell < kMarkCells; ++cell )
                {
                    const float64 begin = static_cast<float64>( cell ) * cellSpan;
                    EditorAutomationTags::recordRectFormat( float2{ area.computeX( begin ), area._top }, float2{ area.computeX( begin + cellSpan ), area._bottom }, "spawnTable.cell.%#.%#", row, cell );
                }
                if ( isGraphRow( row ) == false )
                {
                    const SpawnEntryDef&                   entry = _model.getTable().getEntries()[getEntryIndex( row )];
                    fixed_string<constant::buffer::kMax64> name;
                    formatstring( name, "spawnTable.entry.%#", getEntryIndex( row ) );
                    area.recordSectionMarks( static_cast<float64>( entry._minTime.toSecondsFloat32() ), _viewEnd, name.c_str() );
                    return;
                }
                const float32                halfMark = ImGui::GetTextLineHeight() * kKeyMarkRatio;
                const vector<FloatCurveKey>& listKey  = _model.getTable().getCurve()._listKey;
                for ( uint32 key = 0; key < static_cast<uint32>( listKey.size() ); ++key )
                {
                    const float32 x = area.computeX( static_cast<float64>( listKey[key]._time ) );
                    EditorAutomationTags::recordRectFormat( float2{ x - halfMark, area._top }, float2{ x + halfMark, area._bottom }, "spawnTable.key.%#", key );
                }
            }

            /** @brief 예산이 쌓이는 빠르기를 그립니다. 행 높이가 보이는 범위의 가장 빠른 값이다(0 이 바닥). */
            void drawBudgetGraph( const IEditorTimelineTrackSource::RowArea& area ) const
            {
                float32 maxRate = 0.0f;
                for ( int32 sample = 0; sample <= kGraphSamples; ++sample )
                {
                    maxRate = MathUtil::max( maxRate, _model.computeBudgetRate( computeSampleTime( sample ) ) );
                }
                if ( maxRate <= 0.0f )
                    return; // 예산이 쌓이지 않는 표
                const uint32 color = ImGui::GetColorU32( ImGuiCol_PlotLines );
                ImVec2       previous{};
                for ( int32 sample = 0; sample <= kGraphSamples; ++sample )
                {
                    const float32 time  = computeSampleTime( sample );
                    const float32 ratio = _model.computeBudgetRate( time ) / maxRate;
                    const ImVec2  point{ area.computeX( static_cast<float64>( time ) ), area._bottom - ( area._bottom - area._top ) * ratio };
                    if ( sample > 0 )
                        ImGui::GetWindowDrawList()->AddLine( previous, point, color, kGraphSize );
                    previous = point;
                }
            }

            float32 computeSampleTime( int32 sample ) const { return static_cast<float32>( _viewEnd ) * static_cast<float32>( sample ) / static_cast<float32>( kGraphSamples ); }

            void onRowPressed( int32 row, const IEditorTimelineTrackSource::Press& press ) override
            {
                // 보기만 바꾼다 — 기록하지 않는다
                if ( isGraphRow( row ) == false )
                    _selectedEntry = getEntryIndex( row );
                else if ( press._keyIndex >= 0 )
                    _selectedKey = static_cast<uint32>( press._keyIndex );
            }

            void onKeysMoved( float64 delta ) override { _keyDelta = static_cast<float32>( delta ); }
            bool allowsSectionDrag( int32 row ) const override { return isGraphRow( row ) == false; }

            void onSectionMoved( int32 row, int32 /*sectionIndex*/, EditorTimelineDragTarget target, float64 delta ) override
            {
                if ( target == EditorTimelineDragTarget::SectionEnd )
                    return; // 끝나는 시각은 데이터에 없다
                _draggedEntry = getEntryIndex( row );
                _entryDelta   = static_cast<float32>( delta );
            }

            void recordRowMark( int32 row ) const override { EditorAutomationTags::recordFormat( "spawnTable.row.%#", row ); }
        };

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "spawn_table";

        SpawnTablePanel();

        /** @brief 연 표의 항목 수입니다(감시 값 `Editor.SpawnTableEntryCount`). */
        uint32 getEntryCount() const { return static_cast<uint32>( _model.getEntryElements().size() ); }
        /** @brief 고른 항목이 나오기 시작하는 시각(초)입니다(감시 값 `Editor.SpawnTableEntryStart`). 항목이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetEntryStart( float32& outValue ) const;
        /** @brief 예산 곡선 마지막 키의 시각(초)입니다(감시 값 `Editor.SpawnTableLastKeyTime`). 곡선이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetLastKeyTime( float32& outValue ) const;

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override;
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdSpawnTable", "NoFileHint" ); }

    private:
        void drawTimeline();

    private:
        SpawnTableEditModel _model;
        EditorTimelineState _timelineState; ///< 시간축의 끌기 · 입력 칸 상태
        optional<uint32>    _selectedKey;   ///< 고른 곡선 키. 없으면 비어 있다
        float64             _previewTime;   ///< 시간축의 재생 머리(보기 상태, 초)
        uint32              _selectedEntry; ///< 고른 항목의 번호
    };

    SW_EDITOR_PANEL( SpawnTablePanel, "Spawn Table Editor", "Edits which characters spawn, how often and under which conditions", EditorPanelCategory::Gameplay, 1000, SW_EDITOR_ICON_NAME( "Table" ) );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSpawnTableEntryCount, "Editor.SpawnTableEntryCount", "Entries of the table open in the Spawn Table Editor window", SpawnTablePanel, &SpawnTablePanel::getEntryCount,
                                   Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSpawnTableEntryStart, "Editor.SpawnTableEntryStart", "Earliest spawn time (s) of the entry selected in the Spawn Table Editor window", SpawnTablePanel,
                                   &SpawnTablePanel::tryGetEntryStart, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSpawnTableLastKeyTime, "Editor.SpawnTableLastKeyTime", "Time (s) of the last budget curve key in the Spawn Table Editor window", SpawnTablePanel,
                                   &SpawnTablePanel::tryGetLastKeyTime, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorSpawnTableValidation, "Editor.SpawnTableValidation", "CatalogValidationState name of the last game-loader check of the Spawn Table Editor window", SpawnTablePanel,
                                   &SpawnTablePanel::getValidationState, Simulation );

    SpawnTablePanel::SpawnTablePanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "spawnTable", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack() } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _timelineState{}
        , _selectedKey{}
        , _previewTime{ 0.0 }
        , _selectedEntry{ 0 }
    {
    }

    bool SpawnTablePanel::tryGetEntryStart( float32& outValue ) const
    {
        if ( _selectedEntry >= getEntryCount() )
            return false;
        outValue = _model.getTable().getEntries()[_selectedEntry]._minTime.toSecondsFloat32();
        return true;
    }

    bool SpawnTablePanel::tryGetLastKeyTime( float32& outValue ) const
    {
        if ( _model.getKeyElements().empty() )
            return false;
        outValue = _model.getTable().getCurve()._listKey.back()._time;
        return true;
    }

    void SpawnTablePanel::onDomainDocumentLoaded()
    {
        _selectedEntry = 0;
        _previewTime   = 0.0;
        _selectedKey.reset();
    }

    void SpawnTablePanel::drawCatalogList()
    {
        for ( uint32 entry = 0; entry < getEntryCount(); ++entry )
        {
            const hashed_string& id = _model.getTable().getEntries()[entry]._id;
            const ScopedEditorID idScope( static_cast<int32>( entry ) );
            if ( EditorWidgets::drawSelectable( { id.c_str(), _selectedEntry == entry } ) )
                _selectedEntry = entry;
            EditorAutomationTags::recordFormat( "spawnTable.item.%#", id.c_str() ); // 시나리오가 항목을 고른다(editor/spawn_table_edit)
        }
    }

    void SpawnTablePanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        drawTimeline();
        // 시간축의 명령은 표를 다시 읽는다 — 아래 구역은 번호로 다시 찾는다
        if ( _selectedEntry < getEntryCount() )
        {
            const SpawnEntryDef& entry = _model.getTable().getEntries()[_selectedEntry];
            ImGui::SeparatorText( entry._id.c_str() );
            drawFieldRows( "entry", _model.getEntryElements()[_selectedEntry], *SpawnEntryDef::StaticType(), &entry );
        }
        else
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdSpawnTable", "NoEntryHint" ) );
        }
        if ( _selectedKey.has_value() && *_selectedKey < _model.getKeyElements().size() )
        {
            ImGui::SeparatorText( SW_LOCKEY( "EdSpawnTable", "CurveKey" ) );
            drawFieldRows( "key", _model.getKeyElements()[*_selectedKey], *FloatCurveKey::StaticType(), &_model.getTable().getCurve()._listKey[*_selectedKey] );
        }
        ImGui::SeparatorText( SW_LOCKEY( "EdSpawnTable", "Table" ) );
        const SpawnTableRootParams params = _model.makeRootParams();
        drawFieldRows( "table", _model.getDocument().getParsed().getRootIndex(), *SpawnTableRootParams::StaticType(), &params );
    }

    void SpawnTablePanel::drawTimeline()
    {
        const float64  viewEnd  = static_cast<float64>( _model.computeViewEnd() );
        const float64  headTime = MathUtil::min( _previewTime, viewEnd ); // 편집 · 되돌리기로 축이 짧아졌을 수 있다
        EditorTimeline timeline;
        timeline._pID              = "##spawnTableTime";
        timeline._viewEnd          = viewEnd;
        timeline._rangeEnd         = viewEnd;
        timeline._time             = headTime;
        timeline._snap             = kTimeSnap;
        timeline._labelWidth       = EditorWidth::columns( kLabelColumns );
        timeline._pTimeLabelFormat = "%.0f s";
        timeline._pMark            = "spawnTable.ruler";
        SpawnTrack                  track{ _model, _selectedKey, _selectedEntry, viewEnd };
        const EditorTimelineResult  rulerResult = timeline.drawRuler( _timelineState );
        const EditorTimelineResult  trackResult = timeline.drawTracks( _timelineState, track );
        const EditorTimelineResult& result      = rulerResult._bTimeChanged != SW_FALSE ? rulerResult : trackResult;
        if ( result._bTimeChanged != SW_FALSE )
            _previewTime = result._time; // 보기만 바꾼다 — 기록하지 않는다. 표는 늘 통째로 보인다(확대 · 이동 요청은 받지 않는다)

        const bool bKeyMoved = track._keyDelta != 0.0f && _selectedKey.has_value();
        if ( bKeyMoved )
        {
            const bool bMoved = _model.moveCurveKey( *_selectedKey, track._keyDelta );
            reportEdit( bMoved );
            if ( bMoved )
                _selectedKey.reset(); // 다른 키를 넘어가면 번호가 바뀐다
        }
        else if ( track._draggedEntry.has_value() )
        {
            reportEdit( _model.moveEntryStart( *track._draggedEntry, track._entryDelta ) );
        }
        if ( _model.getTable().getPacing() == SpawnPacing::Budget )
            ImGui::TextDisabled( "%s %.2f", SW_LOCKEY( "EdSpawnTable", "RateAtHead" ), static_cast<float64>( _model.computeBudgetRate( static_cast<float32>( headTime ) ) ) );
        else
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdSpawnTable", "IntervalHint" ) );
    }
} // namespace sw::editor
