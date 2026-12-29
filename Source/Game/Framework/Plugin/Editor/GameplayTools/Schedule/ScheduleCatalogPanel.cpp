/**
 * @file ScheduleCatalogPanel.cpp
 * @brief NPC 일정 편집 창입니다. 일정 카탈로그(`*.schedules.xml`)의 NPC · 아키타입 · 행사를 골라 하루 시간축에서 루틴의 칸을 끌고, 장소를 평면 지도에서 옮깁니다.
 * @details 플레이 중 계획을 읽기만 하는 일정 디버그 창(`ScheduleDebugPanel`)의 저작 쪽이다 — 언리얼 Smart Object · StateTree 에디터가 자리와 일과를 고치는 자리다.
 *          문서 · 되돌리기 · 저장 · 검증은 틀(`CatalogDomainPanel`)이, 행과 편집 명령은 `ScheduleEditModel`(Model/, ImGui 없음)이 든다. 이 파일은 그리기와 끌기 결과를 명령으로 넘기는 일만 한다.
 *          칸 · 장소는 놓을 때 한 번 명령을 불러 끌기 한 번이 되돌리기 한 단계다.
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
#include "Editor/Shell/Widget/EditorPlaneCanvas.h"
#include "Editor/Shell/Widget/EditorTimeline.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Schedule/Model/ScheduleDebugViewModel.h"
#include "Game/Framework/Plugin/Editor/GameplayTools/Schedule/Model/ScheduleEditModel.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class ScheduleCatalogPanel
     * @brief 파일 머리말 참고.
     */
    class ScheduleCatalogPanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize        = EditorTextExtent::ofText( 130.0f, 42.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32          kListColumns        = 28.0f;                                     ///< 주인 목록 폭(글자 칸 수)
        static constexpr float32          kLabelColumns       = 14.0f;                                     ///< 시간축의 루틴 이름 열 폭(글자 칸 수)
        static constexpr float32          kRoutineLines       = 1.5f;                                      ///< 루틴 행 높이(글자 줄)
        static constexpr float32          kMapLines           = 14.0f;                                     ///< 장소 지도 높이(줄 수)
        static constexpr float32          kMapPadRatio        = 0.25f;                                     ///< 지도 가장자리 여유(담는 범위의 긴 변 비)
        static constexpr int32            kRadiusDecimalCount = 2;                                         ///< 반경 칸이 보이는 소수 자리(칸의 `%.2f`)
        static constexpr float32          kMapMinExtent       = 4.0f;                                      ///< 장소가 하나뿐이어도 보이는 범위의 최소 폭(m)
        static constexpr float32          kPlaceTextWidth     = 24.0f;                                     ///< 활동 · 장소 · 반경 칸의 폭(글자 칸 수)

        /** @brief 시간축에서 칸을 끌어 놓은 결과입니다. 시간축을 다 그린 뒤 명령으로 넘긴다(그리는 중에 행을 다시 짓지 않는다). */
        struct BlockDrag
        {
            ScheduleEditModel::BlockRef _block{};
            int32                       _minutes{ 0 };
            EditorTimelineDragTarget    _target{ EditorTimelineDragTarget::Section };
        };

        /** @brief 고른 주인의 하루 시간축 행입니다 — 루틴마다 한 행이고 칸이 구간이다. 자정을 넘는 칸은 저녁 쪽과 새벽 쪽 두 구간으로 그린다. */
        struct DayTrack final : IEditorTimelineTrackSource
        {
            /** @brief 구간 하나가 그리는 칸과, 자정을 넘는 칸이면 그 새벽 쪽인지입니다. */
            struct SectionBlock
            {
                uint32 _block{ 0 };
                bool   _bTail{ false };
            };

            const ScheduleEditModel::OwnerRow&     _owner;
            optional<ScheduleEditModel::BlockRef>& _selectedBlock;
            uint32&                                _selectedRoutine;
            uint32                                 _ownerIndex;
            optional<BlockDrag>                    _drag{};

            DayTrack( const ScheduleEditModel::OwnerRow& owner, uint32 ownerIndex, optional<ScheduleEditModel::BlockRef>& selectedBlock, uint32& selectedRoutine )
                : _owner{ owner }
                , _selectedBlock{ selectedBlock }
                , _selectedRoutine{ selectedRoutine }
                , _ownerIndex{ ownerIndex }
            {
            }

            const vector<ScheduleEditModel::BlockRow>& getBlocks( int32 row ) const { return _owner._listRoutine[static_cast<size_t>( row )]._listBlock; }

            /** @brief 행 @p row 의 구간 @p sectionIndex(`collectRow` 순서)가 그리는 칸입니다. 없으면 비어 있습니다. */
            optional<SectionBlock> findSectionBlock( int32 row, int32 sectionIndex ) const
            {
                const vector<ScheduleEditModel::BlockRow>& listBlock = getBlocks( row );
                int32                                      section   = 0;
                for ( uint32 block = 0; block < static_cast<uint32>( listBlock.size() ); ++block )
                {
                    if ( section == sectionIndex )
                        return SectionBlock{ block, false };
                    ++section;
                    if ( listBlock[block]._bOvernight == false )
                        continue;
                    if ( section == sectionIndex )
                        return SectionBlock{ block, true };
                    ++section;
                }
                return nullopt;
            }

            bool isSelected( int32 row, uint32 block ) const
            {
                return _selectedBlock.has_value() && _selectedBlock->_owner == _ownerIndex && _selectedBlock->_routine == static_cast<uint32>( row ) && _selectedBlock->_block == block;
            }

            int32   getRowCount() const override { return static_cast<int32>( _owner._listRoutine.size() ); }
            float32 getRowHeightLines( int32 /*row*/ ) const override { return kRoutineLines; }

            void drawRowLabel( int32 row, float32 width ) override
            {
                EditorWidgets::drawClampedLabel( _owner._listRoutine[static_cast<size_t>( row )]._id, EditorWidth::measured( width ), 1 );
            }

            void collectRow( int32 row, vector<EditorTimelineKey>& /*outListKey*/, vector<EditorTimelineSection>& outListSection ) override
            {
                const vector<ScheduleEditModel::BlockRow>& listBlock = getBlocks( row );
                const uint32                               color     = ImGui::GetColorU32( ImGuiCol_Header );
                const float64                              dayEnd    = static_cast<float64>( constant::time::kMinutesPerDay );
                for ( uint32 block = 0; block < static_cast<uint32>( listBlock.size() ); ++block )
                {
                    const ScheduleEditModel::BlockRow& item      = listBlock[block];
                    const bool                         bSelected = isSelected( row, block );
                    outListSection.emplace_back( static_cast<float64>( item._startMinute ), item._bOvernight ? dayEnd : static_cast<float64>( item._endMinute ), color, item._activity.c_str(),
                                                 bSelected );
                    if ( item._bOvernight )
                        outListSection.emplace_back( 0.0, static_cast<float64>( item._endMinute ), color, item._activity.c_str(), bSelected );
                }
            }

            void drawRowGraph( int32 row, const IEditorTimelineTrackSource::RowArea& area ) override
            {
                // 시나리오가 칸의 가장자리를 잡고 끌 수 있게 칸마다 자리를 남긴다(자정을 넘는 칸은 저녁 쪽).
                if ( EditorAutomationTags::isEnabled() == false )
                    return;
                const vector<ScheduleEditModel::BlockRow>& listBlock = getBlocks( row );
                for ( uint32 block = 0; block < static_cast<uint32>( listBlock.size() ); ++block )
                {
                    const ScheduleEditModel::BlockRow&     item = listBlock[block];
                    const float64                          end  = item._bOvernight ? static_cast<float64>( constant::time::kMinutesPerDay ) : static_cast<float64>( item._endMinute );
                    fixed_string<constant::buffer::kMax64> name;
                    formatstring( name, "scheduleCatalog.block.%#.%#", row, block );
                    area.recordSectionMarks( static_cast<float64>( item._startMinute ), end, name.c_str() );
                }
            }

            void onRowPressed( int32 row, const IEditorTimelineTrackSource::Press& press ) override
            {
                // 보기만 바꾼다 — 기록하지 않는다
                _selectedRoutine                          = static_cast<uint32>( row );
                const optional<SectionBlock> sectionBlock = findSectionBlock( row, press._sectionIndex );
                if ( sectionBlock.has_value() )
                    _selectedBlock = ScheduleEditModel::BlockRef{ _ownerIndex, static_cast<uint32>( row ), sectionBlock->_block };
            }

            bool allowsSectionDrag( int32 /*row*/ ) const override { return true; }

            void onSectionMoved( int32 row, int32 sectionIndex, EditorTimelineDragTarget target, float64 delta ) override
            {
                const optional<SectionBlock> sectionBlock = findSectionBlock( row, sectionIndex );
                if ( sectionBlock.has_value() == false )
                    return;
                // 자정을 넘는 칸은 저녁 쪽의 시작과 새벽 쪽의 끝만 끈다. 그 밖의 칸은 가장자리가 그 끝을, 안쪽이 칸을 통째로 옮긴다.
                if ( getBlocks( row )[sectionBlock->_block]._bOvernight )
                {
                    const bool bHeadStart = sectionBlock->_bTail == false && target == EditorTimelineDragTarget::SectionBegin;
                    const bool bTailEnd   = sectionBlock->_bTail && target == EditorTimelineDragTarget::SectionEnd;
                    if ( bHeadStart == false && bTailEnd == false )
                        return;
                }
                _drag = BlockDrag{
                    ScheduleEditModel::BlockRef{ _ownerIndex, static_cast<uint32>( row ), sectionBlock->_block },
                    MathUtil::roundToInt<int32>( delta ), target
                };
            }

            void        recordRowMark( int32 row ) const override { EditorAutomationTags::recordFormat( "scheduleCatalog.row.%#", row ); }
            const utf8* findRowEmptyHint( int32 /*row*/ ) const override { return SW_LOCKEY( "EdScheduleCatalog", "EmptyRoutine" ); }
        };

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "schedule_catalog";

        ScheduleCatalogPanel();

        const utf8* getPanelTitle() const override { return "NPC Schedule Editor"; }

        /** @brief 고른 주인의 시간축 칸 수입니다(감시 값 `Editor.ScheduleCatalogBlockCount`). 고른 주인이 없으면 0 입니다. */
        uint32 getBlockCount() const;
        /** @brief 고른 칸의 시작 시각(그날의 분)입니다(감시 값 `Editor.ScheduleCatalogBlockStart`). 고른 칸이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetBlockStart( int32& outValue ) const;
        /** @brief 고른 칸의 끝 시각(그날의 분)입니다(감시 값 `Editor.ScheduleCatalogBlockEnd`). 고른 칸이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetBlockEnd( int32& outValue ) const;
        /** @brief 고른 장소의 월드 X 입니다(감시 값 `Editor.ScheduleCatalogPlaceX`). 장소가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetPlaceX( float32& outValue ) const;

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override;
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdScheduleCatalog", "NoFileHint" ); }

    private:
        /** @brief 고른 주인입니다. 없으면 nullptr 입니다(포인터는 다음 편집 명령까지 유효하다). */
        const ScheduleEditModel::OwnerRow* findSelectedOwner() const;
        void                               drawDayTimeline( uint32 owner );
        /** @brief 고른 칸의 시각 · 활동 · 장소와 칸 더하기 · 빼기입니다. */
        void drawBlockDetail( uint32 owner );
        /** @brief 장소 지도(손잡이로 옮긴다)와 고른 장소의 반경 칸입니다. */
        void drawPlaceMap();

    private:
        ScheduleEditModel                     _model;
        EditorTimelineState                   _timelineState;   ///< 하루 시간축의 끌기 · 입력 칸 상태
        EditorPlaneCanvas::State              _mapState;        ///< 장소 지도의 끄는 손잡이
        optional<ScheduleEditModel::BlockRef> _selectedBlock;   ///< 고른 칸. 없으면 비어 있다
        float64                               _previewMinute;   ///< 시간축의 재생 머리(보기 상태)
        int32                                 _selectedOwner;   ///< 고른 주인 번호. 없으면 `constant::invalid_index::kInt32`
        uint32                                _selectedRoutine; ///< 칸을 더할 루틴(고른 주인 안)
        uint32                                _selectedPlace;   ///< 고른 장소 번호
    };

    SW_EDITOR_PANEL( ScheduleCatalogPanel, ScheduleCatalogPanel::kPanelID, EditorPanelCategory::Custom, Extension );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorScheduleCatalogBlockCount, "Editor.ScheduleCatalogBlockCount", "Timed blocks of the owner selected in the NPC Schedule Editor window", ScheduleCatalogPanel,
                                   &ScheduleCatalogPanel::getBlockCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorScheduleCatalogBlockStart, "Editor.ScheduleCatalogBlockStart", "Start minute of the block selected in the NPC Schedule Editor window", ScheduleCatalogPanel,
                                   &ScheduleCatalogPanel::tryGetBlockStart, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorScheduleCatalogBlockEnd, "Editor.ScheduleCatalogBlockEnd", "End minute of the block selected in the NPC Schedule Editor window", ScheduleCatalogPanel,
                                   &ScheduleCatalogPanel::tryGetBlockEnd, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorScheduleCatalogPlaceX, "Editor.ScheduleCatalogPlaceX", "World X of the place selected in the NPC Schedule Editor window", ScheduleCatalogPanel,
                                   &ScheduleCatalogPanel::tryGetPlaceX, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorScheduleCatalogValidation, "Editor.ScheduleCatalogValidation", "CatalogValidationState name of the last game-loader check of the NPC Schedule Editor window",
                                   ScheduleCatalogPanel, &ScheduleCatalogPanel::getValidationState, Simulation );

    ScheduleCatalogPanel::ScheduleCatalogPanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "scheduleCatalog", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack(), SW_DELEGATE_FUNCTION( CatalogDocument::InteractionDelegate, &EditorWidgets::getEditInteraction ) } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _timelineState{}
        , _mapState{}
        , _selectedBlock{}
        , _previewMinute{ 0.0 }
        , _selectedOwner{ constant::invalid_index::kInt32 }
        , _selectedRoutine{ 0 }
        , _selectedPlace{ 0 }
    {
    }

    uint32 ScheduleCatalogPanel::getBlockCount() const
    {
        const ScheduleEditModel::OwnerRow* pOwner = findSelectedOwner();
        uint32                             count  = 0;
        if ( pOwner == nullptr )
            return count;
        for ( const ScheduleEditModel::OwnerRow::RoutineRow& routine : pOwner->_listRoutine )
        {
            count += static_cast<uint32>( routine._listBlock.size() );
        }
        return count;
    }

    bool ScheduleCatalogPanel::tryGetBlockStart( int32& outValue ) const
    {
        const ScheduleEditModel::BlockRow* pBlock = _selectedBlock.has_value() ? _model.findBlock( *_selectedBlock ) : nullptr;
        if ( pBlock == nullptr )
            return false;
        outValue = pBlock->_startMinute;
        return true;
    }

    bool ScheduleCatalogPanel::tryGetBlockEnd( int32& outValue ) const
    {
        const ScheduleEditModel::BlockRow* pBlock = _selectedBlock.has_value() ? _model.findBlock( *_selectedBlock ) : nullptr;
        if ( pBlock == nullptr )
            return false;
        outValue = pBlock->_endMinute;
        return true;
    }

    bool ScheduleCatalogPanel::tryGetPlaceX( float32& outValue ) const
    {
        if ( _selectedPlace >= _model.getPlaceRows().size() )
            return false;
        outValue = _model.getPlaceRows()[_selectedPlace]._position._x;
        return true;
    }

    void ScheduleCatalogPanel::onDomainDocumentLoaded()
    {
        _selectedOwner   = _model.getOwnerRows().empty() ? constant::invalid_index::kInt32 : 0;
        _selectedRoutine = 0;
        _selectedPlace   = 0;
        _previewMinute   = 0.0;
        _selectedBlock.reset();
    }

    const ScheduleEditModel::OwnerRow* ScheduleCatalogPanel::findSelectedOwner() const
    {
        const bool bSelected = 0 <= _selectedOwner && static_cast<size_t>( _selectedOwner ) < _model.getOwnerRows().size();
        return bSelected ? &_model.getOwnerRows()[static_cast<size_t>( _selectedOwner )] : nullptr;
    }

    void ScheduleCatalogPanel::drawCatalogList()
    {
        const vector<ScheduleEditModel::OwnerRow>& listOwner = _model.getOwnerRows();
        for ( int32 owner = 0; owner < static_cast<int32>( listOwner.size() ); ++owner )
        {
            const ScheduleEditModel::OwnerRow& row = listOwner[static_cast<size_t>( owner )];
            const ScopedEditorID               idScope( owner );
            // 종류는 원소 이름(데이터 철자)이라 번역하지 않는다
            ImGui::TextDisabled( "%s", EnumNameCache::getEnumName( row._type ) );
            ImGui::SameLine();
            if ( EditorWidgets::drawSelectable( { row._id.c_str(), _selectedOwner == owner } ) && _selectedOwner != owner )
            {
                _selectedOwner   = owner;
                _selectedRoutine = 0;
                _selectedBlock.reset();
            }
            EditorAutomationTags::recordFormat( "scheduleCatalog.owner.%#", row._id ); // 시나리오가 주인을 고른다(editor/schedule_edit)
        }
    }

    void ScheduleCatalogPanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        // 편집 명령은 행을 다시 지어 주소를 바꾼다 — 구역마다 주인을 번호로 다시 찾고, 명령을 부른 구역은 그 뒤에 행을 읽지 않는다.
        if ( findSelectedOwner() == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdScheduleCatalog", "PickOwnerHint" ) );
        }
        else
        {
            const uint32 owner = static_cast<uint32>( _selectedOwner );
            drawDayTimeline( owner );
            drawBlockDetail( owner );
        }
        drawPlaceMap();
    }

    void ScheduleCatalogPanel::drawDayTimeline( uint32 owner )
    {
        static constexpr EditorTimeline::Scale kClockScale{ &ScheduleTimelineRows::formatClockTick, ScheduleTimelineRows::kArrClockTickStep,
                                                            static_cast<uint32>( SW_COUNT_OF( ScheduleTimelineRows::kArrClockTickStep ) ) };
        const ScheduleEditModel::OwnerRow&     row = _model.getOwnerRows()[owner];
        ImGui::TextUnformatted( row._id.c_str() );
        EditorTimeline timeline;
        timeline._pID        = "##scheduleDayEdit";
        timeline._viewEnd    = static_cast<float64>( constant::time::kMinutesPerDay );
        timeline._rangeEnd   = static_cast<float64>( constant::time::kMinutesPerDay );
        timeline._time       = _previewMinute;
        timeline._snap       = static_cast<float64>( ScheduleEditModel::kSnapMinutes );
        timeline._labelWidth = EditorWidth::columns( kLabelColumns );
        timeline._pScale     = &kClockScale;
        timeline._pMark      = "scheduleCatalog.ruler";
        DayTrack                    track{ row, owner, _selectedBlock, _selectedRoutine };
        const EditorTimelineResult  rulerResult = timeline.drawRuler( _timelineState );
        const EditorTimelineResult  trackResult = timeline.drawTracks( _timelineState, track );
        const EditorTimelineResult& result      = rulerResult._bTimeChanged != SW_FALSE ? rulerResult : trackResult;
        if ( result._bTimeChanged != SW_FALSE )
            _previewMinute = result._time; // 보기만 바꾼다 — 기록하지 않는다
        if ( track._drag.has_value() )
            reportEdit( _model.moveBlockEdge( track._drag->_block, track._drag->_target, track._drag->_minutes ) );
    }

    void ScheduleCatalogPanel::drawBlockDetail( uint32 owner )
    {
        const ScheduleEditModel::OwnerRow& row = _model.getOwnerRows()[owner];
        if ( row._listRoutine.empty() )
            return; // 칸을 담을 루틴이 없다 — 루틴은 카탈로그 편집기에서 더한다
        _selectedRoutine = MathUtil::min( _selectedRoutine, static_cast<uint32>( row._listRoutine.size() ) - 1 );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdScheduleCatalog", "AddBlock" ) } ) )
        {
            reportEdit( _model.addBlock( owner, _selectedRoutine ) );
            return;
        }
        EditorAutomationTags::record( "scheduleCatalog.addBlock" );

        const ScheduleEditModel::BlockRow* pBlock = _selectedBlock.has_value() ? _model.findBlock( *_selectedBlock ) : nullptr;
        if ( pBlock == nullptr )
        {
            _selectedBlock.reset(); // 되돌리기 · 다른 문서로 사라진 칸
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdScheduleCatalog", "PickBlockHint" ) );
            return;
        }
        const ScheduleEditModel::BlockRef block = *_selectedBlock;
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdScheduleCatalog", "RemoveBlock" ) } ) )
        {
            const bool bRemoved = _model.removeBlock( block );
            reportEdit( bRemoved );
            if ( bRemoved )
                _selectedBlock.reset();
            return;
        }
        EditorAutomationTags::record( "scheduleCatalog.removeBlock" );
        ImGui::Text( "%s - %s", ScheduleTimelineRows::formatClock( pBlock->_startMinute ).c_str(), ScheduleTimelineRows::formatClock( pBlock->_endMinute ).c_str() );

        // 이름표는 데이터의 속성 이름이라 번역하지 않는다. 활동은 Enter 로 확정한다 — 치는 동안의 이름을 로더에 넘기지 않는다.
        string activity = pBlock->_activity;
        EditorWidgets::drawPropertyRowLabel( XMLFields::getFieldAttributeName( &ScheduleBlockDef::_activity ).c_str() );
        EditorChrome::setNextItemWidthColumns( kPlaceTextWidth );
        const bool bActivityEntered = EditorWidgets::inputText( SW_WIDGET_ID( "##scheduleActivity" ), activity, ImGuiInputTextFlags_EnterReturnsTrue );
        EditorAutomationTags::record( "scheduleCatalog.activity" );
        if ( bActivityEntered && activity != pBlock->_activity )
        {
            reportEdit( _model.setBlockActivity( block, activity ) );
            return;
        }

        const utf8* pNoPlace = SW_LOCKEY( "EdScheduleCatalog", "NoPlace" );
        EditorWidgets::drawPropertyRowLabel( XMLFields::getFieldAttributeName( &ScheduleBlockDef::_place ).c_str() );
        EditorChrome::setNextItemWidthColumns( kPlaceTextWidth );
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##schedulePlace", pBlock->_place.empty() ? pNoPlace : pBlock->_place.c_str() ) )
        {
            optional<string> picked;
            if ( EditorWidgets::drawSelectable( { pNoPlace, pBlock->_place.empty() } ) )
                picked = string{};
            const vector<ScheduleEditModel::PlaceRow>& listPlace = _model.getPlaceRows();
            for ( int32 place = 0; place < static_cast<int32>( listPlace.size() ); ++place )
            {
                const string&        id = listPlace[static_cast<size_t>( place )]._id;
                const ScopedEditorID idScope( place );
                if ( EditorWidgets::drawSelectable( { id.c_str(), id == pBlock->_place } ) )
                    picked = id;
            }
            if ( picked.has_value() )
                reportEdit( _model.setBlockPlace( block, *picked ) );
        }
    }

    void ScheduleCatalogPanel::drawPlaceMap()
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdScheduleCatalog", "Places" ) );
        const vector<ScheduleEditModel::PlaceRow>& listPlace = _model.getPlaceRows();
        if ( listPlace.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdScheduleCatalog", "NoPlaceHint" ) );
            return;
        }
        _selectedPlace = MathUtil::min( _selectedPlace, static_cast<uint32>( listPlace.size() ) - 1 );

        // 지도는 지면(월드 X 가 가로, Z 가 세로)이고 모든 장소와 그 반경을 담는다.
        float2 viewMin{ listPlace.front()._position._x, listPlace.front()._position._z };
        float2 viewMax = viewMin;
        for ( const ScheduleEditModel::PlaceRow& place : listPlace )
        {
            viewMin._x = MathUtil::min( viewMin._x, place._position._x - place._radius );
            viewMin._y = MathUtil::min( viewMin._y, place._position._z - place._radius );
            viewMax._x = MathUtil::max( viewMax._x, place._position._x + place._radius );
            viewMax._y = MathUtil::max( viewMax._y, place._position._z + place._radius );
        }
        const float32 pad = MathUtil::max( MathUtil::max( viewMax._x - viewMin._x, viewMax._y - viewMin._y ), kMapMinExtent ) * kMapPadRatio;
        viewMin           = float2{ viewMin._x - pad, viewMin._y - pad };
        viewMax           = float2{ viewMax._x + pad, viewMax._y + pad };

        optional<uint32> movedPlace;
        float2           movedPosition{};
        {
            EditorPlaneCanvas canvas( "##schedulePlaces", EditorHeight::lines( kMapLines ), viewMin, viewMax, _mapState );
            canvas.drawGrid( "scheduleCatalog.map" );
            for ( uint32 place = 0; place < static_cast<uint32>( listPlace.size() ); ++place )
            {
                const ScheduleEditModel::PlaceRow&    row    = listPlace[place];
                const EditorPlaneCanvas::HandleResult handle = canvas.drawHandle( static_cast<int32>( place ), float2{ row._position._x, row._position._z }, place == _selectedPlace );
                EditorAutomationTags::recordFormat( "scheduleCatalog.place.%#", row._id ); // 시나리오가 장소를 끈다(editor/schedule_edit)
                EditorWidgets::drawTooltip( row._id.c_str() );
                if ( handle._bPressed )
                    _selectedPlace = place; // 보기만 바꾼다 — 기록하지 않는다
                if ( row._radius > 0.0f )
                    canvas.drawCircle( handle._position, row._radius, ImGui::GetColorU32( place == _selectedPlace ? ImGuiCol_CheckMark : ImGuiCol_TextDisabled ) );
                if ( handle._bReleased )
                {
                    movedPlace    = place;
                    movedPosition = handle._position;
                }
            }
        }
        if ( movedPlace.has_value() )
        {
            reportEdit( _model.setPlacePosition( *movedPlace, movedPosition._x, movedPosition._y ) );
            return;
        }

        const ScheduleEditModel::PlaceRow& selected = listPlace[_selectedPlace];
        ImGui::Text( "%s  (%.2f, %.2f)", selected._id.c_str(), static_cast<float64>( selected._position._x ), static_cast<float64>( selected._position._z ) );
        float32 radius = selected._radius;
        EditorWidgets::drawPropertyRowLabel( XMLFields::getFieldAttributeName( &SchedulePlaceDef::_radius ).c_str() );
        EditorChrome::setNextItemWidthColumns( kPlaceTextWidth );
        const bool bRadiusEntered = EditorWidgets::inputFloat( SW_WIDGET_ID( "##schedulePlaceRadius" ), &radius, 0.0f, 0.0f, "%.2f", ImGuiInputTextFlags_EnterReturnsTrue );
        if ( bRadiusEntered && ScheduleEditModel::isNewEntry( radius, selected._radius, kRadiusDecimalCount ) )
            reportEdit( _model.setPlaceRadius( _selectedPlace, radius ) );
    }
} // namespace sw::editor
