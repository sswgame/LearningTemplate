/**
 * @file PlayerStatsSubsystemDevCommands.cpp
 * @brief 플레이어 통계(`PlayerStatsSubsystem`)의 개발 명령 `stats.add` · `stats.reset` · `stats.discard_unreadable` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

namespace sw
{
    namespace
    {
        struct PlayerStatsSubsystemDevCommandsInternal
        {
            /** @brief 통계를 받는 서브시스템이 없을 때의 명령 답입니다. */
            static constexpr const utf8* kNoStatsReply = "stats: this game has no stat catalog (statCatalog in gamesettings) or this host keeps no player stats";

            /** @brief 켜진 통계 서브시스템입니다. 없으면 nullptr 이고 부르는 쪽이 `kNoStatsReply` 로 답한다. */
            [[nodiscard]] static PlayerStatsSubsystem* findActive()
            {
                PlayerStatsSubsystem* const pSubsystem = GameInstanceSubsystem::findSubsystem<PlayerStatsSubsystem>();
                return pSubsystem != nullptr && pSubsystem->isActive() ? pSubsystem : nullptr;
            }

            /** @brief 개발 명령 `stats.add <통계> <양>` 입니다. 카운터면 더하고, 최대 · 최소면 기록으로 내고, 시간이면 초를 더한다. */
            static DevCommandResult runAdd( const vector<string>& listArgument )
            {
                float64 amount = 0.0;
                if ( StringUtil::parseDouble( listArgument[1], amount ) == false )
                    return DevCommandFailure::invalidArguments();
                PlayerStatsSubsystem* const pSubsystem = findActive();
                if ( pSubsystem == nullptr )
                    return DevCommandFailure::make( kNoStatsReply );
                const hashed_string  statID = hashed_string( listArgument[0] );
                const StatDef* const pDef   = pSubsystem->findCatalog()->findStat( statID );
                if ( pDef == nullptr )
                    return DevCommandFailure::makeFormat( "stats: no stat '%#' in the stat catalog", listArgument[0] );
                PlayerStats& stats    = pSubsystem->requireStats();
                bool         bChanged = false;
                switch ( pDef->_type )
                {
                    case StatType::Counter:
                    {
                        // 카운터는 정수로 읽는다. 실수를 int64 로 바꾸면 범위 밖(1e30)은 미정의이고 소수는 말없이 잘린다.
                        int64 count = 0;
                        if ( StringUtil::parseInt64( listArgument[1], count ) == false )
                            return DevCommandFailure::invalidArguments();
                        bChanged = stats.increment( statID, count );
                        break;
                    }
                    case StatType::Max:
                    case StatType::Min:
                    {
                        bChanged = stats.submit( statID, amount );
                        break;
                    }
                    case StatType::Time:
                    {
                        bChanged = stats.addTime( statID, amount );
                        break;
                    }
                }
                return DevCommandReply::okFormat( "stats: %# = %# (%#)", listArgument[0].c_str(), stats.getValue( statID ), bChanged ? "changed" : "unchanged" );
            }

            /** @brief 개발 명령 `stats.reset` 입니다. 통계 값만 지웁니다(푼 업적은 남는다). 시나리오가 지난 실행의 진행과 떨어지려고 씁니다. */
            static DevCommandResult runReset( const vector<string>& /*listArgument*/ )
            {
                PlayerStatsSubsystem* const pSubsystem = findActive();
                if ( pSubsystem == nullptr )
                    return DevCommandFailure::make( kNoStatsReply );
                pSubsystem->requireStats().reset();
                return DevCommandReply::okFormat( "stats: %#", "reset" );
            }

            /** @brief 개발 명령 `stats.discard_unreadable` 입니다. 이 실행이 읽지 못한 통계 · 업적 파일을 버리고 지금 값으로 덮어 씁니다(손으로 파일을 지우는 일의 자리). */
            static DevCommandResult runDiscardUnreadable( const vector<string>& /*arguments*/ )
            {
                PlayerStatsSubsystem* const pSubsystem = findActive();
                if ( pSubsystem == nullptr )
                    return DevCommandFailure::make( kNoStatsReply );
                pSubsystem->discardRefusedStats();
                if ( pSubsystem->save() == false )
                    return DevCommandFailure::make( "stats: 통계 · 업적 파일을 쓰지 못했다" );
                return DevCommandReply::okFormat( "stats: %#", "읽지 못한 파일을 지금 값으로 덮었다" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( StatsReset, "stats.reset", "stats.reset", "Clear every player stat value (unlocked achievements stay)", &PlayerStatsSubsystemDevCommandsInternal::runReset );
    SW_DEV_COMMAND( StatsDiscardUnreadable, "stats.discard_unreadable", "stats.discard_unreadable", "Overwrite a stats or achievements file this run could not read with the current values",
                    &PlayerStatsSubsystemDevCommandsInternal::runDiscardUnreadable );
    SW_DEV_COMMAND( StatsAdd, "stats.add", "stats.add <stat> <amount>", "Add to a counter or time stat, or submit a record to a max or min stat of the player stats", &PlayerStatsSubsystemDevCommandsInternal::runAdd );
} // namespace sw
