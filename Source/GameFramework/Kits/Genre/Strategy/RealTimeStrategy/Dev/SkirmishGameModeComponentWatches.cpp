/**
 * @file SkirmishGameModeComponentWatches.cpp
 * @brief `SkirmishGameModeComponent` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Automation/Watch/AutomationComponentWatch.h"
#include "Engine/Automation/Watch/AutomationWatch.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Format/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Kits/Genre/Strategy/RealTimeStrategy/Component/SkirmishGameModeComponent.h"

namespace sw
{
    namespace
    {
        struct SkirmishGameModeComponentWatchesInternal
        {
            /** @brief 감시 값 `Skirmish.UnitCount` 입니다. 두 진영의 유닛 · 건물 수의 합입니다(AI 가 일꾼 · 군대를 늘리는지 본다). */
            [[nodiscard]] static bool readUnitCount( const SkirmishGameModeComponent& gameMode, float64& outValue )
            {
                uint32 count = 0;
                gameMode.getWorld().forEachUnit( [&count]( const RTSUnit& unit )
                {
                    (void)unit;
                    ++count;
                } );
                outValue = static_cast<float64>( count );
                return true;
            }

            /** @brief 감시 값 `Skirmish.AIPlayerCount` 입니다. 컴퓨터가 맡은 플레이어 수입니다 — 자동 플레이로 열렸으면 지도의 플레이어 수다. */
            [[nodiscard]] static bool readAIPlayerCount( const SkirmishGameModeComponent& gameMode, float64& outValue )
            {
                const SkirmishMatch& match = gameMode.getMatch();
                int32                count = 0;
                for ( int32 player = 0; player < match.getPlayerCount(); ++player )
                {
                    count += match.findAI( player ) != nullptr ? 1 : 0;
                }
                outValue = static_cast<float64>( count );
                return true;
            }

            /** @brief 감시 값 `Skirmish.AITask` 입니다. 플레이어 `key`(0 · 1)를 맡은 컴퓨터 상대의 행동 트리가 도는 잎(`GatherIdle` · `TrainWorkers` · `Defend` …)입니다. */
            [[nodiscard]] static bool readAITask( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SkirmishGameModeComponent* pGameMode = query._pManager != nullptr ? SkirmishGameModeComponent::findInScene( *query._pManager ) : nullptr;
                int32                            player    = 0; // parseInt 가 채운다(실패하면 쓰지 않고 돌아간다)
                if ( pGameMode == nullptr || StringUtil::parseInt( query._key, player ) == false )
                {
                    fixed_string<constant::buffer::kMax256> text;
                    formatstring( text.data(), text.capacity(), "key must be a player index, got '%#'", query._key );
                    outValue.setText( pGameMode == nullptr ? string_view( "no skirmish game mode" ) : text.view() );
                    return false;
                }
                const RTSCommanderAI* pAI = pGameMode->getMatch().findAI( player );
                if ( pAI == nullptr )
                {
                    fixed_string<constant::buffer::kMax256> text;
                    formatstring( text.data(), text.capacity(), "player %# is not played by the AI", query._key );
                    outValue.setText( text.view() );
                    return false;
                }
                const utf8* pTask = pAI->getActiveTaskName();
                outValue.setText( pTask != nullptr && pTask[0] != '\0' ? string_view{ pTask } : string_view{ "none" } );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_COMPONENT_WATCH( skirmishUnitCount, "Skirmish.UnitCount", "Units and buildings of both players", SkirmishGameModeComponent,
                                   &SkirmishGameModeComponentWatchesInternal::readUnitCount );
    SW_AUTOMATION_COMPONENT_WATCH( skirmishAIPlayerCount, "Skirmish.AIPlayerCount", "Players the AI commander plays - every player of the map when the match opened in autoplay", SkirmishGameModeComponent,
                                   &SkirmishGameModeComponentWatchesInternal::readAIPlayerCount );
    SW_AUTOMATION_QUERY_WATCH( skirmishAITask, "Skirmish.AITask", "Active behavior tree task of the AI commander playing player key (0 or 1)", &SkirmishGameModeComponentWatchesInternal::readAITask,
                               false, true );
} // namespace sw
