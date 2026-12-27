/**
 * @file GameplayDebugTargetDevCommands.cpp
 * @brief `GameplayDebugTarget` 의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Engine/System/Console/GameplayDebugTarget.h"

#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        struct GameplayDebugTargetDevCommandsInternal
        {
            /** @brief `debug.target [이름|#id|clear]` — 인자가 없으면 지금 대상을 알린다. 저장은 핸들이다(이름은 고르는 입구일 뿐). */
            static DevCommandResult runTarget( const vector<string>& listArgument )
            {
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( listArgument.empty() == false && listArgument[0] == "clear" )
                {
                    GameplayDebugTarget::setTarget( GameObjectHandle{} );
                }
                else if ( listArgument.empty() == false )
                {
                    if ( pManager == nullptr )
                        return DevCommandFailure::noActiveScene();
                    const expected<GameObjectHandle> target = GameplayDebugTarget::resolveTargetArgument( *pManager, listArgument[0] );
                    if ( target.has_value() == false )
                        return DevCommandFailure::makeFormat( "debug.target: %#", target.error() );
                    GameplayDebugTarget::setTarget( *target );
                }
                const GameObject* const pTarget = pManager != nullptr ? GameplayDebugTarget::findTargetObject( *pManager ) : nullptr;
                if ( pTarget == nullptr )
                    return DevCommandReply::ok( "debug.target: none (each section shows the first object that has its component)" );
                return DevCommandReply::okFormat( "debug.target: %# #%#", pTarget->getName().c_str(), pTarget->getObjectID() );
            }
        };
    } // namespace

    SW_DEV_COMMAND( DebugTarget, "debug.target", "debug.target [object|#id|clear]",
                    "Pick the object the target debug sections (quest, npc, contacts, movement, ability, interaction, sequence, animrewind, ...) show", &GameplayDebugTargetDevCommandsInternal::runTarget );
} // namespace sw
