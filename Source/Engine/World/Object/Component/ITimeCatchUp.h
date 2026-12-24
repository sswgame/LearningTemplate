/**
 * @file ITimeCatchUp.h
 * @brief 자리를 비운 동안의 시간을 한 번에 받는 리플렉션 인터페이스입니다(스트리밍으로 내렸던 셀이 다시 올라올 때).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ITimeCatchUp
     * @brief 내려가 있던 동안 흐른 세계 시간을 상태에 반영하는 계약입니다.
     * @details 실제 시간이 아니라 세계 시계의 차이라 정지 메뉴 · 시간 정지 · 배속을 따른다. 따라잡을지는 컴포넌트의 데이터가 정하고, 구현하지 않으면
     *          내렸을 때 상태 그대로 이어집니다(언리얼 World Partition 의 기본과 같다).
     */
    REFLECT( Interface, Category = "Gameplay", DisplayName = "Time Catch Up", Tooltip = "Applies the world time that passed while the object was streamed out" )
    struct SW_API ITimeCatchUp
    {
        REFLECT_BODY();

        virtual ~ITimeCatchUp() = default;

        /** @brief 내려가 있던 세계 시간 @p away 를 한 번에 흘립니다. 게임 스레드, 상태를 되살린 뒤입니다. */
        virtual void catchUpTime( GameSeconds away ) = 0;
    };

    /** @brief 주인 @p TOwner 의 `catchUpTime` 으로 넘기는 포트입니다. 주인은 `PROPERTY( Interface = ITimeCatchUp )` 멤버 하나로 내보냅니다. */
    template <typename TOwner>
    struct TimeCatchUpPort final : ITimeCatchUp
    {
        explicit TimeCatchUpPort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        void catchUpTime( GameSeconds away ) override { _owner->catchUpTime( away ); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };
} // namespace sw
