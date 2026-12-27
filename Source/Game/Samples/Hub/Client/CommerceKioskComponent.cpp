#include "pch.h"

#include "Game/Samples/Hub/Client/CommerceKioskComponent.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Samples/Hub/FeatureDemo/CommerceDemoComponent.h"

namespace sw
{
    CommerceKioskComponent::CommerceKioskComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
    {
        setCanEverTick( false );
    }

    CommerceKioskComponent::~CommerceKioskComponent() = default;

    void CommerceKioskComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _type.empty() )
            return; // 개발 명령으로만 여는 창구다
        _usedSubscription = InteractableComponent::registerCompleted<&CommerceKioskComponent::handleUsed>( *this );
        if ( _usedSubscription.isActive() == false )
            SW_LOG_ERROR_ID( "CommerceCounter.NoInteractable", "Commerce counter '%#' has no InteractableComponent - nothing can open it", getOwnerName().c_str() );
    }

    void CommerceKioskComponent::onEndPlay()
    {
        _usedSubscription.reset();
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    bool CommerceKioskComponent::openPanel( const hashed_string& type )
    {
        UISubsystem* const           pUI    = game::findSubsystem<UISubsystem>();
        CommerceDemoComponent* const pDemo  = findDemo();
        const bool                   bReady = pUI != nullptr && pDemo != nullptr;
        if ( bReady == false || pDemo->selectKiosk( type, _place ) == false )
            return false;
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::FillRowsDelegate   source = SW_DELEGATE_METHOD( RowPanelScreen::FillRowsDelegate, &CommerceKioskComponent::populateRows, this );
        const RowPanelScreen::RowClickedDelegate action = SW_DELEGATE_METHOD( RowPanelScreen::RowClickedDelegate, &CommerceKioskComponent::handleRow, this );
        _screen                                         = UIOwnedScreen{};
        _screen                                         = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    CommerceDemoComponent* CommerceKioskComponent::findDemo() const
    {
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pObject  = pManager != nullptr ? pManager->findGameObjectByName( _demoName ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<CommerceDemoComponent>() : nullptr;
    }

    void CommerceKioskComponent::handleUsed( const GameObject& /*user*/ )
    {
        if ( openPanel( _type ) == false )
            SW_LOG_WARNING_ID( "CommerceCounter.OpenRefused", "Commerce counter '%#' could not open the '%#' panel", getOwnerName().c_str(), _type.c_str() );
    }

    void CommerceKioskComponent::populateRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        CommerceDemoComponent* const pDemo = findDemo();
        if ( pDemo == nullptr )
            return;
        vector<CommerceKioskRow> listRow;
        pDemo->collectKioskRows( listRow );
        for ( const CommerceKioskRow& row : listRow )
        {
            outListRow.push_back( PanelRow{ row._label, hashed_string{}, row._bEnabled ? hashed_string( PanelRow::kIndexed ) : hashed_string{} } );
        }
    }

    void CommerceKioskComponent::handleRow( int32 row )
    {
        CommerceDemoComponent* const pDemo = findDemo();
        if ( pDemo != nullptr )
            (void)pDemo->pickRow( row ); // 거절된 까닭은 다시 만든 줄의 머리에 보인다
    }
} // namespace sw
