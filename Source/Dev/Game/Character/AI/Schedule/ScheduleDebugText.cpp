/**
 * @file ScheduleDebugText.cpp
 * @brief 일정 시스템의 디버그 설명 글(`describeNPC` · `describeTimeline`)입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 언리얼 Gameplay Debugger 가 `WITH_GAMEPLAY_DEBUGGER` 로 빠지는 자리다. 일정 시스템의 공개 읽기와, 계획과 같은 확률 열쇠를 내는 `ScheduleSimulation::computeNameKey` · `mixKey` 만 쓴다.
 */
#include "pch.h"

#include "Dev/Game/Character/AI/Schedule/ScheduleDebugText.h"

#include "Core/Container/EnumArray.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/IScheduleDebugText.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulation.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kScheduleDebugTextField{};
        template <>
        constexpr PrivateField<&ScheduleSimulation::_weather> kScheduleDebugTextField<struct Weather>{};

        struct ScheduleDebugTextInternal
        {
            static bool isValidNPC( const ScheduleSimulation& simulation, int32 npcIndex )
            {
                return simulation.getCatalog() != nullptr && 0 <= npcIndex && npcIndex < simulation.getNPCCount();
            }

            /** @brief 하루 안의 분을 `hh:mm` 으로 덧붙입니다. */
            template <uint32 Capacity>
            static void appendClock( StringBuilder<Capacity>& inoutText, int32 minuteOfDay )
            {
                inoutText.appendFormat( "%02d:%02d", minuteOfDay / constant::time::kMinutesPerHour, minuteOfDay % constant::time::kMinutesPerHour );
            }

            /** @brief 후보 칸 한 줄(통과 표시, 출처, 블록, 막은 절)을 덧붙입니다. 줄 끝은 부르는 쪽이 맺습니다. */
            template <uint32 Capacity>
            static void appendBlock( StringBuilder<Capacity>& inoutText, const utf8* pSourceType, const hashed_string& sourceID, int32 priority, const ScheduleBlockDef& block,
                                     int32 blockIndex, const ScheduleConditionResult& result )
            {
                inoutText.appendFormat( "    %# %# '%#' p%# block #%# %#", result.isPassed() ? "+" : "-", pSourceType, sourceID.c_str(), priority, blockIndex, block._activity.c_str() );
                for ( const ScheduleConditionClause clause : EnumRange<ScheduleConditionClause>{} )
                {
                    if ( result.hasFailed( clause ) )
                        inoutText.appendFormat( " [%# failed]", EnumNameCache::getEnumText( clause ) );
                }
            }
        };
    } // namespace

    void ScheduleDebugText::describeNPC( const ScheduleSimulation& simulation, int32 npcIndex, string& outText )
    {
        outText.clear();
        if ( ScheduleDebugTextInternal::isValidNPC( simulation, npcIndex ) == false )
            return;
        const NPCScheduleDef&                     def     = simulation.getNPCDef( npcIndex );
        const int32                               planDay = simulation.getPlanDay( npcIndex );
        const ScheduleSimulation::NPCView         view    = simulation.getNPCView( npcIndex );
        const ScheduleConditionContext            context = simulation.makeContext( npcIndex, planDay, 0 );
        const int32                               now     = ScheduleSimulation::toMinuteOfDay( simulation.getMinute() );
        StringBuilder<constant::buffer::kMax4096> text;
        text.appendFormat( "npc '%#' day %# (%#, %#, day %# of season, weather '%#') ", def._id.c_str(), planDay, context._weekday.c_str(), context._season.c_str(),
                           context._dayOfSeason, kScheduleDebugTextField<Weather>.read( simulation ).c_str() );
        ScheduleDebugTextInternal::appendClock( text, now );
        text.appendFormat( " - %# %# at (%#, %#, %#) area '%#' [%#]\n", EnumNameCache::getEnumName( view._phase ), view._activity.c_str(), view._location._position._x,
                           view._location._position._y, view._location._position._z, view._location._area.c_str(), EnumNameCache::getEnumName( view._lod ) );
        if ( view._segmentIndex.has_value() )
        {
            const ScheduleSegment& segment = simulation.getPlan( npcIndex )[static_cast<size_t>( *view._segmentIndex )];
            text.appendFormat( "  active: %# '%#' block #%# ", EnumNameCache::getEnumName( segment._source ), segment._sourceID.c_str(), segment._blockIndex );
            ScheduleDebugTextInternal::appendClock( text, segment._startMinute );
            text.append( "-" );
            ScheduleDebugTextInternal::appendClock( text, segment._endMinute );
            text.appendFormat( " priority %#, left ", segment._priority );
            ScheduleDebugTextInternal::appendClock( text, segment._departMinute );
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

        // 후보 — 지금 시각을 덮는 루틴 · 행사 칸과 그 조건 결과. 판정은 계획과 같은 `ScheduleSimulation::evaluateBlock` 이다.
        text.append( "  candidates now:\n" );
        for ( const ScheduleRoutineDef& routine : def._listRoutine )
        {
            const uint32 routineKey = ScheduleSimulation::mixKey( ScheduleSimulation::computeNameKey( def._id ), ScheduleSimulation::computeNameKey( routine._id ) );
            for ( int32 blockIndex = 0; blockIndex < static_cast<int32>( routine._listBlock.size() ); ++blockIndex )
            {
                const ScheduleBlockDef& block = routine._listBlock[static_cast<size_t>( blockIndex )];
                if ( block._startMinute > now || now >= block._endMinute )
                    continue;
                ScheduleDebugTextInternal::appendBlock( text, "routine", routine._id, routine._priority, block, blockIndex,
                                                        simulation.evaluateBlock( npcIndex, planDay, routine._condition, routineKey, block, blockIndex ) );
                if ( block._appointment.empty() == false && simulation.isAppointmentBroken( block._appointment ) )
                    text.appendFormat( " [appointment '%#' broken]", block._appointment.c_str() );
                text.append( "\n" );
            }
        }
        for ( const ScheduleEventDef& event : simulation.getCatalog()->getEvents() )
        {
            if ( simulation.getCatalog()->isEventAttendee( def, event ) == false )
                continue; // 참가자가 아닌 행사는 계획의 후보에도 없다
            const uint32 eventKey = ScheduleSimulation::computeNameKey( event._id );
            for ( int32 blockIndex = 0; blockIndex < static_cast<int32>( event._listBlock.size() ); ++blockIndex )
            {
                const ScheduleBlockDef& block = event._listBlock[static_cast<size_t>( blockIndex )];
                if ( block._startMinute > now || now >= block._endMinute )
                    continue;
                ScheduleDebugTextInternal::appendBlock( text, "event", event._id, event._priority, block, blockIndex,
                                                        simulation.evaluateBlock( npcIndex, planDay, event._condition, eventKey, block, blockIndex ) );
                text.append( "\n" );
            }
        }
        outText.assign( text.c_str() );
    }

    void ScheduleDebugText::describeTimeline( const ScheduleSimulation& simulation, int32 npcIndex, string& outText )
    {
        outText.clear();
        if ( ScheduleDebugTextInternal::isValidNPC( simulation, npcIndex ) == false )
            return;
        StringBuilder<constant::buffer::kMax4096> text;
        text.appendFormat( "timeline '%#' day %# (planned at ", simulation.getNPCID( npcIndex ).c_str(), simulation.getPlanDay( npcIndex ) );
        ScheduleDebugTextInternal::appendClock( text, ScheduleSimulation::toMinuteOfDay( simulation.getPlanOriginMinute( npcIndex ) ) );
        text.append( ")\n" );
        for ( const ScheduleSegment& segment : simulation.getPlan( npcIndex ) )
        {
            text.append( segment._bPast != SW_FALSE ? "  (past) " : "  " );
            ScheduleDebugTextInternal::appendClock( text, segment._startMinute );
            text.append( "-" );
            ScheduleDebugTextInternal::appendClock( text, segment._endMinute );
            text.appendFormat( " %# @ '%#' (%#, %#, %#)", segment._activity.c_str(), segment._target._area.c_str(), segment._target._position._x, segment._target._position._y,
                               segment._target._position._z );
            if ( segment._travelMinutes > 0 )
            {
                text.append( " leave " );
                ScheduleDebugTextInternal::appendClock( text, segment._departMinute );
                text.appendFormat( " (+%# min)", segment._travelMinutes );
            }
            text.appendFormat( " [%# '%#' p%#]\n", EnumNameCache::getEnumName( segment._source ), segment._sourceID.c_str(), segment._priority );
        }
        outText.assign( text.c_str() );
    }

    namespace
    {
        /** @brief 이 모듈 밖(에디터의 일정 디버그 창)이 부르는 창구입니다. 상태가 없다. */
        class ScheduleDebugTextProvider final : public IScheduleDebugText
        {
        public:
            void describeNPC( const ScheduleSimulation& simulation, int32 npcIndex, string& outText ) const override { ScheduleDebugText::describeNPC( simulation, npcIndex, outText ); }
            void describeTimeline( const ScheduleSimulation& simulation, int32 npcIndex, string& outText ) const override { ScheduleDebugText::describeTimeline( simulation, npcIndex, outText ); }
        };

        const ScheduleDebugTextProvider        s_scheduleDebugTextProvider;
        const IScheduleDebugText::AutoRegister s_scheduleDebugTextAutoRegister{ &s_scheduleDebugTextProvider };
    } // namespace
} // namespace sw
