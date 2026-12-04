#include "pch.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Foundation/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    REFLECT()
    class PersistAcrossScenesComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;
        PersistAcrossScenesComponent();
        ~PersistAcrossScenesComponent() override = default;

        void onBeginPlay() override;

    private:
        PROPERTY()
        uint8 _bPersistent : 1;
    };

    PersistAcrossScenesComponent::PersistAcrossScenesComponent()
        : _bPersistent{ SW_TRUE }
    {
    }

    void PersistAcrossScenesComponent::onBeginPlay()
    {
        Component::onBeginPlay();

        GameObject* pOwner = getOwner();
        if ( pOwner == nullptr )
            return;
        // 씬 매니저가 루트를 씬 전환 너머로 옮겨 심는다(유니티 `Object.PersistAcrossScenes` — 태그를 붙이지 않는다).
        SceneSubsystem* pSceneManager = game::findSubsystem<SceneSubsystem>();
        if ( _bPersistent && pSceneManager != nullptr )
            pSceneManager->markPersistent( pOwner );
    }
} // namespace sw

#include "PersistAcrossScenesComponent.cpp.gen.inl"
