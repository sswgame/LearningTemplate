#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleActivityRegistry.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_LOCKED_REGISTRATION_LIST( ScheduleActivityEntry::getEntries, const ScheduleActivityEntry, "ScheduleActivityRegistry", RegistrationOrder::ByOrderThenName, TextCase::IgnoreCase )

    SW_STATIC_REGISTRATION( scheduleActivity, ScheduleActivityEntry, ScheduleActivityAutoRegister, GoTo, "GoTo", "Idle", ScheduleActivityTarget::kPlace );                // 장소로 가서 선다
    SW_STATIC_REGISTRATION( scheduleActivity, ScheduleActivityEntry, ScheduleActivityAutoRegister, JobAt, "WorkAt", "Work", ScheduleActivityTarget::kPlace );             // 장소에서 일한다
    SW_STATIC_REGISTRATION( scheduleActivity, ScheduleActivityEntry, ScheduleActivityAutoRegister, Attend, "Attend", "Cheer", ScheduleActivityTarget::kPlace );           // 축제나 행사
    SW_STATIC_REGISTRATION( scheduleActivity, ScheduleActivityEntry, ScheduleActivityAutoRegister, StayHome, "StayHome", "Idle", ScheduleActivityTarget::kHome );         // 집
    SW_STATIC_REGISTRATION( scheduleActivity, ScheduleActivityEntry, ScheduleActivityAutoRegister, Sleep, "Sleep", "Sleep", ScheduleActivityTarget::kHome );              // 집
    SW_STATIC_REGISTRATION( scheduleActivity, ScheduleActivityEntry, ScheduleActivityAutoRegister, UseObject, "UseObject", "Use", ScheduleActivityTarget::kSmartObject ); // 스마트 오브젝트 종류
    SW_STATIC_REGISTRATION( scheduleActivity, ScheduleActivityEntry, ScheduleActivityAutoRegister, Meet, "Meet", "Talk", ScheduleActivityTarget::kAppointment );          // 약속
    SW_STATIC_REGISTRATION( scheduleActivity, ScheduleActivityEntry, ScheduleActivityAutoRegister, Wander, "Wander", "Walk", ScheduleActivityTarget::kWander );           // 장소 둘레를 돌아다닌다
} // namespace sw
