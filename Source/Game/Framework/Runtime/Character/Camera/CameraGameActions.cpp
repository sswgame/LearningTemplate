#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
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

    /** @brief `camera.preset` 의 칸입니다(`camera.preset(thirdperson)`). */
    REFLECT()
    struct CameraPresetActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Camera preset id the view switches to (blended by the catalog's blend table)" )
        CatalogKey<CameraPresetDef> _preset{};
    };

    namespace
    {
        /**
         * @brief 대상을 따라가는 화면 카메라마다 @p apply 를 부릅니다. 하나라도 참이면 성공입니다.
         * @details 보이는 것만 바꾸므로 월드마다 한다. 그 월드의 화면이 대상을 따라가지 않으면(원격 플레이어의 폰) 실패다.
         */
        template <typename TApply>
        ActionResult applyToViewDirectors( const ActionContext& context, TApply apply )
        {
            const GameObject* const        pTarget  = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Local );
            const GameObjectManager* const pManager = pTarget != nullptr ? pTarget->getManager() : nullptr;
            if ( pManager == nullptr )
                return ActionResult::Failed;
            bool bDone = false;
            for ( CameraDirectorComponent* const pDirector : pManager->getComponentRegistry().getAll<CameraDirectorComponent>() )
            {
                if ( pDirector->isFollowing( pTarget->getHandle() ) && pDirector->isViewDirector( *pManager ) )
                    bDone = apply( *pDirector ) || bDone;
            }
            return bDone ? ActionResult::Succeeded : ActionResult::Failed;
        }

        /** @brief 화면 카메라의 상황을 켜거나 끕니다. 안에 있는 동안만 켜는 것은 `CameraContextVolumeComponent` 다. */
        ActionResult runCameraContext( ActionContext& context, const CameraContextActionParams& params )
        {
            return applyToViewDirectors( context, [&params]( CameraDirectorComponent& director )
            { return director.setContext( params._context, params._bActive ); } );
        }

        /** @brief 화면 카메라의 선택 프리셋을 바꿉니다(문 · 텔레포트의 진입 동작이 쓴다). 지금 시점 규칙이 허용하지 않으면 실패다. 안에 있는 동안만 바꾸는 것은 `CameraContextVolumeComponent` 다. */
        ActionResult runCameraPreset( ActionContext& context, const CameraPresetActionParams& params )
        {
            return applyToViewDirectors( context, [&params]( CameraDirectorComponent& director )
            { return director.selectPreset( params._preset.key() ); } );
        }
    } // namespace

    SW_GAME_ACTION( CameraContext, "camera.context", CameraContextActionParams, &runCameraContext );
    SW_GAME_ACTION( CameraPreset, "camera.preset", CameraPresetActionParams, &runCameraPreset );
} // namespace sw

#include "CameraGameActions.cpp.gen.inl"
