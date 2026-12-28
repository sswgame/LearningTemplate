#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleActivityRegistry.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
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
            {     hashed_string( "GoTo" ),  hashed_string( "Idle" ),       ScheduleActivityTargets::kPlace},
            {   hashed_string( "WorkAt" ),  hashed_string( "Work" ),       ScheduleActivityTargets::kPlace},
            {   hashed_string( "Attend" ), hashed_string( "Cheer" ),       ScheduleActivityTargets::kPlace},
            { hashed_string( "StayHome" ),  hashed_string( "Idle" ),        ScheduleActivityTargets::kHome},
            {    hashed_string( "Sleep" ), hashed_string( "Sleep" ),        ScheduleActivityTargets::kHome},
            {hashed_string( "UseObject" ),   hashed_string( "Use" ), ScheduleActivityTargets::kSmartObject},
            {     hashed_string( "Meet" ),  hashed_string( "Talk" ), ScheduleActivityTargets::kAppointment},
            {   hashed_string( "Wander" ),  hashed_string( "Walk" ),      ScheduleActivityTargets::kWander},
        };
        for ( const ScheduleActivityDef& def : builtinArray )
        {
            (void)registerActivity( def ); // 실패(이름 없음 · 중복)는 등록이 오류로 남긴다
        }
    }
} // namespace sw
