/**
 * @file AdventureGameModeComponentWatches.cpp
 * @brief `AdventureGameModeComponent` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/Component/AdventureGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Save/AutosaveController.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

namespace sw
{
    namespace
    {
        struct AdventureGameModeComponentWatchesInternal
        {
            /** @brief 디렉터(씬에 하나)의 지금 지역 이름입니다(감시 값 `Adventure.Region`). */
            [[nodiscard]] static bool tryGetRegion( const AutomationWatchQuery& query, AutomationWatchValue& outValue, bool bRespawn )
            {
                // 디렉터는 씬에 하나다 — 둘이면 오류로 값이 없다(등록 순서로 고르지 않는다).
                const AdventureGameModeComponent* pDirector = query._pManager != nullptr ? query._pManager->getComponentRegistry().findUnique<AdventureGameModeComponent>() : nullptr;
                if ( pDirector == nullptr )
                {
                    outValue.setText( "no adventure director in the scene" );
                    return false;
                }
                outValue.setText( string_view{ ( bRespawn ? pDirector->getRespawnRegion() : pDirector->getCurrentRegion() ).c_str() } );
                return true;
            }

            [[nodiscard]] static bool tryGetCurrentRegion( const AutomationWatchQuery& query, AutomationWatchValue& outValue ) { return tryGetRegion( query, outValue, false ); }

            [[nodiscard]] static bool tryGetRespawnRegion( const AutomationWatchQuery& query, AutomationWatchValue& outValue ) { return tryGetRegion( query, outValue, true ); }
        };
    } // namespace

    // 디렉터가 둘이면 값이 없어야 한다(findUnique). 반사 감시 값은 번호가 가장 작은 것을 읽어 그 검사를 지니지 못해 여기 남는다.
    SW_AUTOMATION_QUERY_WATCH( adventureRegion, "Adventure.Region", "Region id the adventure player stands in", &AdventureGameModeComponentWatchesInternal::tryGetCurrentRegion, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( adventureRespawn, "Adventure.Respawn", "Region id the adventure player rises in after a fall", &AdventureGameModeComponentWatchesInternal::tryGetRespawnRegion, false, false, Simulation );
} // namespace sw
