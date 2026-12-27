#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/Rhythm/Editor/Model/RhythmChartEditModel.h"

#include "Core/Math/MathUtil.h"

namespace sw::editor
{
    namespace
    {
        struct RhythmChartEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 로더(`RhythmChart::loadRoot`, `RhythmNoteDef` 의 PROPERTY 이름)가 읽는 철자다.
            static constexpr const utf8* kNoteElement      = "Note";
            static constexpr const utf8* kLaneAttribute    = "lane";
            static constexpr const utf8* kBeatAttribute    = "beat";
            static constexpr const utf8* kEndBeatAttribute = "endBeat";

            /** @brief 두 박을 같은 자리로 보는 차이입니다 — 셋잇단(1/3 박)처럼 float 로 딱 떨어지지 않는 맞춤 걸음의 오차보다 크고 가장 잔 걸음(1/8 박)보다 훨씬 작다. */
            static constexpr float32 kBeatTolerance = MathUtil::kCoarseEpsilon;

            /** @brief 노트 @p note 가 박 @p beat 를 차지하면 true 입니다(롱노트는 끝 박까지 — 로더가 끝 박에서 시작하는 노트를 겹친다고 본다). */
            static bool isCovering( const RhythmNoteRow& note, float32 beat ) { return note._beat - kBeatTolerance <= beat && beat <= note._endBeat + kBeatTolerance; }
        };
    } // namespace

    void RhythmChartViewRange::zoom( float32 factor, float32 anchor, float64 totalBeats )
    {
        const float64 ratio   = static_cast<float64>( anchor );
        const float64 span    = _end - _begin;
        const float64 pivot   = _begin + span * ratio;
        const float64 newSpan = MathUtil::clamp( span * static_cast<float64>( factor ), kMinBeats, MathUtil::max( totalBeats, kMinBeats ) );
        _begin                = pivot - newSpan * ratio;
        _end                  = _begin + newSpan;
        scroll( 0.0, totalBeats ); // 범위 안으로 되돌린다
    }

    void RhythmChartViewRange::scroll( float64 deltaBeats, float64 totalBeats )
    {
        const float64 span = _end - _begin;
        _begin             = MathUtil::clamp( _begin + deltaBeats, 0.0, MathUtil::max( totalBeats - span, 0.0 ) );
        _end               = _begin + span;
    }

    RhythmChartEditModel::RhythmChartEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogDomainEditModel{ stack, RhythmChart::kAssetType, std::move( readInteraction ) }
        , _chart{}
        , _listNote{}
    {
    }

    bool RhythmChartEditModel::loadRuntime( string_view text )
    {
        return _chart.loadFromDetachedText( text, getSession().getTypeLabel() );
    }

    void RhythmChartEditModel::rebuildRows()
    {
        using Internal = RhythmChartEditModelInternal;
        _listNote.clear();
        if ( isRuntimeLoaded() == false )
            return;
        const CatalogXMLText& parsed = getDocument().getParsed();
        vector<int32>         listElement;
        collectChildren( parsed.getRootIndex(), Internal::kNoteElement, listElement );
        _listNote.reserve( listElement.size() );
        for ( const int32 element : listElement )
        {
            const CatalogXMLElement& note = parsed.getElement( element );
            const optional<float32>  lane = findNumber( note, Internal::kLaneAttribute );
            const optional<float32>  beat = findNumber( note, Internal::kBeatAttribute );
            if ( lane.has_value() == false || beat.has_value() == false )
                continue; // 로더가 읽은 문서라 두 칸은 있다(둘 다 Required) — 없으면 그 원소를 행으로 보이지 않는다
            const optional<float32> endBeat = findNumber( note, Internal::kEndBeatAttribute );
            RhythmNoteRow           row;
            row._beat    = *beat;
            row._endBeat = endBeat.has_value() ? *endBeat : *beat;
            row._lane    = MathUtil::roundToInt<int32>( *lane );
            row._element = element;
            row._bLong   = row._endBeat > row._beat;
            _listNote.push_back( row );
        }
    }

    uint32 RhythmChartEditModel::getLongNoteCount() const
    {
        uint32 count = 0;
        for ( const RhythmNoteRow& note : _listNote )
        {
            if ( note._bLong )
                ++count;
        }
        return count;
    }

    float32 RhythmChartEditModel::getEndBeat() const
    {
        float32 endBeat = 0.0f;
        for ( const RhythmNoteRow& note : _listNote )
        {
            endBeat = MathUtil::max( endBeat, note._endBeat );
        }
        return endBeat;
    }

    optional<uint32> RhythmChartEditModel::findNoteAt( int32 lane, float32 beat ) const
    {
        for ( uint32 note = 0; note < static_cast<uint32>( _listNote.size() ); ++note )
        {
            if ( _listNote[note]._lane == lane && RhythmChartEditModelInternal::isCovering( _listNote[note], beat ) )
                return note;
        }
        return nullopt;
    }

    optional<uint32> RhythmChartEditModel::addNote( int32 lane, float32 beat )
    {
        using Internal      = RhythmChartEditModelInternal;
        const bool bInChart = 0 <= lane && lane < getLaneCount() && beat >= 0.0f;
        if ( bInChart == false || findNoteAt( lane, beat ).has_value() )
            return nullopt;
        if ( addElement( getDocument().getParsed().getRootIndex(), Internal::kNoteElement, { makeInteger( Internal::kLaneAttribute, lane ), makeNumber( Internal::kBeatAttribute, beat ) } ) == false )
            return nullopt;
        // 새 노트는 문서의 마지막 `<Note>` 다
        return _listNote.empty() ? nullopt : optional<uint32>{ static_cast<uint32>( _listNote.size() ) - 1 };
    }

    bool RhythmChartEditModel::removeNote( uint32 note )
    {
        return note < _listNote.size() && removeElement( _listNote[note]._element );
    }

    bool RhythmChartEditModel::moveNoteEdge( uint32 note, RhythmNoteEdge edge, float32 deltaBeat, float32 minLengthBeats )
    {
        using Internal = RhythmChartEditModelInternal;
        if ( note >= _listNote.size() )
            return false;
        const RhythmNoteRow& row     = _listNote[note];
        float32              beat    = row._beat;
        float32              endBeat = row._endBeat;
        switch ( edge )
        {
            case RhythmNoteEdge::Start:
            {
                if ( row._bLong )
                    beat = clampDrag( beat, deltaBeat, 0.0f, endBeat - minLengthBeats );
                break;
            }
            case RhythmNoteEdge::End:
            {
                if ( row._bLong )
                    endBeat = clampDrag( endBeat, deltaBeat, beat + minLengthBeats, MathUtil::kMaxFloat ); // 채보에는 끝이 없다
                break;
            }
            case RhythmNoteEdge::Span:
            {
                const float32 shift = MathUtil::max( deltaBeat, -beat );
                beat += shift;
                endBeat += shift;
                break;
            }
        }
        // 바뀐 칸만 적는다 — 탭 노트에 `endBeat` 를 굳히지 않는다. `beat` 와 같은 `endBeat` 를 적어 둔 탭 노트는 두 칸이 함께 간다(남으면 끝이 시작보다 앞이라 로더가 거절한다).
        const bool                     bHasEndBeat = getDocument().getParsed().getElement( row._element ).findAttributeValue( Internal::kEndBeatAttribute ) != nullptr;
        vector<CatalogXMLNewAttribute> listAttribute;
        if ( beat != row._beat )
            listAttribute.push_back( makeNumber( Internal::kBeatAttribute, beat ) );
        if ( bHasEndBeat && endBeat != row._endBeat )
            listAttribute.push_back( makeNumber( Internal::kEndBeatAttribute, endBeat ) );
        return listAttribute.empty() == false && setAttributes( row._element, listAttribute );
    }

    bool RhythmChartEditModel::setLongNote( uint32 note, bool bLong )
    {
        using Internal = RhythmChartEditModelInternal;
        if ( note >= _listNote.size() || _listNote[note]._bLong == bLong )
            return false;
        const RhythmNoteRow& row = _listNote[note];
        if ( bLong )
            return setAttributes( row._element, { makeNumber( Internal::kEndBeatAttribute, row._beat + kNewLongNoteBeats ) } );
        return removeAttribute( row._element, Internal::kEndBeatAttribute );
    }
} // namespace sw::editor
