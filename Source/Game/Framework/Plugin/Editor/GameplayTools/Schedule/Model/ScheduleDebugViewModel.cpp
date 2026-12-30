#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Schedule/Model/ScheduleDebugViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/IScheduleDebugText.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulation.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        /** @struct ScheduleDebugViewModelInternal @brief 이 .cpp 만 쓰는 함수입니다. */
        struct ScheduleDebugViewModelInternal
        {
            /** @brief @p minuteOfDay 를 덮는 칸의 번호입니다(시작 포함, 끝 제외). 없으면 비어 있습니다. */
            static optional<int32> findSegmentAt( const vector<ScheduleSegment>& listSegment, int32 minuteOfDay )
            {
                for ( int32 segmentIndex = 0; segmentIndex < static_cast<int32>( listSegment.size() ); ++segmentIndex )
                {
                    const ScheduleSegment& segment = listSegment[static_cast<size_t>( segmentIndex )];
                    if ( segment._startMinute <= minuteOfDay && minuteOfDay < segment._endMinute )
                        return segmentIndex;
                }
                return nullopt;
            }

            /** @brief @p listSegment 를 행으로 바꿉니다. @p previewMinute 를 덮는 칸이 `_bActive` 입니다. */
            static void populate( const vector<ScheduleSegment>& listSegment, int32 previewMinute, vector<ScheduleDebugViewModel::State::TimelineRow>& outListRow )
            {
                outListRow.clear();
                outListRow.reserve( listSegment.size() );
                const optional<int32> activeIndex = findSegmentAt( listSegment, previewMinute );
                for ( int32 segmentIndex = 0; segmentIndex < static_cast<int32>( listSegment.size() ); ++segmentIndex )
                {
                    const ScheduleSegment&                     segment = listSegment[static_cast<size_t>( segmentIndex )];
                    ScheduleDebugViewModel::State::TimelineRow row;
                    StringBuilder<constant::buffer::kMax32>    time;
                    time.appendFormat( "%#-%#", ScheduleTimelineRows::formatClock( segment._startMinute ).c_str(), ScheduleTimelineRows::formatClock( segment._endMinute ).c_str() );
                    row._time = time.toString();
                    if ( segment._travelMinutes > 0 )
                    {
                        StringBuilder<constant::buffer::kMax32> travel;
                        travel.appendFormat( "%# -> %#", ScheduleTimelineRows::formatClock( segment._departMinute ).c_str(), ScheduleTimelineRows::formatClock( segment.getArriveMinute() ).c_str() );
                        row._travel = travel.toString();
                    }
                    if ( segment._target._area.empty() == false )
                    {
                        row._place = string( segment._target._area.c_str() );
                    }
                    else
                    {
                        StringBuilder<constant::buffer::kMax128> place;
                        place.appendFormat( "(%#, %#, %#)", segment._target._position._x, segment._target._position._y, segment._target._position._z );
                        row._place = place.toString();
                    }
                    row._activity = string( segment._activity.c_str() );
                    StringBuilder<constant::buffer::kMax256> source;
                    if ( segment._sourceID.empty() )
                        source.append( EnumNameCache::getEnumName( segment._source ) );
                    else
                        source.appendFormat( "%# '%#'", EnumNameCache::getEnumName( segment._source ), segment._sourceID.c_str() );
                    row._source       = source.toString();
                    row._segmentIndex = segmentIndex;
                    row._startMinute  = segment._startMinute;
                    row._endMinute    = segment._endMinute;
                    row._bActive      = activeIndex == segmentIndex;
                    row._bPast        = segment._bPast != SW_FALSE;
                    outListRow.push_back( std::move( row ) );
                }
            }
        };
    } // namespace

    ScheduleDebugViewModel::ScheduleDebugViewModel()
        : _listActiveSystem{}
        , _selectedNPC{}
        , _systemIndex{ 0 }
        , _previewMinute{ 0 }
        , _bFollowClock{ SW_TRUE }
        , _bExplanationShown{ SW_TRUE } // 설명 머리는 열린 채 시작한다
        , _bRawTimelineShown{ SW_FALSE }
        , _published{}
    {
    }

    void ScheduleDebugViewModel::gather( State& outState )
    {
        outState._listRow.clear();
        outState._explanation.clear();
        outState._rawTimeline.clear();
        outState._selectedNPC.reset();
        outState._bPlayStopped = EditorPlaySessionSubsystem::getUIState().isStopped() ? SW_TRUE : SW_FALSE;
        _published             = {};

        vector<const ScheduleSimulation*> listSystem;
        ScheduleSimulation::collectLiveSystems( listSystem );
        _listActiveSystem.clear();
        for ( const ScheduleSimulation* pSystem : listSystem )
        {
            if ( pSystem != nullptr && pSystem->getNPCCount() > 0 )
                _listActiveSystem.push_back( pSystem );
        }
        outState._bHasSystem  = _listActiveSystem.empty() ? SW_FALSE : SW_TRUE;
        outState._systemCount = static_cast<int32>( _listActiveSystem.size() );
        if ( _listActiveSystem.empty() )
        {
            outState._listNPC.clear();
            return;
        }

        if ( VectorUtil::isValidIndex( _listActiveSystem, _systemIndex ) == false )
            _systemIndex = 0;
        const ScheduleSimulation& system = *_listActiveSystem[static_cast<size_t>( _systemIndex )];
        outState._systemIndex            = _systemIndex;
        _published._npcCount             = static_cast<uint32>( system.getNPCCount() );
        outState._listNPC.resize( static_cast<size_t>( system.getNPCCount() ) ); // 칸마다 대입해 지난 프레임의 글 저장 공간을 다시 쓴다
        for ( int32 npcIndex = 0; npcIndex < system.getNPCCount(); ++npcIndex )
        {
            const hashed_string npcID = system.getNPCID( npcIndex );
            if ( npcID == _selectedNPC && _selectedNPC.empty() == false )
                outState._selectedNPC = npcIndex;
            outState._listNPC[static_cast<size_t>( npcIndex )] = npcID.c_str();
        }

        if ( _bFollowClock )
            _previewMinute = system.getMinute() % constant::time::kMinutesPerDay;
        outState._bFollowClock  = _bFollowClock ? SW_TRUE : SW_FALSE;
        outState._previewMinute = _previewMinute;
        outState._nowMinute     = system.getMinute() % constant::time::kMinutesPerDay;
        outState._day           = system.getDay();
        if ( outState._selectedNPC.has_value() == false )
            return;

        const int32 npcIndex = *outState._selectedNPC;
        ScheduleDebugViewModelInternal::populate( system.getPlan( npcIndex ), _previewMinute, outState._listRow );
        _published._timelineRowCount = static_cast<uint32>( outState._listRow.size() );
        // 설명 글은 지금 시각 기준이다 — 슬라이더 미리 보기와 상관없다. GameFrameworkDev 가 올라와 있지 않으면 빈 글이다.
        const IScheduleDebugText* const pDebugText = IScheduleDebugText::find();
        if ( pDebugText == nullptr )
            return;
        if ( _bExplanationShown )
            pDebugText->describeNPC( system, npcIndex, outState._explanation );
        if ( _bRawTimelineShown )
            pDebugText->describeTimeline( system, npcIndex, outState._rawTimeline );
    }

    void ScheduleDebugViewModel::setPreviewMinute( int32 minute )
    {
        _previewMinute = minute;
        _bFollowClock  = SW_FALSE;
    }

    void ScheduleDebugViewModel::setTextShown( bool bExplanation, bool bRawTimeline )
    {
        _bExplanationShown = bExplanation ? SW_TRUE : SW_FALSE;
        _bRawTimelineShown = bRawTimeline ? SW_TRUE : SW_FALSE;
    }

    ScheduleTimelineRows::ClockText ScheduleTimelineRows::formatClock( int32 minuteOfDay )
    {
        int32 minute = minuteOfDay % constant::time::kMinutesPerDay;
        if ( minute < 0 )
            minute += constant::time::kMinutesPerDay;
        ClockText text;
        formatstring( text, "%02d:%02d", minute / constant::time::kMinutesPerHour, minute % constant::time::kMinutesPerHour );
        return text;
    }

    void ScheduleTimelineRows::formatClockTick( float64 minute, utf8* pOut, size_t capacity )
    {
        const ClockText text = formatClock( MathUtil::roundToInt<int32>( minute ) );
        formatstring( pOut, capacity, "%#", text.c_str() );
    }
} // namespace sw::editor
