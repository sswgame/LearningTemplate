/**
 * @file SaveGameSubsystemWatches.cpp
 * @brief 세이브 막기 문(`SaveLock`)의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 세이브 슬롯 수(`Save.Written` · `Save.Loaded`)는 `SaveGameSubsystem` 의 `PROPERTY( Watch )` 다(`ReflectedDevEntrySubsystem`). 막기는 벽시계 감시 값이라 여기 남는다 —
 *          반사 감시 값은 시뮬레이션 감시 값이다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Game/Framework/Runtime/Base/Save/SaveLock.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct SaveGameSubsystemWatchesInternal
        {
            /** @brief 감시 값 `Save.Blocked` 입니다 — 세이브 막기 문이 들렸으면 1(씬 로드 · 깨진 복원 · 연출). */
            [[nodiscard]] static bool tryGetSaveBlocked( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const SaveLock* const pSaveLock = game::findSubsystem<SaveLock>();
                if ( pSaveLock == nullptr )
                    return false;
                outValue = pSaveLock->isBlocked() ? 1.0 : 0.0;
                return true;
            }
        };
    } // namespace

    // 막기는 씬 로드(워커)와 세이브 읽기(저장소)의 끝을 따르므로 벽시계 감시 값이다.
    // 활동 수 없음: 저장 잠금은 게임 상태(씬 로드 · 깨진 복원 · 컷신)가 풀어 주는 문이다 — 셀 수 있는 일의 양이 아니다.
    SW_AUTOMATION_WALL_WATCH( saveBlocked, "Save.Blocked", "1 while the running game's save gate refuses saving (scene loading, broken restore, cutscene)", &SaveGameSubsystemWatchesInternal::tryGetSaveBlocked,
                              nullptr, Simulation );
} // namespace sw
