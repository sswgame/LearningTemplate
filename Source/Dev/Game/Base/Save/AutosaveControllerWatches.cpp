/**
 * @file AutosaveControllerWatches.cpp
 * @brief `AutosaveController` 의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct AutosaveControllerWatchesInternal
        {
            /** @brief 이번 실행에서 끝난 자동 저장 수입니다. 자동 저장이 없는 게임이면 값이 없습니다. */
            [[nodiscard]] static bool tryGetSaveCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const AutosaveController* pAutosave = GameInstanceSubsystem::findSubsystem<AutosaveController>();
                if ( pAutosave == nullptr )
                    return false;
                outValue = static_cast<float64>( pAutosave->getSaveCount() );
                return true;
            }

            /** @brief 마지막으로 닿은 체크포인트 이름입니다. */
            [[nodiscard]] static bool tryGetLastCheckpoint( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const AutosaveController* pAutosave = GameInstanceSubsystem::findSubsystem<AutosaveController>();
                if ( pAutosave == nullptr )
                {
                    outValue.setText( "this game has no autosave (gamesettings autosaveSettings)" );
                    return false;
                }
                outValue.setText( string_view{ pAutosave->getLastCheckpointID().c_str() } );
                return true;
            }
        };
    } // namespace

    // 저장 수는 로컬 저장소의 쓰기 완료(디스크 워커)를 따라 오른다 — 벽시계 감시 값이라 `<WaitUntil … timeoutWall>` 로 기다린다. 활동 수는 없다(쓰기 하나가 곧 끝이다).
    SW_AUTOMATION_WALL_WATCH( autosaveSaveCount, "Autosave.SaveCount", "Autosaves this run finished", &AutosaveControllerWatchesInternal::tryGetSaveCount, nullptr, Simulation );
    SW_AUTOMATION_QUERY_WATCH( autosaveLastCheckpoint, "Autosave.LastCheckpoint", "Name of the last checkpoint reached", &AutosaveControllerWatchesInternal::tryGetLastCheckpoint, false, false, Simulation );
} // namespace sw
