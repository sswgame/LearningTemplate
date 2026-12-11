/**
 * @file ScheduleDebugText.cpp
 * @brief 일정 시스템의 디버그 설명 글(`describeNPC` · `describeTimeline`)입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 언리얼 Gameplay Debugger 가 `WITH_GAMEPLAY_DEBUGGER` 로 빠지는 자리다. 일정 시스템의 공개 읽기와, 계획과 같은 확률 열쇠를 내는 헤더 안 도우미(`ScheduleSimulationInternal.h`)만 쓴다.
 */
#include "pch.h"

#include "Dev/Game/Character/AI/Schedule/ScheduleDebugText.h"

#include "Core/Container/EnumArray.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulation.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulationInternal.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct ScheduleDebugTextInternal
        {
            static bool isValidNPC( const ScheduleSimulation& simulation, int32 npcIndex )
            {
                return simulation.getCatalog() != nullptr && 0 <= npcIndex && npcIndex < simulation.getNPCCount();
            }
        };
    } // namespace

    void ScheduleDebugText::describeNPC( const ScheduleSimulation& simulation, int32 npcIndex, string& outText )
    {
        using Internal = ScheduleSimulationInternal;
        outText.clear();
        if ( ScheduleDebugTextInternal::isValidNPC( simulation, npcIndex ) == false )
            return;
        const NPCScheduleDef&                     def     = simulation.getNPCDef( npcIndex );
        const int32                               planDay = simulation.getPlanDay( npcIndex );
        const NPCScheduleView                     view    = simulation.getNPCView( npcIndex );
        const ScheduleConditionContext            context = simulation.makeContext( npcIndex, planDay, 0 );
        const int32                               now     = Internal::toMinuteOfDay( simulation.getMinute() );
        StringBuilder<constant::buffer::kMax4096> text;
        text.appendFormat( "npc '%#' day %# (%#, %#, day %# of season, weather '%#') ", def._id.c_str(), planDay, context._weekday.c_str(), context._season.c_str(),
                           context._dayOfSeason, simulation.getWeather().c_str() );
        Internal::appendClock( text, now );
        text.appendFormat( " - %# %# at (%#, %#, %#) area '%#' [%#]\n", getEnumName( view._phase ), view._activity.c_str(), view._location._position._x,
                           view._location._position._y, view._location._position._z, view._location._area.c_str(), getEnumName( view._lod ) );
        if ( view._segmentIndex.has_value() )
        {
            const ScheduleSegment& segment = simulation.getPlan( npcIndex )[static_cast<size_t>( *view._segmentIndex )];
            text.appendFormat( "  active: %# '%#' block #%# ", getEnumName( segment._source ), segment._sourceID.c_str(), segment._blockIndex );
            Internal::appendClock( text, segment._startMinute );
            text.append( "-" );
            Internal::appendClock( text, segment._endMinute );
            text.appendFormat( " priority %#, left ", segment._priority );
            Internal::appendClock( text, segment._departMinute );
            text.appendFormat( " (travel %# min) for '%#'\n", segment._travelMinutes, segment._target._area.c_str() );
        }
        const vector<ScheduleSimulation::Interruption>& listInterruption = simulation.getInterruptions( npcIndex );
        if ( listInterruption.empty() )
            text.append( "  interruptions: none\n" );
        for ( size_t interruptionIndex = listInterruption.size(); interruptionIndex > 0; --interruptionIndex )
        {
            const ScheduleSimulation::Interruption& interruption = listInterruption[interruptionIndex - 1];
            text.appendFormat( "  interruption: %# priority %# since minute %# until %#\n", interruption._id.c_str(), interruption._priority, interruption._startMinute,
                               interruption._expireMinute );
        }

        // 후보 — 지금 시각을 덮는 루틴 · 행사 칸과 그 조건 결과. 열쇠는 계획(`ScheduleSimulation::collectCandidates`)과 같게 섞는다.
        text.append( "  candidates now:\n" );
        const WorldClockRules& clock = simulation.getRules()._clock;
        for ( int32 routineIndex = 0; routineIndex < static_cast<int32>( def._listRoutine.size() ); ++routineIndex )
        {
            const ScheduleRoutineDef& routine    = def._listRoutine[static_cast<size_t>( routineIndex )];
            const uint32              routineKey = ScheduleHash::mixKey( ScheduleHash::computeNameKey( def._id ), ScheduleHash::computeNameKey( routine._id ) );
            for ( int32 blockIndex = 0; blockIndex < static_cast<int32>( routine._listBlock.size() ); ++blockIndex )
            {
                const ScheduleBlockDef& block = routine._listBlock[static_cast<size_t>( blockIndex )];
                if ( block._startMinute > now || now >= block._endMinute )
                    continue;
                ScheduleConditionContext blockContext       = simulation.makeContext( npcIndex, planDay, routineKey );
                blockContext._phase                         = WorldClock::computePhaseAt( clock, static_cast<float32>( block._startMinute ) / static_cast<float32>( kScheduleMinutesPerHour ) );
                const ScheduleConditionResult routineResult = routine._condition.evaluate( blockContext );
                blockContext._chanceKey                     = ScheduleHash::mixKey( routineKey, static_cast<uint32>( blockIndex ) );
                const ScheduleConditionResult blockResult   = block._condition.evaluate( blockContext );
                text.appendFormat( "    %# routine '%#' p%# block #%# %#", routineResult.isPassed() && blockResult.isPassed() ? "+" : "-", routine._id.c_str(),
                                   routine._priority, blockIndex, block._activity.c_str() );
                for ( const ScheduleConditionClause clause : EnumRange<ScheduleConditionClause>{} )
                {
                    if ( routineResult.hasFailed( clause ) || blockResult.hasFailed( clause ) )
                        text.appendFormat( " [%# failed]", toString( clause ) );
                }
                if ( block._appointment.empty() == false && simulation.isAppointmentBroken( block._appointment ) )
                    text.appendFormat( " [appointment '%#' broken]", block._appointment.c_str() );
                text.append( "\n" );
            }
        }
        for ( const ScheduleEventDef& event : simulation.getCatalog()->getEvents() )
        {
            ScheduleConditionContext      eventContext = simulation.makeContext( npcIndex, planDay, ScheduleHash::computeNameKey( event._id ) );
            const ScheduleConditionResult result       = event._condition.evaluate( eventContext );
            text.appendFormat( "    %# event '%#' p%#", result.isPassed() ? "+" : "-", event._id.c_str(), event._priority );
            for ( const ScheduleConditionClause clause : EnumRange<ScheduleConditionClause>{} )
            {
                if ( result.hasFailed( clause ) )
                    text.appendFormat( " [%# failed]", toString( clause ) );
            }
            text.append( "\n" );
        }
        outText.assign( text.c_str() );
    }

    void ScheduleDebugText::describeTimeline( const ScheduleSimulation& simulation, int32 npcIndex, string& outText )
    {
        using Internal = ScheduleSimulationInternal;
        outText.clear();
        if ( ScheduleDebugTextInternal::isValidNPC( simulation, npcIndex ) == false )
            return;
        StringBuilder<constant::buffer::kMax4096> text;
        text.appendFormat( "timeline '%#' day %# (planned at ", simulation.getNPCID( npcIndex ).c_str(), simulation.getPlanDay( npcIndex ) );
        Internal::appendClock( text, Internal::toMinuteOfDay( simulation.getPlanOriginMinute( npcIndex ) ) );
        text.append( ")\n" );
        for ( const ScheduleSegment& segment : simulation.getPlan( npcIndex ) )
        {
            text.append( segment._bPast != SW_FALSE ? "  (past) " : "  " );
            Internal::appendClock( text, segment._startMinute );
            text.append( "-" );
            Internal::appendClock( text, segment._endMinute );
            text.appendFormat( " %# @ '%#' (%#, %#, %#)", segment._activity.c_str(), segment._target._area.c_str(), segment._target._position._x, segment._target._position._y,
                               segment._target._position._z );
            if ( segment._travelMinutes > 0 )
            {
                text.append( " leave " );
                Internal::appendClock( text, segment._departMinute );
                text.appendFormat( " (+%# min)", segment._travelMinutes );
            }
            text.appendFormat( " [%# '%#' p%#]\n", getEnumName( segment._source ), segment._sourceID.c_str(), segment._priority );
        }
        outText.assign( text.c_str() );
    }
} // namespace sw
