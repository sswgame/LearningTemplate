/**
 * @file IScheduleDebugText.h
 * @brief 일정 NPC 의 디버그 설명 글을 얻는 창구입니다. 에디터의 일정 디버그 창이 묻는다.
 * @details 구현은 GameFrameworkDev(`Dev/Game/Character/AI/Schedule/ScheduleDebugText.cpp`)가 정적 등록으로 하나 건다. 그 DLL 은 핫 리로드하므로 에디터 확장이 링크하지 않고 이 창구로 부른다
 *          (링크하면 그 리로드가 확장까지 내린다). 건 이미지가 내려가면 등록자가 떼고, 다시 오르면 새 구현을 건다. 찾은 포인터는 저장하지 않고 쓸 때마다 묻는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Registry/RegistrationList.h"

namespace sw
{
    class ScheduleSimulation;

    /** @class IScheduleDebugText @brief 일정 NPC 하나의 상태를 사람이 읽는 글로 쓰는 쪽입니다. 게임 스레드에서 부릅니다. */
    class SW_GAME_API IScheduleDebugText
    {
    public:
        virtual ~IScheduleDebugText() = default;

        /** @brief NPC @p npcIndex 가 지금 왜 여기 있는지를 @p outText 에 씁니다. 범위 밖 번호면 빈 글입니다. */
        virtual void describeNPC( const ScheduleSimulation& simulation, int32 npcIndex, string& outText ) const = 0;
        /** @brief 오늘 계획의 시간표를 @p outText 에 씁니다. 범위 밖 번호면 빈 글입니다. */
        virtual void describeTimeline( const ScheduleSimulation& simulation, int32 npcIndex, string& outText ) const = 0;

        /** @brief 등록된 창구입니다. GameFrameworkDev 가 올라와 있지 않으면 nullptr 입니다. */
        [[nodiscard]] static const IScheduleDebugText* find();
        /** @brief 창구를 걸고 그 걸기를 소유하는 구독을 돌려줍니다(정적 등록자가 든다). 이미 다른 창구가 걸려 있으면 공용 거절 로그를 남기고 빈 구독입니다. */
        [[nodiscard]] static Subscription subscribe( const IScheduleDebugText* pDebugText );

        /** @brief 개발 전용 소스가 정적 객체로 창구를 겁니다(이미지에 하나). */
        using AutoRegister = SubscribeAutoRegister<IScheduleDebugText, const IScheduleDebugText*>;
    };
} // namespace sw
