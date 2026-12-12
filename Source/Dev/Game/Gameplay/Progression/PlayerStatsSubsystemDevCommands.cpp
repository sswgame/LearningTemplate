/**
 * @file PlayerStatsSubsystemDevCommands.cpp
 * @brief 플레이어 통계(`PlayerStatsSubsystem`)의 개발 명령 `stats.add` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Config/GameConfig.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/UserSettings/UserSettingsSubsystem.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"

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
                PlayerStatsSubsystem* const pSubsystem = game::findSubsystem<PlayerStatsSubsystem>();
                return pSubsystem != nullptr && pSubsystem->isActive() ? pSubsystem : nullptr;
            }

            /** @brief 개발 명령 `stats.add <통계> <양>` 입니다. 카운터면 더하고, 최대 · 최소면 기록으로 내고, 시간이면 초를 더한다. */
            static DevCommandResult runAdd( const vector<string>& listArgument )
            {
                float64 amount = 0.0;
                if ( listArgument.size() != 2 || StringUtil::parseDouble( listArgument[1], amount ) == false )
                    return DevCommandFailure::invalidArguments();
                PlayerStatsSubsystem* const pSubsystem = findActive();
                if ( pSubsystem == nullptr )
                    return DevCommandFailure::make( kNoStatsReply );
                const hashed_string  statID = hashed_string( listArgument[0] );
                const StatDef* const pDef   = pSubsystem->findCatalog()->findStat( statID );
                if ( pDef == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "stats: no stat '%#' in the stat catalog", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                PlayerStats& stats    = pSubsystem->getStats();
                bool         bChanged = false;
                switch ( pDef->_kind )
                {
                    case StatKind::Counter:
                    {
                        // 카운터는 정수로 읽는다. 실수를 int64 로 바꾸면 범위 밖(1e30)은 미정의이고 소수는 말없이 잘린다.
                        int64 count = 0;
                        if ( StringUtil::parseInt64( listArgument[1], count ) == false )
                            return DevCommandFailure::invalidArguments();
                        bChanged = stats.increment( statID, count );
                        break;
                    }
                    case StatKind::Max:
                    case StatKind::Min:
                    {
                        bChanged = stats.submit( statID, amount );
                        break;
                    }
                    case StatKind::Time:
                    {
                        bChanged = stats.addTime( statID, amount );
                        break;
                    }
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "stats: %# = %# (%#)", listArgument[0].c_str(), stats.getValue( statID ), bChanged ? "changed" : "unchanged" );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( StatsAdd, "stats.add", "stats.add <stat> <amount>", "Add to a counter or time stat, or submit a record to a max or min stat of the player stats", &PlayerStatsSubsystemDevCommandsInternal::runAdd );
} // namespace sw
