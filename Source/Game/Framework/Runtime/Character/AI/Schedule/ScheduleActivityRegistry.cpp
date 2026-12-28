#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleActivityRegistry.h"

#include "Core/Container/EnumArray.h"
#include "Core/Registry/RegistrationList.h"

namespace sw
{
    const ScheduleActivityTargetInfo& ScheduleActivityTargetInfo::get( ScheduleActivityTarget target )
    {
        static constexpr auto kInfos = EnumArray<ScheduleActivityTarget, ScheduleActivityTargetInfo>::makeKeyed( {
            {      ScheduleActivityTarget::Place,   { true, false, false, true, false, false }},
            {       ScheduleActivityTarget::Home, { false, false, false, false, false, false }},
            {ScheduleActivityTarget::SmartObject,    { false, true, false, true, true, false }},
            {ScheduleActivityTarget::Appointment,   { false, false, true, true, false, false }},
            {     ScheduleActivityTarget::Wander,    { true, false, false, true, false, true }},
        } );
        return kInfos[target];
    }

    ScheduleActivityRegistry::ScheduleActivityRegistry()
        : _registry{ "ScheduleActivityRegistry", RegistrationOrder::Insertion, TextCase::IgnoreCase }
    {
        registerBuiltinActivities();
    }

    const ScheduleActivityRegistry& ScheduleActivityRegistry::getBuiltin()
    {
        static const ScheduleActivityRegistry s_builtin;
        return s_builtin;
    }

    bool ScheduleActivityRegistry::registerActivity( const ScheduleActivityDef& def )
    {
        return _registry.addOwnedLogged( make_unique<ScheduleActivityDef>( def ), "Schedule activity", def._name.view() ) == RegistrationResult::Added;
    }

    const ScheduleActivityDef* ScheduleActivityRegistry::findActivity( const hashed_string& name ) const
    {
        return _registry.findByName( name.view() );
    }

    void ScheduleActivityRegistry::registerBuiltinActivities()
    {
        const ScheduleActivityDef builtinArray[] = {
            {     hashed_string( "GoTo" ),  hashed_string( "Idle" ),       ScheduleActivityTarget::Place},
            {   hashed_string( "WorkAt" ),  hashed_string( "Work" ),       ScheduleActivityTarget::Place},
            {   hashed_string( "Attend" ), hashed_string( "Cheer" ),       ScheduleActivityTarget::Place},
            { hashed_string( "StayHome" ),  hashed_string( "Idle" ),        ScheduleActivityTarget::Home},
            {    hashed_string( "Sleep" ), hashed_string( "Sleep" ),        ScheduleActivityTarget::Home},
            {hashed_string( "UseObject" ),   hashed_string( "Use" ), ScheduleActivityTarget::SmartObject},
            {     hashed_string( "Meet" ),  hashed_string( "Talk" ), ScheduleActivityTarget::Appointment},
            {   hashed_string( "Wander" ),  hashed_string( "Walk" ),      ScheduleActivityTarget::Wander},
        };
        for ( const ScheduleActivityDef& def : builtinArray )
        {
            (void)registerActivity( def ); // 실패(이름 없음 · 중복)는 등록이 오류로 남긴다
        }
    }
} // namespace sw
