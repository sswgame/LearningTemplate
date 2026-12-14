/**
 * @file GrabberDevCommands.cpp
 * @brief 잡기(`GrabberComponent`)의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectEvents.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Registry/TagIndex.h"
#include "Engine/Physics/Component/RigidBody2DComponent.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/GrabberComponent.h"

namespace sw
{
    namespace
    {
        struct GrabberDevCommandsInternal
        {
            /** @brief 활성 씬에서 이름 붙은 오브젝트의 집기 컴포넌트입니다. 없으면 까닭을 담은 실패입니다. */
            static expected<GrabberComponent*, DevCommandFailure> findGrabber( const string& name )
            {
                const expected<GameObject*> found = AutomationTarget::findInActiveScene( name );
                if ( found.has_value() == false )
                    return DevCommandFailure::make( toString( found.error() ) );
                GrabberComponent* pGrabber = ( *found )->getComponent<GrabberComponent>();
                if ( pGrabber == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "'%#' has no GrabberComponent", name );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                return pGrabber;
            }

            /** @brief `grab.pick <holder> <target>` — 든 쪽이 대상을 집습니다(게임의 집기 입력과 같은 함수). */
            static DevCommandResult runPick( const vector<string>& listArgument )
            {
                const expected<GrabberComponent*, DevCommandFailure> grabber = findGrabber( listArgument[0] );
                if ( grabber.has_value() == false )
                    return unexpected<DevCommandFailure>( grabber.error() );
                const expected<GameObject*> target = AutomationTarget::findInActiveScene( listArgument[1] );
                if ( target.has_value() == false )
                    return DevCommandFailure::make( toString( target.error() ) );
                if ( ( *grabber )->grab( **target ) == false )
                    return DevCommandFailure::make( "could not grab (already holding, the holder itself, or no scene component)" );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "holding %#", listArgument[1] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( GrabPick, "grab.pick", "grab.pick <holder> <target>", "Make the named holder's GrabberComponent pick up the named object of the active scene", &GrabberDevCommandsInternal::runPick );
} // namespace sw
