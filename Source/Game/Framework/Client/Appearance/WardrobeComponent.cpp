#include "pch.h"

#include "Game/Framework/Client/Appearance/WardrobeComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Appearance/CustomizationScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"

namespace sw
{
    WardrobeComponent::WardrobeComponent( GameObject& owner )
        : Component{ owner }
        , _usedSubscription{}
        , _screen{}
        , _subscriptionTarget{}
    {
        setCanEverTick( false );
    }

    WardrobeComponent::~WardrobeComponent() = default;

    void WardrobeComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription = InteractableComponent::registerCompleted<&WardrobeComponent::handleUsed>( *this );
        if ( _usedSubscription.isActive() == false )
            SW_LOG_ERROR_ID( "Wardrobe.NoInteractable", "Wardrobe '%#' has no InteractableComponent - nothing can open it", getOwnerName().c_str() );
    }

    void WardrobeComponent::onEndPlay()
    {
        _usedSubscription.reset();
        _screen.reset();
        Component::onEndPlay();
    }

    CharacterAppearanceComponent* WardrobeComponent::findAppearance( GameObjectHandle user ) const
    {
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pUser    = pManager != nullptr ? pManager->resolveGameObject( user ) : nullptr;
        return pUser != nullptr ? pUser->getComponent<CharacterAppearanceComponent>() : nullptr;
    }

    void WardrobeComponent::handleUsed( const GameObject& user )
    {
        UISubsystem* const pUI = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        // 화면이 없는 실행(전용 서버 · 헤드리스)은 열 것이 없다.
        const bool bNoUI = pUI == nullptr || pUI->isInitialized() == false;
        if ( bNoUI || _screen.find() != nullptr )
            return;
        _screen = UIOwnedScreen( *pUI, CustomizationScreen::open( *pUI, _screenDocument.path(), *this, user.getHandle() ) );
    }
} // namespace sw
