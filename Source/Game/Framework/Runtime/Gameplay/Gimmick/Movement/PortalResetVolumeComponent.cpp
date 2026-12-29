/**
 * @file PortalResetVolumeComponent.cpp
 * @brief 소멸 그릴입니다(포탈 2). 지나는 포털 총의 포털을 닫고, 지나는 동적 강체는 없앱니다(들고 지름길로 넘기지 못하게).
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/PortalLauncherComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class PortalResetVolumeComponent
     * @brief 같은 오브젝트의 트리거 볼륨에 든 것에 듭니다. 포털 총을 든 것은 남기고, 그 밖의 동적 강체는 오브젝트를 끕니다. 서버가 판정합니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Portal Fizzler", Tooltip = "Closes the portals of a passing portal gun and dissolves passing rigid bodies" )
    class PortalResetVolumeComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        explicit PortalResetVolumeComponent( GameObject& owner );
        ~PortalResetVolumeComponent() override = default;

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        PROPERTY( RuntimeState, Category = "Fizzler", DisplayName = "Dissolved Count", Tooltip = "Runtime" )
        int32 _dissolvedCount{ 0 };
    };

    PortalResetVolumeComponent::PortalResetVolumeComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Server )
    {
        setOnce( false );
    }

    bool PortalResetVolumeComponent::onVolumeActivated( const GameObject& activator )
    {
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pTarget  = pManager != nullptr ? pManager->resolveGameObject( activator.getHandle() ) : nullptr;
        if ( pTarget == nullptr )
            return false;
        if ( PortalLauncherComponent* const pGun = pTarget->getComponent<PortalLauncherComponent>() )
        {
            pGun->close();
            return true;
        }
        const RigidBodyComponent* const pBody = pTarget->getComponent<RigidBodyComponent>();
        if ( pBody == nullptr || pBody->getBodyType() != PhysicsBodyType::Dynamic )
            return false;
        pTarget->setActive( false );
        ++_dissolvedCount;
        return true;
    }
} // namespace sw

#include "PortalResetVolumeComponent.cpp.gen.inl"
