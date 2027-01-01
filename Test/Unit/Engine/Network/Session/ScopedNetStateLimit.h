/**
 * @file ScopedNetStateLimit.h
 * @brief 케이스가 상태 하나의 크기 상한(엔진 설정 `_netSendThrottle._maxObjectStateBytes`)을 바꾸고, 스코프를 나갈 때 앞 값으로 되돌리는 RAII 가드입니다.
 * @details 쓰는 파일은 `pch.h` 바로 뒤에 `SW_TEST_INTERNAL` 을 정의한다(엔진 서비스를 직접 쓴다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"

namespace sw::test
{
    /**
     * @class ScopedNetStateLimit
     * @brief 살아 있는 동안 `NetStateDelta::getMaxStateBytes`(또는 고른 칸의 상한)가 준 값을 돌려줍니다. 한 프로세스의 보내는 쪽과 받는 쪽이 함께 바뀝니다.
     */
    class ScopedNetStateLimit
    {
    public:
        /** @brief @p pField 를 `&NetSendThrottleSettings::_maxSplitStateBytes` 로 주면 나눠 보내는 상태 전체의 상한(`NetStateDelta::getMaxSplitStateBytes`)을 바꿉니다. */
        explicit ScopedNetStateLimit( int32 maxStateBytes, int32 NetSendThrottleSettings::* pField = &NetSendThrottleSettings::_maxObjectStateBytes )
            : _value{ ::sw::internal::LowLevelReportUtil::requireNonNull( engine::EngineScopeUtil::findSubsystem<ConfigSubsystem>(), "ConfigSubsystem" ).getHostConfig<EngineConfig>()._netSendThrottle.*pField }
            , _previous{ _value }
        {
            _value = maxStateBytes;
        }
        ~ScopedNetStateLimit() { _value = _previous; }
        ScopedNetStateLimit( const ScopedNetStateLimit& )            = delete;
        ScopedNetStateLimit& operator=( const ScopedNetStateLimit& ) = delete;

        /** @brief 같은 범위 안에서 다시 바꿉니다. 되돌릴 값은 만들 때의 것 그대로입니다. */
        void set( int32 maxStateBytes ) { _value = maxStateBytes; }

    private:
        int32& _value;    ///< 엔진 설정의 칸. 설정 서브시스템이 사는 동안 주소가 같다
        int32  _previous; ///< 만들 때의 값 — 소멸자가 되돌린다
    };
} // namespace sw::test
