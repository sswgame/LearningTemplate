#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Camera/CameraManagerComponent.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct CameraManagerDevEntries
     * @brief `CameraManagerComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CameraManagerDevEntries final : DevEntryExtension<CameraManagerDevEntries, CameraManagerComponent>
    {
        REFLECT_BODY();

        /** @brief 대기 뷰 카메라 오브젝트의 이름입니다. 대기 뷰가 없거나 그 오브젝트가 사라졌으면 `none` 입니다. */
        FUNCTION( Watch = "CameraManager.PendingCamera", Tooltip = "Name of the object the target's camera manager is about to look through; none without a pending view" )
        string describePendingCamera() const
        {
            const GameObjectManager* const pManager = ReflectedMethod<bool()>::call( getTarget(), "hasPendingView" ) ? getTarget().findManager() : nullptr;
            const GameObject* const        pPending = pManager != nullptr ? pManager->resolveGameObject( getTarget().getPendingView()._camera ) : nullptr;
            return pPending != nullptr ? string( pPending->getName().c_str() ) : string( "none" );
        }
    };
} // namespace sw

#include "CameraManagerDevEntries.cpp.gen.inl"
