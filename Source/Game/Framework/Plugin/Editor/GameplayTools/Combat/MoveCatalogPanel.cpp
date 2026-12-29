/**
 * @file MoveCatalogPanel.cpp
 * @brief 기술 프레임 데이터 창입니다. 기술 카탈로그(`*.moves.xml`)의 기술을 골라 발생 · 지속 · 후딜 막대와 히트박스 · 캔슬 창 구간을 끌고, 히트박스 사각형을 평면 캔버스에서 고칩니다.
 * @details 언리얼은 몽타주의 Notify State 구간으로 판정 창을 끌고, 유니티 UFE 는 Move Editor 의 프레임 막대와 히트박스 상자를 고친다. 이 창이 그 자리다.
 *          문서 · 되돌리기 · 저장 · 검증은 틀(`CatalogDomainPanel`)이, 값과 편집 명령은 `MoveEditModel`(Model/, ImGui 없음)이 든다. 이 파일은 그리기와 끌기 결과를 명령으로 넘기는 일만 한다.
 *          막대 · 손잡이는 놓을 때 한 번 명령을 불러 끌기 한 번이 되돌리기 한 단계다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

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

#include "Game/Framework/Plugin/Editor/GameplayTools/Combat/Model/MoveEditModel.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class MoveCatalogPanel
     * @brief 파일 머리말 참고.
     */
    class MoveCatalogPanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorPanelSize kInitialSize        = EditorPanelSize::ofText( 130.0f, 42.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32         kListColumns        = 28.0f;                                    ///< 기술 목록 폭(글자 칸 수)
        static constexpr float32         kLabelColumns       = 12.0f;                                    ///< 프레임 막대의 이름 열 폭(글자 칸 수)
        static constexpr float64         kViewPadFrames      = 4.0;                                      ///< 막대 오른쪽의 빈 프레임 — 후딜 끝을 늘려 끌 자리
        static constexpr float32         kCanvasLines        = 16.0f;                                    ///< 히트박스 캔버스 높이(줄 수)
        static constexpr float32         kCanvasPadRatio     = 0.25f;                                    ///< 캔버스 가장자리 여유(담는 범위의 긴 변 비)
        static constexpr float32         kCanvasMinExtent    = 1.0f;                                     ///< 히트박스가 점처럼 작아도 보이는 범위의 최소 폭(데이터 단위)
        static constexpr int32           kDamageDecimalCount = 3;                                        ///< 피해 칸이 보이는 소수 자리(칸의 `%.3f`)
        static constexpr float32         kValuePrecision     = 1000.0f;                                  ///< 끌어 놓은 좌표는 이 분의 1 단위로 적는다(끌기가 긴 소수를 남기지 않게)

        /** @brief 프레임 막대에서 구간을 끌어 놓은 결과입니다. 막대를 다 그린 뒤 명령으로 넘긴다(그리는 중에 카탈로그를 다시 읽지 않는다). */
        struct FrameDrag
        {
            int32                    _row{ 0 };
            int32                    _section{ 0 };
            int32                    _frames{ 0 };
            EditorTimelineDragTarget _target{ EditorTimelineDragTarget::Section };
        };

        /** @brief 고른 기술의 프레임 막대 행입니다 — 0 번 행은 발생 · 지속 · 후딜, 그 아래로 히트박스와 캔슬 창이 한 행씩이다(언리얼 Notify State 트랙 꼴). */
        struct FrameTrack final : IEditorTimelineTrackSource
        {
            const MoveFrameData& _move;
            int32&               _selectedHitbox;
            optional<FrameDrag>  _drag{};

            FrameTrack( const MoveFrameData& move, int32& selectedHitbox )
                : _move{ move }
                , _selectedHitbox{ selectedHitbox }
            {
            }

            int32 getHitboxCount() const { return static_cast<int32>( _move._listHitbox.size() ); }
            int32 getRowCount() const override { return 1 + getHitboxCount() + static_cast<int32>( _move._listCancel.size() ); }

            void drawRowLabel( int32 row, float32 /*width*/ ) override
            {
                if ( row == 0 )
                    ImGui::TextUnformatted( SW_LOCKEY( "EdMoveCatalog", "Phases" ) );
                else if ( row <= getHitboxCount() )
                    ImGui::Text( "%s %d", SW_LOCKEY( "EdMoveCatalog", "Hitbox" ), row );
                else
                    ImGui::Text( "%s %d", SW_LOCKEY( "EdMoveCatalog", "Cancel" ), row - getHitboxCount() );
            }

            void collectRow( int32 row, vector<EditorTimelineKey>& /*outListKey*/, vector<EditorTimelineSection>& outListSection ) override
            {
                // 프레임 f 는 시간축의 [f - 1, f) 칸이다(프레임 번호는 1 부터).
                if ( row == 0 )
                {
                    const float64 activeBegin = static_cast<float64>( _move._startup - 1 );
                    const float64 activeEnd   = static_cast<float64>( _move.getLastActiveFrame() );
                    outListSection.emplace_back( 0.0, activeBegin, ImGui::GetColorU32( ImGuiCol_FrameBgHovered ), SW_LOCKEY( "EdMoveCatalog", "Startup" ), false );
                    outListSection.emplace_back( activeBegin, activeEnd, ImGui::GetColorU32( ImGuiCol_PlotHistogram ), SW_LOCKEY( "EdMoveCatalog", "Active" ), false );
                    outListSection.emplace_back( activeEnd, static_cast<float64>( _move.getTotalFrames() ), ImGui::GetColorU32( ImGuiCol_Header ), SW_LOCKEY( "EdMoveCatalog", "Recovery" ), false );
                    return;
                }
                const int32 hitbox = row - 1;
                if ( hitbox < getHitboxCount() )
                {
                    const MoveHitbox& box = _move._listHitbox[static_cast<size_t>( hitbox )];
                    outListSection.emplace_back( static_cast<float64>( box._fromFrame - 1 ), static_cast<float64>( box._toFrame ), ImGui::GetColorU32( ImGuiCol_Header ), nullptr, hitbox == _selectedHitbox );
                    return;
                }
                const MoveCancelWindow& window = _move._listCancel[static_cast<size_t>( hitbox - getHitboxCount() )];
                outListSection.emplace_back( static_cast<float64>( window._fromFrame - 1 ), static_cast<float64>( window._toFrame ), ImGui::GetColorU32( ImGuiCol_Header ), nullptr, false );
            }

            void drawRowGraph( int32 row, const EditorTimelineRowArea& area ) override
            {
                // 시나리오가 경계를 구간 가운데로 끌 수 있게 세 구간의 자리를 남긴다(자동화가 꺼져 있으면 글을 짓지 않는다).
                if ( row != 0 )
                    return;
                const float32 startupEnd = area.computeX( static_cast<float64>( _move._startup - 1 ) );
                const float32 activeEnd  = area.computeX( static_cast<float64>( _move.getLastActiveFrame() ) );
                const float32 totalEnd   = area.computeX( static_cast<float64>( _move.getTotalFrames() ) );
                EditorAutomationTags::recordRect( "moveCatalog.phase.startup", float2{ area._left, area._top }, float2{ startupEnd, area._bottom } );
                EditorAutomationTags::recordRect( "moveCatalog.phase.active", float2{ startupEnd, area._top }, float2{ activeEnd, area._bottom } );
                EditorAutomationTags::recordRect( "moveCatalog.phase.recovery", float2{ activeEnd, area._top }, float2{ totalEnd, area._bottom } );
            }

            void onRowPressed( int32 row, const EditorTimelinePress& /*press*/ ) override
            {
                if ( 0 < row && row <= getHitboxCount() )
                    _selectedHitbox = row - 1; // 보기만 바꾼다 — 기록하지 않는다
            }

            bool allowsSectionDrag( int32 /*row*/ ) const override { return true; }

            void onSectionMoved( int32 row, int32 sectionIndex, EditorTimelineDragTarget target, float64 delta ) override
            {
                _drag = FrameDrag{ row, sectionIndex, MathUtil::roundToInt<int32>( delta ), target };
            }

            void recordRowMark( int32 row ) const override { EditorAutomationTags::recordFormat( "moveCatalog.row.%#", row ); }
        };

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "move_catalog";

        MoveCatalogPanel();

        const utf8* getPanelTitle() const override { return "Move Frame Data"; }

        /** @brief 연 파일의 기술 수입니다(감시 값 `Editor.MoveCatalogMoveCount`). */
        uint32 getMoveCount() const { return _model.getMoveCount(); }
        /** @brief 고른 기술의 지속 프레임 수입니다(감시 값 `Editor.MoveActiveFrames`). 고른 기술이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetActiveFrames( int32& outValue ) const;
        /** @brief 고른 히트박스의 폭입니다(감시 값 `Editor.MoveHitboxWidth`). 고른 히트박스가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetHitboxWidth( float32& outValue ) const;

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override;
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdMoveCatalog", "NoFileHint" ); }

    private:
        /** @brief 고른 기술입니다. 없으면 nullptr 입니다(포인터는 다음 편집 명령까지 유효하다). */
        const MoveFrameData* findSelectedMove() const;
        /** @brief 프레임 막대 0 번 행의 구간 @p section 을 @p target 으로 끌 때 움직이는 경계입니다. 끌 수 없는 자리면 비어 있습니다. */
        static optional<MoveFrameEdge> findPhaseEdge( int32 section, EditorTimelineDragTarget target );
        /** @brief 끈 좌표를 `kValuePrecision` 분의 1 단위로 맞춥니다. */
        static float32 roundValue( float32 value ) { return MathUtil::roundToFraction( value, kValuePrecision ); }

        /** @brief 기술 이름 · 프레임 요약 · 빼기 단추입니다. 기술을 뺐으면 false 입니다(남은 화면을 그리지 않는다). */
        [[nodiscard]] bool drawMoveHeader( uint32 move );
        void               drawFrameTimeline( uint32 move );
        void               applyFrameDrag( uint32 move, const FrameDrag& drag );
        /** @brief 기술의 수 칸입니다. Enter 로 확정한다 — 치는 동안의 값(빈 칸 · 0)을 로더에 넘기지 않는다. */
        void drawFrameValues( uint32 move );
        void drawHitboxCanvas( uint32 move );

    private:
        MoveEditModel          _model;
        EditorTimelineState    _timelineState;  ///< 프레임 막대의 끌기 · 입력 칸 상태
        EditorPlaneCanvasState _canvasState;    ///< 히트박스 캔버스의 끄는 손잡이
        float64                _previewFrame;   ///< 프레임 막대의 재생 머리(보기 상태)
        int32                  _selectedMove;   ///< 고른 기술 번호. 없으면 `constant::invalid_index::kInt32`
        int32                  _selectedHitbox; ///< 고른 히트박스 번호(고른 기술 안)
    };

    SW_EDITOR_PANEL( MoveCatalogPanel, MoveCatalogPanel::kPanelID, EditorPanelCategory::Custom, Extension );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorMoveCatalogMoveCount, "Editor.MoveCatalogMoveCount", "Moves of the file open in the Move Frame Data window", MoveCatalogPanel,
                                   &MoveCatalogPanel::getMoveCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorMoveActiveFrames, "Editor.MoveActiveFrames", "Active frames of the move selected in the Move Frame Data window", MoveCatalogPanel,
                                   &MoveCatalogPanel::tryGetActiveFrames, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorMoveHitboxWidth, "Editor.MoveHitboxWidth", "Width of the hitbox selected in the Move Frame Data window", MoveCatalogPanel,
                                   &MoveCatalogPanel::tryGetHitboxWidth, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorMoveCatalogValidation, "Editor.MoveCatalogValidation", "CatalogValidationState name of the last game-loader check of the Move Frame Data window",
                                   MoveCatalogPanel, &MoveCatalogPanel::getValidationState, Simulation );

    MoveCatalogPanel::MoveCatalogPanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "moveCatalog", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack(), SW_DELEGATE_FUNCTION( CatalogDocument::InteractionDelegate, &EditorWidgets::getEditInteraction ) } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _timelineState{}
        , _canvasState{}
        , _previewFrame{ 0.0 }
        , _selectedMove{ constant::invalid_index::kInt32 }
        , _selectedHitbox{ 0 }
    {
    }

    bool MoveCatalogPanel::tryGetActiveFrames( int32& outValue ) const
    {
        const MoveFrameData* pMove = findSelectedMove();
        if ( pMove == nullptr )
            return false;
        outValue = pMove->_active;
        return true;
    }

    bool MoveCatalogPanel::tryGetHitboxWidth( float32& outValue ) const
    {
        const MoveFrameData* pMove      = findSelectedMove();
        const bool           bHasHitbox = pMove != nullptr && 0 <= _selectedHitbox && static_cast<size_t>( _selectedHitbox ) < pMove->_listHitbox.size();
        if ( bHasHitbox == false )
            return false;
        outValue = pMove->_listHitbox[static_cast<size_t>( _selectedHitbox )]._width;
        return true;
    }

    void MoveCatalogPanel::onDomainDocumentLoaded()
    {
        _selectedMove   = _model.getMoveCount() == 0 ? constant::invalid_index::kInt32 : 0;
        _selectedHitbox = 0;
        _previewFrame   = 0.0;
    }

    const MoveFrameData* MoveCatalogPanel::findSelectedMove() const
    {
        const bool bSelected = 0 <= _selectedMove && static_cast<uint32>( _selectedMove ) < _model.getMoveCount();
        return bSelected ? &_model.getCatalog().getAt( static_cast<size_t>( _selectedMove ) ) : nullptr;
    }

    optional<MoveFrameEdge> MoveCatalogPanel::findPhaseEdge( int32 section, EditorTimelineDragTarget target )
    {
        // 구간 번호는 `FrameTrack::collectRow` 의 순서다: 0 발생 · 1 지속 · 2 후딜. 이웃한 두 구간의 맞닿은 가장자리는 같은 경계다.
        const bool bBegin = target == EditorTimelineDragTarget::SectionBegin;
        const bool bEnd   = target == EditorTimelineDragTarget::SectionEnd;
        if ( section == 0 )
            return bEnd ? optional<MoveFrameEdge>{ MoveFrameEdge::StartupEnd } : nullopt;
        if ( section == 1 )
        {
            if ( bBegin )
                return MoveFrameEdge::StartupEnd;
            return bEnd ? MoveFrameEdge::ActiveEnd : MoveFrameEdge::ActiveSpan;
        }
        if ( bBegin )
            return MoveFrameEdge::ActiveEnd;
        return bEnd ? optional<MoveFrameEdge>{ MoveFrameEdge::RecoveryEnd } : nullopt;
    }

    void MoveCatalogPanel::drawCatalogList()
    {
        const uint32 moveCount = _model.getMoveCount();
        if ( const ScopedEditorChild listScope = EditorWidgets::beginChild( "##moveList", EditorSize{ EditorWidth::inherit(), EditorHeight::fillLeaving( ImGui::GetFrameHeightWithSpacing() ) } ) )
        {
            for ( uint32 move = 0; move < moveCount; ++move )
            {
                const MoveFrameData& data = _model.getCatalog().getAt( move );
                const ScopedEditorID idScope( static_cast<int32>( move ) );
                if ( EditorWidgets::drawSelectable( { data._id.c_str(), _selectedMove == static_cast<int32>( move ) } ) )
                {
                    _selectedMove   = static_cast<int32>( move );
                    _selectedHitbox = 0;
                }
                EditorAutomationTags::recordFormat( "moveCatalog.move.%#", data._id.c_str() ); // 시나리오가 기술을 고른다(editor/move_frame_edit)
            }
        }
        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( hasFile() == false || _model.isRuntimeLoaded() == false );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdMoveCatalog", "AddMove" ) } ) )
        {
            const optional<uint32> added = _model.addMove();
            reportEdit( added.has_value() );
            if ( added.has_value() )
            {
                _selectedMove   = static_cast<int32>( *added );
                _selectedHitbox = 0;
            }
        }
        EditorAutomationTags::record( "moveCatalog.addMove" );
    }

    void MoveCatalogPanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        if ( findSelectedMove() == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdMoveCatalog", "PickMoveHint" ) );
            return;
        }
        // 편집 명령은 카탈로그를 다시 읽어 기술의 주소를 바꾼다 — 구역마다 기술을 번호로 다시 찾고, 명령을 부른 구역은 그 뒤에 값을 읽지 않는다.
        const uint32 move = static_cast<uint32>( _selectedMove );
        if ( drawMoveHeader( move ) == false )
            return;
        drawFrameTimeline( move );
        drawFrameValues( move );
        drawHitboxCanvas( move );
    }

    bool MoveCatalogPanel::drawMoveHeader( uint32 move )
    {
        const MoveFrameSummary summary = _model.computeSummary( move );
        ImGui::TextUnformatted( _model.getCatalog().getAt( move )._id.c_str() );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s %d   %s %+d   %s %+d", SW_LOCKEY( "EdMoveCatalog", "TotalFrames" ), summary._totalFrames, SW_LOCKEY( "EdMoveCatalog", "OnHit" ), summary._hitAdvantage,
                             SW_LOCKEY( "EdMoveCatalog", "OnBlock" ), summary._blockAdvantage );
        const bool bRemove = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdPlugin", "Remove" ) } );
        EditorAutomationTags::record( "moveCatalog.removeMove" );
        if ( bRemove == false )
            return true;
        const bool bRemoved = _model.removeMove( move );
        reportEdit( bRemoved );
        if ( bRemoved )
            onDomainDocumentLoaded(); // 번호가 밀렸다 — 첫 기술을 고른다
        return bRemoved == false;
    }

    void MoveCatalogPanel::drawFrameTimeline( uint32 move )
    {
        const MoveFrameData& data  = _model.getCatalog().getAt( move );
        const float64        total = static_cast<float64>( data.getTotalFrames() );
        EditorTimeline       timeline;
        timeline._pID              = "##moveFrames";
        timeline._viewEnd          = total + kViewPadFrames;
        timeline._rangeEnd         = total;
        timeline._time             = MathUtil::min( _previewFrame, total );
        timeline._snap             = 1.0; // 한 프레임
        timeline._labelWidth       = EditorWidth::columns( kLabelColumns );
        timeline._pTimeLabelFormat = "%.0f";
        timeline._pMark            = "moveCatalog.ruler";
        FrameTrack                  track{ data, _selectedHitbox };
        const EditorTimelineResult  rulerResult = timeline.drawRuler( _timelineState );
        const EditorTimelineResult  trackResult = timeline.drawTracks( _timelineState, track );
        const EditorTimelineResult& result      = rulerResult._bTimeChanged != SW_FALSE ? rulerResult : trackResult;
        if ( result._bTimeChanged != SW_FALSE )
            _previewFrame = result._time; // 보기만 바꾼다 — 기록하지 않는다
        if ( track._drag.has_value() )
            applyFrameDrag( move, *track._drag );
    }

    void MoveCatalogPanel::applyFrameDrag( uint32 move, const FrameDrag& drag )
    {
        if ( drag._row == 0 )
        {
            const optional<MoveFrameEdge> edge = findPhaseEdge( drag._section, drag._target );
            if ( edge.has_value() )
                reportEdit( _model.moveFrameEdge( move, *edge, drag._frames ) );
            return;
        }
        const MoveFrameData& data        = _model.getCatalog().getAt( move );
        const int32          hitboxCount = static_cast<int32>( data._listHitbox.size() );
        const bool           bHitbox     = drag._row <= hitboxCount;
        const uint32         index       = static_cast<uint32>( bHitbox ? drag._row - 1 : drag._row - 1 - hitboxCount );
        int32                fromFrame   = bHitbox ? data._listHitbox[index]._fromFrame : data._listCancel[index]._fromFrame;
        int32                toFrame     = bHitbox ? data._listHitbox[index]._toFrame : data._listCancel[index]._toFrame;
        // 구간을 통째로 끌면 두 끝이, 가장자리를 끌면 그 끝만 움직인다. 시작은 첫 프레임 앞으로, 끝은 시작 앞으로 가지 않는다.
        if ( drag._target != EditorTimelineDragTarget::SectionEnd )
        {
            const int32 shift = MathUtil::max( drag._frames, 1 - fromFrame );
            fromFrame += shift;
            if ( drag._target == EditorTimelineDragTarget::Section )
                toFrame += shift;
            else
                fromFrame = MathUtil::min( fromFrame, toFrame );
        }
        else
        {
            toFrame = MathUtil::max( toFrame + drag._frames, fromFrame );
        }
        reportEdit( bHitbox ? _model.setHitboxFrames( move, index, fromFrame, toFrame ) : _model.setCancelFrames( move, index, fromFrame, toFrame ) );
    }

    void MoveCatalogPanel::drawFrameValues( uint32 move )
    {
        /** @brief 정수 칸 하나(XML 칸 이름 · 지금 값)입니다. 이름표는 데이터 철자라 번역하지 않는다. */
        struct IntegerField
        {
            string _attribute{};
            int32  _value{ 0 };
        };
        const MoveFrameData& data     = _model.getCatalog().getAt( move );
        const IntegerField   arrRow[] = {
            {  XMLFields::getFieldAttributeName( &MoveFrameData::_startup ),   data._startup},
            {   XMLFields::getFieldAttributeName( &MoveFrameData::_active ),    data._active},
            { XMLFields::getFieldAttributeName( &MoveFrameData::_recovery ),  data._recovery},
            {  XMLFields::getFieldAttributeName( &MoveFrameData::_hitstun ),   data._hitstun},
            {XMLFields::getFieldAttributeName( &MoveFrameData::_blockstun ), data._blockstun},
            {  XMLFields::getFieldAttributeName( &MoveFrameData::_hitstop ),   data._hitstop},
        };
        for ( const IntegerField& field : arrRow )
        {
            const ScopedEditorID idScope( field._attribute.c_str() );
            int32                value = field._value;
            EditorWidgets::drawPropertyRowLabel( field._attribute.c_str() );
            const bool bEntered = EditorWidgets::inputInt( SW_WIDGET_ID( "##moveField" ), &value, 1, EditorWidgets::kImGuiDefaultIntStepFast, ImGuiInputTextFlags_EnterReturnsTrue );
            if ( bEntered && value != field._value )
            {
                reportEdit( _model.setMoveInteger( move, field._attribute, value ) );
                return; // 명령이 카탈로그를 다시 읽어 위 값이 낡았다 — 남은 칸은 다음 프레임에 그린다
            }
        }
        float32      damage     = data._damage;
        const string damageName = XMLFields::getFieldAttributeName( &MoveFrameData::_damage );
        EditorWidgets::drawPropertyRowLabel( damageName.c_str() );
        const bool bDamageEntered = EditorWidgets::inputFloat( SW_WIDGET_ID( "##moveDamage" ), &damage, 0.0f, 0.0f, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue );
        if ( bDamageEntered && MoveEditModel::isNewEntry( damage, data._damage, kDamageDecimalCount ) )
            reportEdit( _model.setMoveNumber( move, damageName, damage ) );
    }

    void MoveCatalogPanel::drawHitboxCanvas( uint32 move )
    {
        ImGui::SeparatorText( SW_LOCKEY( "EdMoveCatalog", "Hitbox" ) );
        const MoveFrameData& data        = _model.getCatalog().getAt( move );
        const uint32         hitboxCount = static_cast<uint32>( data._listHitbox.size() );
        if ( hitboxCount == 0 )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdMoveCatalog", "NoHitboxHint" ) );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdMoveCatalog", "AddHitbox" ) } ) )
                reportEdit( _model.addHitbox( move ) );
            EditorAutomationTags::record( "moveCatalog.addHitbox" );
            return;
        }
        _selectedHitbox       = MathUtil::clamp( _selectedHitbox, 0, static_cast<int32>( hitboxCount ) - 1 );
        const uint32 selected = static_cast<uint32>( _selectedHitbox );

        // 보이는 범위는 쓰는 쪽의 발밑(원점)과 모든 히트박스를 담고 가장자리에 여유를 둔다. 좌표는 앞이 +x, 위가 +y 다.
        float2 viewMin{};
        float2 viewMax{};
        for ( const MoveHitbox& box : data._listHitbox )
        {
            viewMin._x = MathUtil::min( viewMin._x, box._x - box._width * 0.5f );
            viewMin._y = MathUtil::min( viewMin._y, box._y - box._height * 0.5f );
            viewMax._x = MathUtil::max( viewMax._x, box._x + box._width * 0.5f );
            viewMax._y = MathUtil::max( viewMax._y, box._y + box._height * 0.5f );
        }
        const float32 pad = MathUtil::max( MathUtil::max( viewMax._x - viewMin._x, viewMax._y - viewMin._y ), kCanvasMinExtent ) * kCanvasPadRatio;
        viewMin           = float2{ viewMin._x - pad, viewMin._y - pad };
        viewMax           = float2{ viewMax._x + pad, viewMax._y + pad };

        const MoveHitbox        box = data._listHitbox[selected]; // 아래 명령이 카탈로그를 다시 읽으므로 사본으로 든다
        const float2            boxMin{ box._x - box._width * 0.5f, box._y - box._height * 0.5f };
        const float2            boxMax{ box._x + box._width * 0.5f, box._y + box._height * 0.5f };
        EditorPlaneHandleResult centerHandle{};
        EditorPlaneHandleResult cornerHandle{};
        {
            EditorPlaneCanvas canvas( "##moveHitboxes", EditorHeight::lines( kCanvasLines ), viewMin, viewMax, _canvasState );
            canvas.drawGrid( "moveCatalog.hitbox" );
            for ( uint32 index = 0; index < hitboxCount; ++index )
            {
                if ( index == selected )
                    continue;
                const MoveHitbox& other = data._listHitbox[index];
                canvas.drawRectangle( float2{ other._x - other._width * 0.5f, other._y - other._height * 0.5f }, float2{ other._x + other._width * 0.5f, other._y + other._height * 0.5f },
                                      ImGui::GetColorU32( ImGuiCol_TextDisabled ) );
            }
            centerHandle = canvas.drawHandle( 0, float2{ box._x, box._y }, true );
            EditorAutomationTags::record( "moveCatalog.hitbox.center" );
            cornerHandle = canvas.drawHandle( 1, boxMax, true );
            EditorAutomationTags::record( "moveCatalog.hitbox.max" );
            // 고른 상자는 손잡이가 놓일 자리를 따라 그린다 — 가운데를 끌면 통째로, 구석을 끌면 맞은편 구석을 둔 채 크기가 바뀐다
            const float2 shift{ centerHandle._position._x - box._x, centerHandle._position._y - box._y };
            canvas.drawRectangle( float2{ boxMin._x + shift._x, boxMin._y + shift._y }, float2{ cornerHandle._position._x + shift._x, cornerHandle._position._y + shift._y },
                                  ImGui::GetColorU32( ImGuiCol_CheckMark ) );
        }

        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdMoveCatalog", "AddHitbox" ) } ) )
        {
            reportEdit( _model.addHitbox( move ) );
            return;
        }
        EditorAutomationTags::record( "moveCatalog.addHitbox" );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdMoveCatalog", "RemoveHitbox" ) } ) )
        {
            reportEdit( _model.removeHitbox( move, selected ) );
            return;
        }
        EditorAutomationTags::record( "moveCatalog.removeHitbox" );

        if ( centerHandle._bReleased )
        {
            reportEdit( _model.setHitboxRectangle( move, selected, float2{ roundValue( centerHandle._position._x ), roundValue( centerHandle._position._y ) }, float2{ box._width, box._height } ) );
        }
        else if ( cornerHandle._bReleased )
        {
            // 맞은편(왼쪽 아래) 구석은 그대로다. 구석을 그 너머로 끌면 크기 0 에서 멈춘다.
            const float2 corner{ MathUtil::max( cornerHandle._position._x, boxMin._x ), MathUtil::max( cornerHandle._position._y, boxMin._y ) };
            reportEdit( _model.setHitboxRectangle( move, selected, float2{ roundValue( ( boxMin._x + corner._x ) * 0.5f ), roundValue( ( boxMin._y + corner._y ) * 0.5f ) },
                                                   float2{ roundValue( corner._x - boxMin._x ), roundValue( corner._y - boxMin._y ) } ) );
        }
    }
} // namespace sw::editor
