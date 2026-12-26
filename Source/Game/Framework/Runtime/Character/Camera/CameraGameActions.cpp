#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `camera.context` 의 칸입니다(`camera.context(Boss)` · `camera.context(Boss, false)`). */
    REFLECT()
    struct CameraContextActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Camera context name (<Context> of the preset catalog)" )
        hashed_string _context{};
        PROPERTY( Tooltip = "Turn the context on (true) or off (false)" )
        bool _bActive{ true };
    };

    namespace
    {
        /**
         * @brief 대상을 따라가는 화면 카메라의 상황을 켜거나 끕니다. 안에 있는 동안만 켜는 것은 `CameraContextVolumeComponent` 다.
         * @details 보이는 것만 바꾸므로 월드마다 한다. 그 월드의 화면이 대상을 따라가지 않으면(원격 플레이어의 폰) 실패다.
         */
        ActionResult runCameraContext( ActionContext& context, const CameraContextActionParams& params )
        {
            const GameObject* const        pTarget  = context._world.find<ActionTargetContextKey>();
            const GameObjectManager* const pManager = pTarget != nullptr ? pTarget->getManager() : nullptr;
            if ( pManager == nullptr )
                return ActionResult::Failed;
            bool bDone = false;
            for ( CameraDirectorComponent* const pDirector : pManager->getComponentRegistry().getAll<CameraDirectorComponent>() )
            {
                if ( pDirector->isFollowing( pTarget->getHandle() ) && pDirector->isViewDirector( *pManager ) )
                    bDone = pDirector->setContext( params._context, params._bActive ) || bDone;
            }
            return bDone ? ActionResult::Succeeded : ActionResult::Failed;
        }
    } // namespace

    SW_GAME_ACTION( CameraContext, "camera.context", CameraContextActionParams, &runCameraContext );
} // namespace sw

#include "CameraGameActions.cpp.gen.inl"
