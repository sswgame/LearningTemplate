/**
 * @file ConquestGameModeComponentDevCommands.cpp
 * @brief `ConquestGameModeComponent` 의 개발 명령과 거점을 읽는 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 * @details 대상 없이 이 씬의 디렉터를 찾아, 첫 낱말이 대상 이름인 `FUNCTION( DevCommand )` 꼴에 맞지 않는다.
 */
#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/Component/ConquestGameModeComponent.h"

namespace sw
{
    namespace
    {
        struct ConquestGameModeComponentDevCommandsInternal
        {
            static constexpr int32 kMaxCount = 200;     ///< 명령 하나가 세우거나 없애는 병사 수의 상한
            static constexpr int32 kMaxCoord = 1 << 16; ///< 읽는 자리의 상한

            /** @brief 열린 판의 디렉터를 찾습니다. */
            [[nodiscard]] static expected<ConquestGameModeComponent*, DevCommandFailure> findDirector()
            {
                GameObjectManager* const         pManager  = engine::ActiveSceneUtil::findActiveObjectManager();
                ConquestGameModeComponent* const pGameMode = pManager != nullptr ? pManager->getComponentRegistry().findUnique<ConquestGameModeComponent>() : nullptr;
                if ( pGameMode == nullptr || pGameMode->isStarted() == false )
                    return DevCommandFailure::make( "conquest: no open match in the active scene" );
                return pGameMode;
            }

            static DevCommandResult runSpawn( const vector<string>& listArgument )
            {
                int32      team       = 0;
                int32      count      = 0;
                int32      x          = 0;
                const bool bTeamRead  = DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 0, kConquestTeamCount - 1, team );
                const bool bPlaceRead = DevCommandRegistrySubsystem::readIntArgument( listArgument[2], 1, kMaxCount, count ) && DevCommandRegistrySubsystem::readIntArgument( listArgument[3], -kMaxCoord, kMaxCoord, x );
                if ( bTeamRead == false || bPlaceRead == false )
                    return DevCommandFailure::invalidArguments();
                const expected<ConquestGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                if ( ( *director )->spawnUnits( hashed_string( listArgument[1].c_str() ), team, count, static_cast<float32>( x ) ) == false )
                    return DevCommandFailure::make( "conquest: the match is over, or the unit is not in the conquest catalog" );
                return DevCommandReply::okFormat( "conquest: %# x %# at %#", count, listArgument[1].c_str(), x );
            }

            static DevCommandResult runRemove( const vector<string>& listArgument )
            {
                int32      team  = 0;
                int32      count = 0;
                const bool bRead = DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 0, kConquestTeamCount - 1, team ) && DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 1, kMaxCount, count );
                if ( bRead == false )
                    return DevCommandFailure::invalidArguments();
                const expected<ConquestGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                return DevCommandReply::okFormat( "conquest: %# soldiers removed", ( *director )->removeUnits( team, count ) );
            }

            static DevCommandResult runWave( const vector<string>& /*listArgument*/ )
            {
                const expected<ConquestGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                if ( ( *director )->spawnWave() == false )
                    return DevCommandFailure::make( "conquest: the match is over, or no enemy site can send a wave" );
                return DevCommandReply::ok( "conquest: a counter wave is out" );
            }

            [[nodiscard]] static bool readWallHealth( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const expected<ConquestGameModeComponent*, DevCommandFailure> director = findDirector();
                const ConquestSimulation::Site* const                         pSite    = director.has_value() ? ( *director )->getSimulation().findSite( hashed_string( query._key ) ) : nullptr;
                if ( pSite == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pSite->_wallHealth ) );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( ConquestSpawn, "conquest.spawn", "conquest.spawn <team> <unit> <count> <x>", "Put soldiers on the front: team 0 joins the commander's squad, team 1 charges",
                    &ConquestGameModeComponentDevCommandsInternal::runSpawn );
    SW_DEV_COMMAND( ConquestRemove, "conquest.remove", "conquest.remove <team> <count>", "Remove up to that many soldiers of a team, the newest first", &ConquestGameModeComponentDevCommandsInternal::runRemove );
    SW_DEV_COMMAND( ConquestWave, "conquest.wave", "conquest.wave", "Send one enemy counter wave now", &ConquestGameModeComponentDevCommandsInternal::runWave );

    SW_AUTOMATION_QUERY_WATCH( conquestWallHealth, "Conquest.WallHP", "Wall health of the site key", &ConquestGameModeComponentDevCommandsInternal::readWallHealth, false, true, Simulation );
} // namespace sw
