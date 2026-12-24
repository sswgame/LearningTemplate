/**
 * @file SkirmishGameModeComponentDevCommands.cpp
 * @brief `SkirmishGameModeComponent` 의 개발 명령입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 * @details `skirmish.order` 는 좌표 두 개를 손으로 읽고 대상 없이 이 화면의 감독을 찾아, 첫 낱말이 대상 이름인 `FUNCTION( DevCommand )` 꼴에 맞지 않는다.
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/SkirmishGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCommand.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

namespace sw
{
    namespace
    {
        struct SkirmishGameModeComponentDevCommandsInternal
        {
            [[nodiscard]] static expected<SkirmishGameModeComponent*, DevCommandFailure> findDirector()
            {
                GameObjectManager* const   pManager  = engine::findActiveObjectManager();
                SkirmishGameModeComponent* pDirector = pManager != nullptr ? SkirmishGameModeComponent::findInScene( *pManager ) : nullptr;
                if ( pDirector == nullptr )
                    return DevCommandFailure::make( "skirmish: no skirmish director in the active scene" );
                return pDirector;
            }

            static DevCommandResult runOrder( const vector<string>& listArgument )
            {
                float32    x          = 0.0f;
                float32    z          = 0.0f;
                const bool bPointRead = StringUtil::parseFloat( listArgument[0], x ) && StringUtil::parseFloat( listArgument[1], z );
                if ( bPointRead == false )
                    return DevCommandFailure::invalidArguments();
                const expected<SkirmishGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                SkirmishGameModeComponent* const pDirector = *director;
                if ( pDirector->isStarted() == false )
                    return DevCommandFailure::make( "skirmish: the match is not open" );
                const int32 player = pDirector->getLocalPlayer();
                RTSCommand  command;
                command._kind        = RTSCommandKind::GroupMove;
                command._target      = float3{ x, 0.0f, z };
                command._bAttackMove = SW_TRUE;
                pDirector->getWorld().forEachUnit( [player, &command]( const RTSUnit& unit )
                {
                    const bool bArmy = unit._owner == player && unit.isMobile() && unit._pDef->_bWorker == SW_FALSE && unit._pDef->canAttack();
                    if ( bArmy && static_cast<int32>( command._listUnit.size() ) < RTSCommand::kMaxUnitCount )
                        command._listUnit.push_back( unit._id );
                } );
                const uint32 unitCount = static_cast<uint32>( command._listUnit.size() );
                const int32  applied   = pDirector->submitCommand( std::move( command ) );
                return DevCommandReply::okFormat( "skirmish: player %# attack-moves %# units - %#", player, unitCount, applied < 0 ? "sent with the next lockstep input" : "applied" );
            }

            /** @brief 열린 판의 디렉터를 찾습니다(닫혔으면 오류). */
            [[nodiscard]] static expected<SkirmishGameModeComponent*, DevCommandFailure> findOpenDirector()
            {
                expected<SkirmishGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() && ( *director )->isStarted() == false )
                    return DevCommandFailure::make( "skirmish: the match is not open" );
                return director;
            }

            // 아래 둘은 시나리오가 판을 꾸미는 개발 명령이다. 월드를 바로 고치므로 락스텝으로 보내지 않는다(네트워크 대전에서 쓰면 두 화면이 어긋난다).
            static DevCommandResult runSpawn( const vector<string>& listArgument )
            {
                float32    x          = 0.0f;
                float32    z          = 0.0f;
                const bool bPointRead = StringUtil::parseFloat( listArgument[1], x ) && StringUtil::parseFloat( listArgument[2], z );
                if ( bPointRead == false )
                    return DevCommandFailure::invalidArguments();
                const expected<SkirmishGameModeComponent*, DevCommandFailure> director = findOpenDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                const RTSUnitID unitID = ( *director )->getMutableMatch().getWorld().spawnUnit( hashed_string( listArgument[0].c_str() ), ( *director )->getLocalPlayer(), float3{ x, 0.0f, z } );
                if ( unitID.isValid() == false )
                    return DevCommandFailure::make( "skirmish: cannot place that unit there" );
                return DevCommandReply::okFormat( "skirmish: placed %# at (%#, %#)", listArgument[0].c_str(), x, z );
            }

            static DevCommandResult runGrant( const vector<string>& listArgument )
            {
                int32 amount = 0;
                if ( StringUtil::parseInt( listArgument[1], amount ) == false || amount <= 0 )
                    return DevCommandFailure::invalidArguments();
                const expected<SkirmishGameModeComponent*, DevCommandFailure> director = findOpenDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                const hashed_string    currency( listArgument[0].c_str() );
                const RTSPlayer* const pPlayer = ( *director )->getWorld().findPlayer( ( *director )->getLocalPlayer() );
                if ( pPlayer == nullptr || ( *director )->getWorld().getSettings().hasResource( currency ) == false )
                    return DevCommandFailure::make( "skirmish: no such resource or player" );
                pPlayer->_pWallet->add( currency, amount );
                return DevCommandReply::okFormat( "skirmish: granted %# %#", amount, listArgument[0].c_str() );
            }

            static DevCommandResult runResearch( const vector<string>& listArgument )
            {
                const expected<SkirmishGameModeComponent*, DevCommandFailure> director = findOpenDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                if ( ( *director )->getMutableMatch().getWorld().grantResearch( ( *director )->getLocalPlayer(), hashed_string( listArgument[0].c_str() ) ) == false )
                    return DevCommandFailure::make( "skirmish: not a research of the unit catalog" );
                return DevCommandReply::okFormat( "skirmish: researched %#", listArgument[0].c_str() );
            }

            static DevCommandResult runLaunch( const vector<string>& listArgument )
            {
                float32    x          = 0.0f;
                float32    z          = 0.0f;
                const bool bPointRead = StringUtil::parseFloat( listArgument[0], x ) && StringUtil::parseFloat( listArgument[1], z );
                if ( bPointRead == false )
                    return DevCommandFailure::invalidArguments();
                const expected<SkirmishGameModeComponent*, DevCommandFailure> director = findOpenDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                const int32 player = ( *director )->getLocalPlayer();
                RTSCommand  command;
                command._kind   = RTSCommandKind::Launch;
                command._target = float3{ x, 0.0f, z };
                ( *director )->getWorld().forEachUnit( [player, &command]( const RTSUnit& unit )
                {
                    const bool bSilo = unit._owner == player && unit._pDef->isSuperweapon();
                    if ( bSilo && static_cast<int32>( command._listUnit.size() ) < RTSCommand::kMaxUnitCount )
                        command._listUnit.push_back( unit._id );
                } );
                const int32 applied = ( *director )->submitCommand( std::move( command ) );
                return DevCommandReply::okFormat( "skirmish: launched %# superweapons", applied );
            }

            static DevCommandResult runSpawnEnemy( const vector<string>& listArgument )
            {
                float32    x          = 0.0f;
                float32    z          = 0.0f;
                const bool bPointRead = StringUtil::parseFloat( listArgument[1], x ) && StringUtil::parseFloat( listArgument[2], z );
                if ( bPointRead == false )
                    return DevCommandFailure::invalidArguments();
                const expected<SkirmishGameModeComponent*, DevCommandFailure> director = findOpenDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                const int32     enemy  = ( *director )->getLocalPlayer() == 0 ? 1 : 0;
                const RTSUnitID unitID = ( *director )->getMutableMatch().getWorld().spawnUnit( hashed_string( listArgument[0].c_str() ), enemy, float3{ x, 0.0f, z } );
                if ( unitID.isValid() == false )
                    return DevCommandFailure::make( "skirmish: cannot place that unit there" );
                return DevCommandReply::okFormat( "skirmish: placed enemy %# at (%#, %#)", listArgument[0].c_str(), x, z );
            }

            static DevCommandResult runReplay( const vector<string>& /*listArgument*/ )
            {
                const expected<SkirmishGameModeComponent*, DevCommandFailure> director = findOpenDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                if ( ( *director )->startReplay() == false )
                    return DevCommandFailure::make( "skirmish: this match cannot be replayed" );
                return DevCommandReply::okFormat( "skirmish: replay started" );
            }

            /** @brief 이 화면 플레이어의 @p defID 유닛 전부에게 명령을 내립니다. 대상은 그 좌표의 유닛입니다. */
            static DevCommandResult runUnitCommand( const vector<string>& listArgument )
            {
                float32    x          = 0.0f;
                float32    z          = 0.0f;
                const bool bPointRead = StringUtil::parseFloat( listArgument[2], x ) && StringUtil::parseFloat( listArgument[3], z );
                const bool bSmart     = listArgument[0] == "smart";
                const bool bUnload    = listArgument[0] == "unload";
                const bool bTrade     = listArgument[0] == "trade";
                const bool bKindKnown = bSmart || bUnload || bTrade || listArgument[0] == "gate";
                if ( bPointRead == false || bKindKnown == false )
                    return DevCommandFailure::invalidArguments();
                const expected<SkirmishGameModeComponent*, DevCommandFailure> director = findOpenDirector();
                if ( director.has_value() == false )
                    return DevCommandFailure::make( director.error() );
                const int32         player = ( *director )->getLocalPlayer();
                const hashed_string defID( listArgument[1].c_str() );
                RTSCommand          command;
                command._kind = bSmart ? RTSCommandKind::Smart : ( bUnload ? RTSCommandKind::Unload : RTSCommandKind::Gate );
                if ( bTrade )
                {
                    command._kind = RTSCommandKind::Trade;
                    if ( ( *director )->getWorld().tryFindTradeOffer( player, command._defID, command._boughtResource ) == false )
                        return DevCommandFailure::make( "skirmish: nothing to trade" );
                }
                command._target   = float3{ x, 0.0f, z };
                command._targetID = ( *director )->getWorld().pickUnit( command._target );
                ( *director )->getWorld().forEachUnit( [player, &defID, &command]( const RTSUnit& unit )
                {
                    const bool bChosen = unit._owner == player && unit._pDef->_id == defID;
                    if ( bChosen && static_cast<int32>( command._listUnit.size() ) < RTSCommand::kMaxUnitCount )
                        command._listUnit.push_back( unit._id );
                } );
                const int32 applied = ( *director )->submitCommand( std::move( command ) );
                return DevCommandReply::okFormat( "skirmish: %# applied to %#", listArgument[0].c_str(), applied );
            }
        };
    } // namespace

    SW_DEV_COMMAND( SkirmishSpawn, "skirmish.spawn", "skirmish.spawn <unit> <x> <z>", "Place a finished unit or building for this screen's player (single screen only)",
                    &SkirmishGameModeComponentDevCommandsInternal::runSpawn );
    SW_DEV_COMMAND( SkirmishSpawnEnemy, "skirmish.spawnEnemy", "skirmish.spawnEnemy <unit> <x> <z>", "Place a finished unit or building for the opponent (single screen only)",
                    &SkirmishGameModeComponentDevCommandsInternal::runSpawnEnemy );
    SW_DEV_COMMAND( SkirmishCommand, "skirmish.command", "skirmish.command <smart|unload|gate|trade> <unit> <x> <z>", "Order every unit of one kind of this screen's player; the target is the unit at the point",
                    &SkirmishGameModeComponentDevCommandsInternal::runUnitCommand );
    SW_DEV_COMMAND( SkirmishGrant, "skirmish.grant", "skirmish.grant <resource> <amount>", "Add a resource to this screen's player (single screen only)",
                    &SkirmishGameModeComponentDevCommandsInternal::runGrant );
    SW_DEV_COMMAND( SkirmishReplay, "skirmish.replay", "skirmish.replay", "Restart the match and play this screen's commands again",
                    &SkirmishGameModeComponentDevCommandsInternal::runReplay );
    SW_DEV_COMMAND( SkirmishResearch, "skirmish.research", "skirmish.research <id>", "Finish a research for this screen's player (single screen only)",
                    &SkirmishGameModeComponentDevCommandsInternal::runResearch );
    SW_DEV_COMMAND( SkirmishLaunch, "skirmish.launch", "skirmish.launch <x> <z>", "Fire every charged superweapon of this screen's player at the map point",
                    &SkirmishGameModeComponentDevCommandsInternal::runLaunch );
    SW_DEV_COMMAND( SkirmishOrder, "skirmish.order", "skirmish.order <x> <z>", "Attack-move every army unit of this screen's player to the map point (through the lockstep input in a network match)",
                    &SkirmishGameModeComponentDevCommandsInternal::runOrder );
} // namespace sw
