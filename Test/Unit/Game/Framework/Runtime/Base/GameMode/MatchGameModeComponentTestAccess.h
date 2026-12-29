/**
 * @file MatchGameModeComponentTestAccess.h
 * @brief 테스트가 `MatchGameModeComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "MatchGameModeComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MatchGameModeComponentTestAccess @brief `MatchGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MatchGameModeComponentTestAccess
    {
        static constexpr const utf8* kIsAwaitingPlayerCommand = "isAwaitingPlayerCommand";
        static constexpr const utf8* kComputeTeamResult = "computeTeamResult";

        static bool        isAwaitingPlayerCommand( const MatchGameModeComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kIsAwaitingPlayerCommand ); }
        static MatchResult computeTeamResult( const optional<int32>& winningTeam, int32 localTeam ) { return test::ReflectedMethod<MatchResult( const optional<int32>&, int32 )>::callStatic<MatchGameModeComponent>( kComputeTeamResult, winningTeam, localTeam ); }
    };
} // namespace sw
