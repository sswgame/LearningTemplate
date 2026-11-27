#include "pch.h"

#include "GameFramework/Kits/Genre/Casual/Rhythm/RhythmChart.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/Expected.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "GameFramework/Runtime/Foundation/GameData/GameDataXML.h"
#include "GameFramework/Runtime/Foundation/GameData/XMLCatalogTable.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct RhythmChartInternal
        {

            static bool isNoteBefore( const RhythmNote& lhs, const RhythmNote& rhs )
            {
                if ( lhs._beat != rhs._beat )
                    return lhs._beat < rhs._beat;
                return lhs._lane < rhs._lane;
            }

            static bool isBpmChangeBefore( const RhythmBpmChange& lhs, const RhythmBpmChange& rhs ) { return lhs._beat < rhs._beat; }
            static bool isStopBefore( const RhythmStop& lhs, const RhythmStop& rhs ) { return lhs._beat < rhs._beat; }
            static bool isMeasureChangeBefore( const RhythmMeasureChange& lhs, const RhythmMeasureChange& rhs ) { return lhs._beat < rhs._beat; }

            /** @brief `_beat` 가 @p beat 보다 작은 점의 수를 반환합니다(이분 탐색). */
            static size_t countPointsBeforeBeat( const vector<RhythmTimingPoint>& listPoint, float32 beat )
            {
                const auto found = std::lower_bound( listPoint.begin(), listPoint.end(), beat, []( const RhythmTimingPoint& point, float32 value )
                { return point._beat < value; } );
                return static_cast<size_t>( found - listPoint.begin() );
            }

            /** @brief `_beat` 가 @p beat 이하인 점의 수를 반환합니다(이분 탐색). 그 박에서 시작하는 구간을 고를 때 씁니다. */
            static size_t countPointsUpToBeat( const vector<RhythmTimingPoint>& listPoint, float32 beat )
            {
                const auto found = std::upper_bound( listPoint.begin(), listPoint.end(), beat, []( float32 value, const RhythmTimingPoint& point )
                { return value < point._beat; } );
                return static_cast<size_t>( found - listPoint.begin() );
            }

            /** @brief `_time` 이 @p seconds 이하인 점의 수를 반환합니다(이분 탐색). */
            static size_t countPointsUpToTime( const vector<RhythmTimingPoint>& listPoint, float32 seconds )
            {
                const auto found = std::upper_bound( listPoint.begin(), listPoint.end(), seconds, []( float32 value, const RhythmTimingPoint& point )
                { return value < point._time; } );
                return static_cast<size_t>( found - listPoint.begin() );
            }

            /**
             * @brief `<Note>` 하나를 읽어 @p outListNote 끝에 붙입니다. `endBeat` 를 적지 않으면 탭 노트입니다.
             * @return 필드가 틀렸거나, 레인이 @p laneCount 밖이거나, 끝이 시작보다 앞이면 붙이지 않고 false 입니다(이유는 로그로 남긴다).
             */
            [[nodiscard]] static bool readNote( const XMLNode& node, string_view sourceName, int32 laneCount, vector<RhythmNote>& outListNote )
            {
                // 노트 하나의 판정은 문맥에 적고 바로 낸다. 칸 읽기(XMLFields)는 아직 출처 이름을 받는다.
                ValidationContext context( sourceName );
                RhythmNoteDef     noteDef;
                optional<float32> endBeat;
                const bool        bProperties = XMLFields::readProperties( node, noteDef, sourceName, { "endBeat" } );
                const bool        bEnd        = node.readOptionalAttribute( "endBeat", endBeat, context );
                const bool        bLane       = noteDef._lane < laneCount;
                const bool        bOrder      = endBeat.has_value() == false || *endBeat >= noteDef._beat;
                if ( bLane == false )
                    context.addError( "RhythmChart.InvalidNote", "note at beat %# is on lane %# outside 0..%#", noteDef._beat, noteDef._lane, laneCount - 1 );
                if ( bOrder == false )
                    context.addError( "RhythmChart.InvalidNote", "note at beat %# ends at %# before it starts", noteDef._beat, *endBeat );
                const bool bNote = context.report() && bProperties && bEnd && bLane && bOrder;
                if ( bNote == false )
                    return false;
                RhythmNote note;
                note._lane    = noteDef._lane;
                note._beat    = noteDef._beat;
                note._endBeat = endBeat.has_value() ? *endBeat : noteDef._beat;
                note._bLong   = note._endBeat > note._beat ? SW_TRUE : SW_FALSE;
                outListNote.push_back( note );
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    RhythmChart::RhythmChart()
        : _listNote{}
        , _listTimingPoint{}
        , _listMeasureChange{}
        , _title{}
        , _artist{}
        , _offset{ 0.0f }
        , _baseBpm{ RhythmChartRootDef{}._bpm }
        , _endTime{ 0.0f }
        , _level{ 0 }
        , _laneCount{ 7 }
        , _judgmentCount{ 0 }
    {
        makeTimingPoints( {}, {} );
    }

    bool RhythmChart::loadFromAsset( const AssetID& assetID )
    {
        return GameDataXML::loadFromAsset( *this, &RhythmChart::loadRoot, assetID, "Chart" );
    }

    bool RhythmChart::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return GameDataXML::loadFromDetachedText( *this, &RhythmChart::loadRoot, xmlText, sourceName, "Chart" );
    }

    float32 RhythmChart::convertBeatToSeconds( float32 beat ) const
    {
        const size_t pointCount = RhythmChartInternal::countPointsBeforeBeat( _listTimingPoint, beat );
        if ( pointCount == 0 )
        {
            const RhythmTimingPoint& first = _listTimingPoint.front();
            return first._time + ( beat - first._beat ) * first._secondsPerBeat;
        }
        const RhythmTimingPoint& point = _listTimingPoint[pointCount - 1];
        return point._time + point._stopSeconds + ( beat - point._beat ) * point._secondsPerBeat;
    }

    float32 RhythmChart::convertSecondsToBeat( float32 seconds ) const
    {
        const size_t pointCount = RhythmChartInternal::countPointsUpToTime( _listTimingPoint, seconds );
        if ( pointCount == 0 )
        {
            const RhythmTimingPoint& first = _listTimingPoint.front();
            return first._beat + ( seconds - first._time ) / first._secondsPerBeat;
        }
        const RhythmTimingPoint& point        = _listTimingPoint[pointCount - 1];
        const float32            localSeconds = seconds - point._time;
        if ( localSeconds <= point._stopSeconds )
            return point._beat;
        return point._beat + ( localSeconds - point._stopSeconds ) / point._secondsPerBeat;
    }

    float32 RhythmChart::findBpmAt( float32 beat ) const
    {
        // 변화가 놓인 박은 새 BPM 이다(초 변환은 이어지므로 앞 구간을 써도 같지만 BPM 은 갈린다)
        const size_t             pointCount = RhythmChartInternal::countPointsUpToBeat( _listTimingPoint, beat );
        const RhythmTimingPoint& point      = _listTimingPoint[pointCount == 0 ? 0 : pointCount - 1];
        return 60.0f / point._secondsPerBeat;
    }

    float32 RhythmChart::computeNoteY( float32 noteBeat, float32 currentTime, float32 hiSpeed, RhythmScrollMode mode ) const
    {
        switch ( mode )
        {
            case RhythmScrollMode::ConstantSpeed:
                return ( convertBeatToSeconds( noteBeat ) - currentTime ) * hiSpeed;
            case RhythmScrollMode::FollowBpm:
                return ( noteBeat - convertSecondsToBeat( currentTime ) ) * ( 60.0f / _baseBpm ) * hiSpeed;
        }
        return 0.0f;
    }

    void RhythmChart::fillMeasureLineBeats( float32 endBeat, vector<float32>& outListBeat ) const
    {
        outListBeat.clear();
        float32 beat            = 0.0f;
        float32 beatsPerMeasure = 4.0f;
        size_t  changeIndex     = 0;
        while ( beat <= endBeat )
        {
            while ( changeIndex < _listMeasureChange.size() && _listMeasureChange[changeIndex]._beat <= beat )
            {
                beatsPerMeasure = _listMeasureChange[changeIndex]._beatsPerMeasure;
                ++changeIndex;
            }
            outListBeat.push_back( beat );
            const float32 nextBeat     = beat + beatsPerMeasure;
            const bool    bChangeFirst = changeIndex < _listMeasureChange.size() && _listMeasureChange[changeIndex]._beat < nextBeat;
            beat                       = bChangeFirst ? _listMeasureChange[changeIndex]._beat : nextBeat;
        }
    }

    bool RhythmChart::loadRoot( const XMLCatalogRoot& root, string_view sourceName )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 틀린 원소가 하나라도 있으면 차트를 읽지 못한 것으로 본다(반쪽 차트를 치게 하지 않는다).
        RhythmChartRootDef rootDef;
        bool               bValid = root.readProperties( rootDef, sourceName, { "baseBpm" } );
        _title                    = rootDef._title;
        _artist                   = rootDef._artist;
        _level                    = rootDef._level;
        _laneCount                = rootDef._laneCount;
        _offset                   = rootDef._offset;

        _listMeasureChange.clear();
        _listNote.clear();
        /** 빠르기와 멈춤은 다 읽은 뒤 박자표로 바뀌므로 칸으로 두지 않는다. 함수 안의 형식이라 이 클래스의 비공개를 볼 수 있다. */
        struct RhythmElementReader
        {
            RhythmChart&            _chart;
            vector<RhythmBpmChange> _listBpmChange;
            vector<RhythmStop>      _listStop;

            bool loadMeasure( const XMLNode& node, string_view sourceName ) { return GameDataXML::readInto( node, sourceName, _chart._listMeasureChange ); }
            bool loadNote( const XMLNode& node, string_view sourceName ) { return RhythmChartInternal::readNote( node, sourceName, _chart._laneCount, _chart._listNote ); }
        };
        using Element                          = XMLCatalogElement<RhythmElementReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&RhythmElementReader::_listBpmChange>( "Bpm" ).uncounted(),
            Element::of<&RhythmElementReader::_listStop>( "Stop" ).uncounted(),
            Element::of<&RhythmElementReader::loadMeasure>( "Measure" ).uncounted(),
            Element::of<&RhythmElementReader::loadNote>( "Note" ).uncounted(),
        };
        RhythmElementReader reader{ *this, {}, {} };
        bValid                                  = XMLCatalogReadResult::readInDocumentOrder( reader, root, sourceName, kArrElement ).isClean() && bValid;
        vector<RhythmBpmChange>&  listBpmChange = reader._listBpmChange;
        const vector<RhythmStop>& listStop      = reader._listStop;
        // `<Bpm>` 이 없으면 루트의 bpm 하나가 처음부터 끝까지의 빠르기다.
        if ( listBpmChange.empty() )
        {
            RhythmBpmChange change;
            change._bpm = rootDef._bpm;
            listBpmChange.push_back( change );
        }
        makeTimingPoints( listBpmChange, listStop );
        // 스크롤 기준 BPM 은 적지 않으면 0 박의 BPM 이다(곡의 첫 빠르기를 기준으로 흐른다).
        ValidationContext context( sourceName );
        optional<float32> baseBpm;
        const bool        bBaseBpm = root.readOptionalAttribute( "baseBpm", baseBpm, context ) && ( baseBpm.has_value() == false || *baseBpm >= 1.0f );
        if ( bBaseBpm == false )
        {
            context.addError( "RhythmChart.InvalidBaseBpm", "<Chart baseBpm=\"%#\"> needs a number of 1 or more", root.getAttributeText( "baseBpm" ) );
            bValid = false;
        }
        (void)context.report(); // 아래 노트 겹침 검사는 아직 출처 이름으로 바로 로그한다 — 기준 BPM 판정을 그 앞에서 낸다
        _baseBpm = baseBpm.has_value() ? *baseBpm : findBpmAt( 0.0f );
        VectorUtil::stableSort( _listMeasureChange, &RhythmChartInternal::isMeasureChangeBefore );

        VectorUtil::stableSort( _listNote, &RhythmChartInternal::isNoteBefore );

        // 같은 레인에서 앞 노트(롱노트면 그 끝)와 겹치는 노트는 칠 수 없다.
        vector<float32> listLaneFreeBeat;
        listLaneFreeBeat.resize( static_cast<size_t>( _laneCount ), -1.0e30f );
        vector<RhythmNote> listKeptNote;
        listKeptNote.reserve( _listNote.size() );
        _judgmentCount = 0;
        _endTime       = _offset;
        for ( RhythmNote& note : _listNote )
        {
            float32& freeBeat = listLaneFreeBeat[static_cast<size_t>( note._lane )];
            if ( note._beat <= freeBeat )
            {
                SW_LOG_ERROR_ID( "RhythmChart.NoteOverlap", "%#: note at beat %# on lane %# overlaps the previous note", sourceName, note._beat, note._lane );
                bValid = false;
                continue;
            }
            freeBeat      = note._endBeat;
            note._time    = convertBeatToSeconds( note._beat );
            note._endTime = convertBeatToSeconds( note._endBeat );
            _endTime      = MathUtil::max( _endTime, note._endTime );
            _judgmentCount += note._bLong == SW_TRUE ? 2 : 1;
            listKeptNote.push_back( note );
        }
        _listNote.swap( listKeptNote );
        if ( _listNote.empty() )
            SW_LOG_ERROR_ID( "RhythmChart.NoNotes", "%#: chart has no playable notes", sourceName );
        return bValid && _listNote.empty() == false;
    }

    void RhythmChart::makeTimingPoints( const vector<RhythmBpmChange>& listBpmChange, const vector<RhythmStop>& listStop )
    {
        vector<RhythmBpmChange> listSortedBpm = listBpmChange;
        VectorUtil::stableSort( listSortedBpm, &RhythmChartInternal::isBpmChangeBefore );
        vector<RhythmStop> listSortedStop = listStop;
        VectorUtil::stableSort( listSortedStop, &RhythmChartInternal::isStopBefore );

        // 박 0 의 BPM 은 박 0 이하의 마지막 변화이고, 없으면 첫 변화이다.
        float32 bpm = listSortedBpm.empty() ? RhythmChartRootDef{}._bpm : listSortedBpm.front()._bpm;
        _listTimingPoint.clear();
        RhythmTimingPoint first;
        first._beat = 0.0f;
        first._time = _offset;
        _listTimingPoint.push_back( first );

        size_t bpmIndex  = 0;
        size_t stopIndex = 0;
        while ( true )
        {
            RhythmTimingPoint& point = _listTimingPoint.back();
            while ( bpmIndex < listSortedBpm.size() && listSortedBpm[bpmIndex]._beat <= point._beat )
            {
                bpm = listSortedBpm[bpmIndex]._bpm;
                ++bpmIndex;
            }
            while ( stopIndex < listSortedStop.size() && listSortedStop[stopIndex]._beat <= point._beat )
            {
                point._stopSeconds += listSortedStop[stopIndex]._seconds;
                ++stopIndex;
            }
            point._secondsPerBeat = 60.0f / bpm;

            const bool bHasBpm  = bpmIndex < listSortedBpm.size();
            const bool bHasStop = stopIndex < listSortedStop.size();
            if ( bHasBpm == false && bHasStop == false )
                break;
            float32 nextBeat = bHasBpm ? listSortedBpm[bpmIndex]._beat : listSortedStop[stopIndex]._beat;
            if ( bHasStop )
                nextBeat = MathUtil::min( nextBeat, listSortedStop[stopIndex]._beat );

            RhythmTimingPoint next;
            next._beat = nextBeat;
            next._time = point._time + point._stopSeconds + ( nextBeat - point._beat ) * point._secondsPerBeat;
            _listTimingPoint.push_back( next );
        }
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<RhythmChart>::acquire`). 접미사(`.chart.xml`)로 가르는 종류라 타입 있는 참조(`AssetRef`)가 가리킬 수 있다. */
    SW_MODULE_SHARED_ASSET_CACHE( RhythmChart, RhythmChart, SW_KIT_API, RhythmChart::kAssetType.withLoader( AssetTypeLoader::of<RhythmChart>( MemoryTag::Game ) ) );
} // namespace sw
