/**
 * @file ReplayBarWatches.cpp
 * @brief 재생 막대의 자동화 감시 값 `Replay.BarOpen` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Game/Framework/Client/Replay/ReplayBarHostSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        /** @brief 감시 값 `Replay.BarOpen` 입니다. 재생 막대가 떠 있으면 1, 아니면 0 입니다(게임 인스턴스 · 클라이언트 부분이 없으면 값이 없다). */
        [[nodiscard]] bool readReplayBarOpen( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const ReplayBarHostSubsystem* const pHost = game::findSubsystem<ReplayBarHostSubsystem>();
            if ( pHost == nullptr )
                return false;
            outValue = pHost->isBarOpen() ? 1.0 : 0.0;
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( replayBarOpen, "Replay.BarOpen", "1 while the replay bar is open over a playing replay, else 0", &readReplayBarOpen, Simulation );
} // namespace sw
