#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct PawnDevEntries
     * @brief `PawnComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct PawnDevEntries final : DevEntryExtension<PawnDevEntries, PawnComponent>
    {
        REFLECT_BODY();

        /** @brief 이 폰을 쥔 조종자 오브젝트의 이름입니다. 아무도 쥐지 않았으면 `none` 입니다(탈것을 모는 동안의 조종자는 보지 않는다). */
        FUNCTION( Watch = "Pawn.Controller", Tooltip = "Name of the object whose controller possesses the pawn on target, none when free" )
        string describeController() const
        {
            const GameObjectManager* const   pManager    = getTarget().findManager();
            const ControllerComponent* const pController = pManager != nullptr ? pManager->resolveComponent( getTarget().getController() ) : nullptr;
            return pController != nullptr ? string( pController->getOwner().getName().c_str() ) : string( "none" );
        }
    };
} // namespace sw

#include "PawnDevEntries.cpp.gen.inl"
