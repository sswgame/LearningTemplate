/**
 * @file ScheduleSaveState.h
 * @brief 일정 시스템의 저장 상태입니다. 게임의 `SaveGame` 에 `PROPERTY()` 로 넣는 리플렉션 구조체입니다.
 * @details 계획은 저장하지 않습니다. 계획은 그날, 계획을 세운 시각, 그때의 위치, 깨진 약속, 예약의 함수라서 그것만 담아 다시 세우면
 *          같은 계획이 나옵니다. 그래서 저장 파일이 작고, 데이터를 고친 뒤 불러와도 새 일정으로 이어집니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Scene/GameObjectReference.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 쌓인 끼어들기 하나입니다. 시각은 0 일 0:00 부터 센 분입니다. */
    REFLECT()
    struct SW_GAME_API ScheduleInterruptionSaveState
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        int32 _startMinute{ 0 };
        PROPERTY()
        int32 _expireMinute{ constant::invalid_index::kInt32 }; ///< -1 이면 게임이 끝낼 때까지
    };

    /** @brief NPC 하나의 상태입니다. 오늘 계획을 세운 시각과 위치, 끼어들기, 태그를 담습니다. */
    REFLECT()
    struct SW_GAME_API NPCScheduleSaveState
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        hashed_string _originArea{};
        PROPERTY()
        hashed_string _heldArea{}; ///< 끼어든 동안 머문 지역
        PROPERTY()
        vector<ScheduleInterruptionSaveState> _listInterruption{};
        PROPERTY()
        vector<TagID> _listTag{}; ///< 지금 태그(세이브 글은 표 철자, 표에 없는 이름은 로드 오류)
        PROPERTY()
        float3 _originPosition{};
        PROPERTY()
        float3 _heldPosition{}; ///< 끼어든 동안 머문 위치(게임이 알린 위치)
        PROPERTY()
        int32 _originMinute{ 0 };
        PROPERTY()
        int32 _affinity{ 0 }; ///< 호감도(관계 단계). 필드가 없는 옛 저장은 0 이다(PROPERTY 기본값)
    };

    /**
     * @brief 활동 슬롯 제공자(`IScheduleSlotProvider`)의 예약 하나입니다. 자리는 제공자가 정한다 — 일정 데이터의 자리면 `_spot`, 씬 오브젝트의 슬롯이면 `_object` · `_slot` 이다.
     * @details 오브젝트는 런타임 id 가 아니라 (씬 경로, 파일 id)로 적는다 — 런타임 id 는 다른 실행에서 다른 오브젝트가 받는다. 게임 상태 봉투는 실은 오브젝트의 파일 id 를 되살린다
     *          (언리얼이 세이브에 액터 포인터 대신 `FSoftObjectPath` 를 싣는 자리).
     */
    REFLECT()
    struct SW_GAME_API ScheduleReservationSaveState
    {
        REFLECT_BODY();

        PROPERTY()
        GameObjectReference _object{};
        PROPERTY()
        optional<float3> _position{}; ///< 씬 오브젝트 슬롯의 자리(절대). 불러올 때 그 오브젝트가 내려가 있으면(스트리밍 셀 · 데이터 레이어) 예약이 이 자리로 답한다. 없으면 그 예약은 버린다(원점으로 답하지 않는다)
        PROPERTY()
        hashed_string _spot{};
        PROPERTY()
        hashed_string _npc{};
        PROPERTY()
        hashed_string _type{};
        PROPERTY()
        uint32 _id{ 0 };
        PROPERTY()
        int32 _slot{ 0 };
        PROPERTY()
        int32 _day{ 0 };
        PROPERTY()
        int32 _startMinute{ 0 };
        PROPERTY()
        int32 _endMinute{ 0 };
    };

    /** @brief 일정 시스템 전체입니다. */
    REFLECT()
    struct SW_GAME_API ScheduleSaveState
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _weather{};
        PROPERTY()
        vector<NPCScheduleSaveState> _listNPC{};
        PROPERTY()
        vector<string> _listBrokenAppointment{}; ///< 오늘 깨진 약속
        PROPERTY()
        vector<string> _listMetAppointment{}; ///< 오늘 모인 약속 — 빠지면 불러온 뒤 끼어들기에서 돌아온 참가자가 "모임" 을 다시 낸다
        PROPERTY()
        vector<ScheduleReservationSaveState> _listReservation{};
        PROPERTY()
        int32 _minute{ 0 }; ///< 0 일 0:00 부터 센 분
        PROPERTY()
        uint32 _seed{ 0 };
    };
} // namespace sw
