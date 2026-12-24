#include "pch.h"

#include "Game/Samples/Hub/Client/CommerceCounterComponent.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Samples/Hub/FeatureDemo/CommerceDemoComponent.h"

namespace sw
{
    CommerceCounterComponent::CommerceCounterComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
    {
        setCanEverTick( false );
    }

    CommerceCounterComponent::~CommerceCounterComponent() = default;

    void CommerceCounterComponent::onEndPlay()
    {
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    bool CommerceCounterComponent::openPanel( const hashed_string& kind )
    {
        UISubsystem* const           pUI    = game::findSubsystem<UISubsystem>();
        CommerceDemoComponent* const pDemo  = getOwner().getComponent<CommerceDemoComponent>();
        const bool                   bReady = pUI != nullptr && pDemo != nullptr;
        if ( bReady == false || pDemo->selectCounter( kind ) == false )
            return false;
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::RowSource source = SW_DELEGATE_METHOD( RowPanelScreen::RowSource, &CommerceCounterComponent::buildRows, this );
        const RowPanelScreen::RowAction action = SW_DELEGATE_METHOD( RowPanelScreen::RowAction, &CommerceCounterComponent::handleRow, this );
        _screen                                = UIOwnedScreen{};
        _screen                                = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    void CommerceCounterComponent::buildRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        CommerceDemoComponent* const pDemo = getOwner().getComponent<CommerceDemoComponent>();
        if ( pDemo == nullptr )
            return;
        vector<CommerceCounterRow> listRow;
        pDemo->buildCounter( listRow );
        for ( const CommerceCounterRow& row : listRow )
        {
            outListRow.push_back( PanelRow{ row._label, hashed_string{}, row._bEnabled ? 1 : 0 } );
        }
    }

    void CommerceCounterComponent::handleRow( int32 row )
    {
        CommerceDemoComponent* const pDemo = getOwner().getComponent<CommerceDemoComponent>();
        if ( pDemo != nullptr )
            (void)pDemo->pickRow( row ); // 거절된 까닭은 다시 만든 줄의 머리에 보인다
    }
} // namespace sw
