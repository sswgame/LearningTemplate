/**
 * @file NavCancelLeakCheck.h
 * @brief 비동기 경로 질의 버리기 확인입니다. 낸 질의를 다음 프레임(워커에 넘어간 뒤) 버리고, 버린 표로 결과가 오면 샌 것으로 셉니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Navigation/Scene/NavPathSolver.h"
#include "Engine/Navigation/Scene/SceneNavigationSubsystem.h"

namespace sw
{
    /**
     * @class NavCancelLeakCheck
     * @brief 내기 → 다음 프레임 버리기 → 확인을 한 질의씩 돌립니다. 확인이 끝나야 다음 질의를 받는다.
     */
    class NavCancelLeakCheck
    {
    public:
        /** @brief 지난 프레임에 낸 질의를 구하는 중에 버리고, 버린 표로 결과를 받으면 샌 것으로 셉니다. 프레임마다 한 번 부릅니다. */
        void update( SceneNavigationSubsystem& navigation )
        {
            if ( _pending.isValid() == false )
                return;
            _pending.cancel();
            NavPath path;
            if ( navigation.takePathResult( _pending, path ) != PathRequestState::Unknown )
                ++_leakCount;
        }

        /** @brief 확인 중인 질의가 없으면 버릴 질의를 하나 냅니다. */
        void request( SceneNavigationSubsystem& navigation, const hashed_string& agentType, const float3& start, const float3& end )
        {
            if ( _pending.isValid() == false )
                _pending = navigation.requestPath( agentType, start, end );
        }

        /** @brief 요청자가 사라질 때 줄에 남은 질의를 버립니다. 씬의 내비게이션보다 먼저 부른다. */
        void cancel() { _pending.cancel(); }

        uint32 getLeakCount() const { return _leakCount; }

    private:
        NavPathTicket _pending{};
        uint32        _leakCount{ 0 };
    };
} // namespace sw
