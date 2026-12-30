/**
 * @file ScheduleActivityRegistry.h
 * @brief 일정 활동의 등록 줄과 이름 → 활동 표입니다. 데이터의 `activity="WorkAt"` 이 이름으로 활동 종류를 고릅니다.
 * @details 코드는 활동 종류(어디로 가서 무엇을 하는가의 규칙)만 등록하고, 어느 NPC 가 언제 무엇을 하는지는 데이터가 이름으로 고릅니다.
 *          모르는 이름은 읽을 때 오류입니다. 게임은 자기 .cpp 에 등록 줄을 두어 종류를 더합니다. 예를 들어 낚시는 스마트 오브젝트 `FishingSpot` 을 쓰는 활동입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 활동이 가는 곳을 정하는 방식 하나의 성질입니다. 일정 블록의 검사(`ScheduleCatalog`)와 구간 짓기(`ScheduleSimulation`)가 읽는다. */
    struct ScheduleActivityTarget
    {
        bool _bNeedsPlace{ false };       ///< 블록에 `place` 가 없으면 로드 실패다
        bool _bNeedsObjectType{ false };  ///< 블록에 `objectType` 이 없으면 뺀다
        bool _bNeedsAppointment{ false }; ///< 루틴의 블록만 되고 시간 · 장소는 약속의 것이다
        bool _bGoesToPlace{ false };      ///< 집이 아니라 블록의 장소로 간다
        bool _bReservesSlot{ false };     ///< 장소 둘레의 활동 슬롯을 예약한다
        bool _bWanders{ false };          ///< 장소 둘레를 옮겨 다닌다

        // 기본 방식들이다. 방식을 더하면 줄 하나와 아래 값을 둔다. 활동 정의가 값으로 들어, 게임 모듈이 등록한 활동도 방식을 주소로 견주지 않는다.
        static const ScheduleActivityTarget kPlace;       ///< 일정 블록의 `place`(장소 id)
        static const ScheduleActivityTarget kHome;        ///< NPC 의 집 장소
        static const ScheduleActivityTarget kSmartObject; ///< `objectType` 의 슬롯을 활동 슬롯 제공자에게 예약한다(없으면 `place`, 그것도 없으면 집)
        static const ScheduleActivityTarget kAppointment; ///< 약속(`appointment`)의 장소와 시간
        static const ScheduleActivityTarget kWander;      ///< `place` 둘레 `radius` 안을 `wanderMinutes` 마다 옮겨 다닌다
    };

    inline constexpr ScheduleActivityTarget ScheduleActivityTarget::kPlace{ true, false, false, true, false, false };
    inline constexpr ScheduleActivityTarget ScheduleActivityTarget::kHome{ false, false, false, false, false, false };
    inline constexpr ScheduleActivityTarget ScheduleActivityTarget::kSmartObject{ false, true, false, true, true, false };
    inline constexpr ScheduleActivityTarget ScheduleActivityTarget::kAppointment{ false, false, true, true, false, false };
    inline constexpr ScheduleActivityTarget ScheduleActivityTarget::kWander{ true, false, false, true, false, true };

    /**
     * @struct ScheduleActivityEntry
     * @brief 활동 종류 하나의 등록 줄입니다. 종류를 더할 때 고치는 곳은 그 줄 하나다(게임 · 키트도 같다). 기본 종류는 `ScheduleActivityRegistry.cpp` 에 있다.
     *        `SW_STATIC_REGISTRATION( scheduleActivity, ScheduleActivityEntry, ScheduleActivityAutoRegister, Sleep, "Sleep", "Sleep", ScheduleActivityTarget::kHome );`
     */
    struct ScheduleActivityEntry
    {
        static constexpr const utf8* kEntryType = "Schedule activity";

        string_view            _name{};
        string_view            _animation{}; ///< 도착해 활동을 시작할 때 재생할 기본 애니메이션 이름(일정 블록의 `animation` 이 덮어쓴다)
        ScheduleActivityTarget _target{ ScheduleActivityTarget::kPlace };

        string_view getEntryName() const { return _name; }
        /** @brief 등록 목록입니다. 이름은 대소문자를 보지 않고, 순서는 이름순이다. */
        SW_GAME_API static LockedRegistrationList<const ScheduleActivityEntry>& getEntries();
    };

    /** @brief 이름 → 활동 종류 표입니다. 일정을 읽는 작업자의 찾기와 모듈 로더의 등록이 겹치므로 목록이 잠금을 든다. */
    using ScheduleActivityRegistry = NamedEntryRegistry<ScheduleActivityEntry>;

    /** @brief 활동 종류의 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( ScheduleActivityAutoRegister, ScheduleActivityEntry );
} // namespace sw
