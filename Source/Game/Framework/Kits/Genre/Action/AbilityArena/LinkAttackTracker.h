/**
 * @file LinkAttackTracker.h
 * @brief 연계 공격 판정입니다. 한 일원이 친 대상을 정한 시간 안에 다른 일원이 치면 연계가 선다(파이널 판타지 XIV 의 연계, 제노블레이드의 체인).
 * @details 누가 일원인지, 연계가 서면 무엇을 거는지는 부르는 쪽이 정한다. 대상과 일원은 상태를 되살려도 같은 번호(유닛 번호)로 가리킨다 — 핸들은 다시 세운
 *          오브젝트를 가리키지 못한다. 게임 스레드 하나가 쓴다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 대상마다 마지막으로 연 사람을 쥡니다. */
    REFLECT( DevReflect )
    class LinkAttackTracker
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr uint32 kMaxOpen = 64; ///< 동시에 열어 두는 대상의 상한(넘으면 가장 오래된 것을 버린다)

        /** @brief @p deltaTime 초를 흘려 @p window 초가 지난 것을 닫습니다. */
        void advance( float32 deltaTime, float32 window )
        {
            for ( Open& open : _listOpen )
            {
                open._age += deltaTime;
            }
            (void)VectorUtil::removeIf( _listOpen, [window]( const Open& open )
            { return open._age > window; } );
        }

        /**
         * @brief @p attacker 가 @p target 을 쳤습니다.
         * @return 다른 일원이 열어 둔 대상이면 true 이고 닫습니다. 아니면 이 일원이 열고(같은 일원이 다시 치면 시간을 새로 잰다) false 입니다.
         */
        [[nodiscard]] bool record( uint32 target, uint32 attacker )
        {
            for ( size_t index = 0; index < _listOpen.size(); ++index )
            {
                Open& open = _listOpen[index];
                if ( open._target != target )
                    continue;
                if ( open._attacker == attacker )
                {
                    open._age = 0.0f;
                    return false;
                }
                VectorUtil::removeAt( _listOpen, index );
                return true;
            }
            VectorUtil::pushKeepingLast( _listOpen, Open{ target, attacker, 0.0f }, kMaxOpen );
            return false;
        }

        void clear() { _listOpen.clear(); }

        /** @brief 열어 둔 대상을 상태에 싣습니다. 상한을 넘는 목록은 거절합니다. */
        template <typename TStateIO>
        void serializeState( TStateIO& io )
        {
            io.list( _listOpen, kOpenBytes, [&io]( Open& open )
            {
                io.value( open._target );
                io.value( open._attacker );
                io.value( open._age );
            } );
            io.validate( _listOpen.size() <= kMaxOpen );
        }

    private:
        static constexpr uint32 kOpenBytes = 4 + 4 + 4; ///< 대상 · 일원 · 지난 시간

        REFLECT( DevReflect )
        struct Open
        {
            REFLECT_BODY( DevReflect );
            uint32  _target{ 0 };
            uint32  _attacker{ 0 };
            float32 _age{ 0.0f };
        };

        vector<Open> _listOpen{};
    };
} // namespace sw
