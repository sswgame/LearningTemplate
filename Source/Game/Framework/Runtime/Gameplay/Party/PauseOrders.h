/**
 * @file PauseOrders.h
 * @brief 전술 일시정지 중에 내리는 명령 대기열입니다(발더스 게이트 · 드래곤 에이지의 전술 일시정지).
 * @details 시간 정지는 게임의 `GameSpeedControl` 이 하고, 여기는 재개 때 한 번에 실행할 명령만 모읍니다. 대원마다 마지막 명령 하나만 남습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 대원 한 명에게 내린 명령 하나입니다. */
    REFLECT()
    struct SW_GAME_API PauseOrder
    {
        REFLECT_BODY();

        static constexpr int32 kNoTarget = -1; ///< 대상이 없는 명령(저장 형식의 값)

        PROPERTY( RuntimeState )
        hashed_string _action{};
        PROPERTY( RuntimeState )
        int32 _member{ 0 };
        PROPERTY( RuntimeState )
        int32 _target{ kNoTarget };
    };

    /** @brief 아직 실행하지 않은 명령 목록입니다. */
    REFLECT()
    class SW_GAME_API PauseOrders
    {
    public:
        REFLECT_BODY();

        void issue( int32 member, const hashed_string& action, int32 target )
        {
            for ( PauseOrder& order : _listOrder )
            {
                if ( order._member == member )
                {
                    order._action = action;
                    order._target = target;
                    return;
                }
            }
            _listOrder.push_back( PauseOrder{ action, member, target } );
        }

        /** @brief 모은 명령을 낸 순서대로 @p outListOrder 에 옮기고 비웁니다. */
        void takeAll( vector<PauseOrder>& outListOrder )
        {
            outListOrder = _listOrder;
            _listOrder.clear();
        }

        int32 getCount() const { return static_cast<int32>( _listOrder.size() ); }

    private:
        PROPERTY( RuntimeState )
        vector<PauseOrder> _listOrder{};
    };
} // namespace sw
