#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/LocalPlayerNotificationUtil.h"

#include "Core/Base/Duration.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    bool LocalPlayerNotificationUtil::post( const GameObject& target, const string& text, Duration duration, PlayerNotificationType type )
    {
        const PawnComponent*     pPawn     = target.getComponent<PawnComponent>();
        const GameObjectManager* pManager  = target.getManager();
        const bool               bNetBound = pPawn != nullptr && pManager != nullptr && pManager->getSubsystem<SceneNetContextSubsystem>().isBound();
        if ( bNetBound && ControlSystem::isLocallyControlled( *pManager, *pPawn ) == false )
            return false;
        IPlayerNotificationSink* const pNotifications = GameInstanceSubsystem::findSubsystem<IPlayerNotificationSink>();
        if ( pNotifications == nullptr )
            return false;
        pNotifications->postNotification( text, duration, type );
        return true;
    }
} // namespace sw
