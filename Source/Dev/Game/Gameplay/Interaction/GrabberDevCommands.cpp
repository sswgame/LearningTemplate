/**
 * @file GrabberDevCommands.cpp
 * @brief 잡기(`GrabberComponent`)의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/GrabberComponent.h"

namespace sw
{
    namespace
    {
        struct GrabberDevCommandsInternal
        {
            /** @brief `grab.pick <holder> <target>` — 든 쪽이 대상을 집습니다(게임의 집기 입력과 같은 함수). */
            static DevCommandResult runPick( const vector<string>& listArgument )
            {
                const expected<GrabberComponent*> grabber = AutomationTarget::findComponentInActiveScene<GrabberComponent>( listArgument[0] );
                if ( grabber.has_value() == false )
                    return DevCommandFailure::make( grabber.error() );
                const expected<GameObject*> target = AutomationTarget::findInActiveScene( listArgument[1] );
                if ( target.has_value() == false )
                    return DevCommandFailure::make( target.error() );
                if ( ( *grabber )->grab( **target ) == false )
                    return DevCommandFailure::make( "could not grab (already holding, the holder itself, or no scene component)" );
                return DevCommandReply::okFormat( "holding %#", listArgument[1] );
            }
        };
    } // namespace

    SW_DEV_COMMAND( GrabPick, "grab.pick", "grab.pick <holder> <target>", "Make the named holder's GrabberComponent pick up the named object of the active scene", &GrabberDevCommandsInternal::runPick );
} // namespace sw
