/**
 * @file SkirmishGameModeComponentDevCommands.cpp
 * @brief `SkirmishGameModeComponent` 의 개발 명령입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 * @details `skirmish.order` 는 좌표 두 개를 손으로 읽고 대상 없이 이 화면의 감독을 찾아, 첫 낱말이 대상 이름인 `FUNCTION( DevCommand )` 꼴에 맞지 않는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/SkirmishGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCommand.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct SkirmishGameModeComponentDevCommandsInternal
        {
            [[nodiscard]] static expected<SkirmishGameModeComponent*, DevCommandFailure> findDirector()
            {
                const SceneSubsystem* const pScenes   = game::findSubsystem<SceneSubsystem>();
                const Scene* const          pScene    = pScenes != nullptr ? pScenes->getActiveScene() : nullptr;
                GameObjectManager* const    pManager  = pScene != nullptr ? pScene->getObjectManager() : nullptr;
                SkirmishGameModeComponent*  pDirector = pManager != nullptr ? SkirmishGameModeComponent::findInScene( *pManager ) : nullptr;
                if ( pDirector == nullptr )
                    return DevCommandFailure::make( "skirmish: no skirmish director in the active scene" );
                return pDirector;
            }

            static DevCommandResult runOrder( const vector<string>& listArgument )
            {
                float32    x          = 0.0f;
                float32    z          = 0.0f;
                const bool bPointRead = listArgument.size() == 2 && StringUtil::parseFloat( listArgument[0], x ) && StringUtil::parseFloat( listArgument[1], z );
                if ( bPointRead == false )
                    return DevCommandFailure::invalidArguments();
                const expected<SkirmishGameModeComponent*, DevCommandFailure> director = findDirector();
                if ( director.has_value() == false )
                    return unexpected<DevCommandFailure>( director.error() );
                SkirmishGameModeComponent* const pDirector = *director;
                const int32                      player    = pDirector->getLocalPlayer();
                RTSCommand                       command;
                command._kind        = RTSCommandKind::GroupMove;
                command._target      = float3{ x, 0.0f, z };
                command._bAttackMove = SW_TRUE;
                pDirector->getWorld().forEachUnit( [player, &command]( const RTSUnit& unit )
                {
                    const bool bArmy = unit._owner == player && unit.isMobile() && unit._pDef->_bWorker == SW_FALSE && unit._pDef->canAttack();
                    if ( bArmy && static_cast<int32>( command._listUnit.size() ) < RTSCommand::kMaxUnitCount )
                        command._listUnit.push_back( unit._id );
                } );
                const uint32                             unitCount = static_cast<uint32>( command._listUnit.size() );
                const int32                              applied   = pDirector->submitCommand( std::move( command ) );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "skirmish: player %# attack-moves %# units - %#", player, unitCount, applied < 0 ? "sent with the next lockstep input" : "applied" );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( SkirmishOrder, "skirmish.order", "skirmish.order <x> <z>", "Attack-move every army unit of this screen's player to the map point (through the lockstep input in a network match)",
                    &SkirmishGameModeComponentDevCommandsInternal::runOrder );
} // namespace sw
