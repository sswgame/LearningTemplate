/**
 * @file SRPGGameModeComponentDevCommands.cpp
 * @brief `SRPGGameModeComponent` 의 개발 명령과 유닛을 읽는 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 * @details 칸 좌표를 손으로 읽고 대상 없이 이 씬의 디렉터를 찾아, 첫 낱말이 대상 이름인 `FUNCTION( DevCommand )` 꼴에 맞지 않는다.
 *          명령은 커서 확정 입력과 같은 디렉터 명령이라 차례 · 사거리 규칙을 그대로 지난다.
 */
#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Component/SRPGGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/GridReachability.h"

namespace sw
{
    namespace
    {
        struct SRPGGameModeComponentDevCommandsInternal
        {
            static constexpr int32 kMaxCell = 1 << 10; ///< 읽는 칸 · 유닛 번호의 상한(전장 안인지는 디렉터가 본다)

            /** @brief 열린 판의 디렉터를 찾습니다. */
            [[nodiscard]] static expected<SRPGGameModeComponent*, DevCommandFailure> findDirector()
            {
                GameObjectManager* const     pManager  = engine::ActiveSceneUtil::findActiveObjectManager();
                SRPGGameModeComponent* const pGameMode = pManager != nullptr ? pManager->getComponentRegistry().findUnique<SRPGGameModeComponent>() : nullptr;
                if ( pGameMode == nullptr || pGameMode->isStarted() == false )
                    return DevCommandFailure::make( "srpg: no open battle in the active scene" );
                return pGameMode;
            }

            static DevCommandResult runConfirm( const vector<string>& listArgument )
            {
                int2       cell{};
                const bool bRead = DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 0, kMaxCell, cell._x ) && DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 0, kMaxCell, cell._y );
                if ( bRead == false )
                    return DevCommandFailure::invalidArguments();
                const expected<SRPGGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                if ( ( *director )->confirmCell( cell ) == false )
                    return DevCommandFailure::make( "srpg: nothing can be done on that cell now" );
                return DevCommandReply::okFormat( "srpg: confirmed (%#, %#)", cell._x, cell._y );
            }

            static DevCommandResult runEndPhase( const vector<string>& /*listArgument*/ )
            {
                const expected<SRPGGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                if ( ( *director )->endPlayerPhase() == false )
                    return DevCommandFailure::make( "srpg: it is not the player phase" );
                return DevCommandReply::ok( "srpg: the player phase is over" );
            }

            [[nodiscard]] static bool tryGetActiveUnit( const SRPGGameModeComponent& gameMode, float64& outValue )
            {
                if ( gameMode.isStarted() == false )
                    return false;
                outValue = static_cast<float64>( gameMode.getField().getActiveUnit() );
                return true;
            }

            [[nodiscard]] static bool tryGetMoveCellCount( const SRPGGameModeComponent& gameMode, float64& outValue )
            {
                if ( gameMode.isStarted() == false || gameMode.getSelectedUnit() < 0 )
                    return false;
                GridReachability reach;
                gameMode.getField().computeMoveRange( gameMode.getSelectedUnit(), reach );
                vector<int2> listCell;
                reach.collectReachable( listCell );
                outValue = static_cast<float64>( listCell.size() );
                return true;
            }

            [[nodiscard]] static bool readUnitHP( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                int32                                                     unitIndex = 0;
                const expected<SRPGGameModeComponent*, DevCommandFailure> director  = findDirector();
                const bool                                                bKeyRead  = DevCommandRegistrySubsystem::readIntArgument( string( query._key ), 0, kMaxCell, unitIndex );
                const SRPGBattlefield::Unit* const                        pUnit     = director.has_value() && bKeyRead ? ( *director )->getField().findUnit( unitIndex ) : nullptr;
                if ( pUnit == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pUnit->_hp ) );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( SRPGConfirm, "srpg.confirm", "srpg.confirm <x> <y>", "Confirm a cell like the cursor does: select, wait, move or attack", &SRPGGameModeComponentDevCommandsInternal::runConfirm );
    SW_DEV_COMMAND( SRPGEndPhase, "srpg.endPhase", "srpg.endPhase", "End the player phase", &SRPGGameModeComponentDevCommandsInternal::runEndPhase );

    SW_AUTOMATION_COMPONENT_WATCH( srpgActiveUnit, "SRPG.ActiveUnit", "Unit slot whose turn it is in the individual turn mode (-1 in the phase mode)", SRPGGameModeComponent,
                                   &SRPGGameModeComponentDevCommandsInternal::tryGetActiveUnit, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( srpgMoveCells, "SRPG.MoveCells", "Cells the selected unit can stop on, its own cell included; none without a selection", SRPGGameModeComponent,
                                   &SRPGGameModeComponentDevCommandsInternal::tryGetMoveCellCount, Simulation );
    SW_AUTOMATION_QUERY_WATCH( srpgUnitHP, "SRPG.UnitHP", "HP of the unit slot key (roster first, then enemies)", &SRPGGameModeComponentDevCommandsInternal::readUnitHP, false, true, Simulation );
} // namespace sw
