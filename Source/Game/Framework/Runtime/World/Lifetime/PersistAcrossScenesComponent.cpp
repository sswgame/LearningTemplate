#include "pch.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    REFLECT()
    class PersistAcrossScenesComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;
        explicit PersistAcrossScenesComponent( GameObject& owner );
        ~PersistAcrossScenesComponent() override = default;

        void onBeginPlay() override;

    private:
        PROPERTY()
        uint8 _bPersistent : 1;
    };

    PersistAcrossScenesComponent::PersistAcrossScenesComponent( GameObject& owner )
        : Component{ owner }
        , _bPersistent{ SW_TRUE }
    {
    }

    void PersistAcrossScenesComponent::onBeginPlay()
    {
        Component::onBeginPlay();

        GameObject& owner = getOwner();
        // 씬 매니저가 루트를 씬 전환 너머로 옮겨 심는다(유니티 `Object.PersistAcrossScenes` — 태그를 붙이지 않는다).
        SceneSubsystem* pSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
        if ( _bPersistent && pSceneManager != nullptr )
            pSceneManager->markPersistent( &owner );
    }
} // namespace sw

#include "PersistAcrossScenesComponent.cpp.gen.inl"
