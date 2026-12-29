/**
 * @file ScopedGameScope.h
 * @brief 게임 인스턴스 없이 도는 테스트가 자기 범위를 잠시 "지금 게임 범위" 로 거는 가드입니다(소멸자가 앞 범위로 되돌린다).
 */
#pragma once
#include "Core/Subsystem/SubsystemCollection.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

namespace sw::game
{
    class ScopedGameScope : public ScopedSubsystemCollection
    {
    public:
        explicit ScopedGameScope( SubsystemCollection& scope )
            : ScopedSubsystemCollection{ scope, GameInstanceSubsystem::findGameScope(), &GameInstanceSubsystem::setGameScope }
        {
        }
    };
} // namespace sw::game
