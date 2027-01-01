/**
 * @file ScopedNetStateLimit.h
 * @brief 케이스가 게임 세션의 방어용 상한 한 칸(`NetLimitSettings`, 기본은 상태 하나의 크기 `_maxObjectStateBytes`)을 바꾸고, 스코프를 나갈 때 앞 값으로 되돌리는 RAII 가드입니다.
 * @details 쓰는 파일은 `pch.h` 바로 뒤에 `SW_TEST_INTERNAL` 을 정의한다(엔진 서비스를 직접 쓴다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/Network/NetLimitSettings.h"

#include "Unit/Engine/Network/Session/NetSessionSubsystemTestAccess.h"

namespace sw::test
{
    /**
     * @class ScopedNetStateLimit
     * @brief 살아 있는 동안 전역 세션(`NetSessionSubsystem::getLimits`)의 고른 칸이 준 값입니다. 한 프로세스의 보내는 쪽과 받는 쪽이 함께 바뀝니다.
     */
    class ScopedNetStateLimit
    {
    public:
        /** @brief @p pField 로 바꿀 칸을 고릅니다(예 `&NetLimitSettings::_maxSplitStateBytes`). */
        explicit ScopedNetStateLimit( int32 value, int32 NetLimitSettings::* pField = &NetLimitSettings::_maxObjectStateBytes )
            : _previous{ engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>().getLimits() }
            , _pField{ pField }
        {
            set( value );
        }
        ~ScopedNetStateLimit() { NetSessionSubsystemTestAccess::setLimits( engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>(), _previous ); }
        ScopedNetStateLimit( const ScopedNetStateLimit& )            = delete;
        ScopedNetStateLimit& operator=( const ScopedNetStateLimit& ) = delete;

        /** @brief 같은 범위 안에서 다시 바꿉니다. 되돌릴 값은 만들 때의 것 그대로입니다. */
        void set( int32 value )
        {
            NetLimitSettings limits = _previous;
            limits.*_pField         = value;
            NetSessionSubsystemTestAccess::setLimits( engine::EngineScopeUtil::getSubsystem<NetSessionSubsystem>(), limits );
        }

    private:
        const NetLimitSettings   _previous; ///< 만들 때의 값 — 소멸자가 되돌린다
        int32 NetLimitSettings::* _pField;
    };
} // namespace sw::test
