#include "pch.h"

#include "Game/Framework/Client/Panel/PhoneComponent.h"

#include "Core/String/StringBuilder.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

namespace sw
{
    PhoneComponent::PhoneComponent( GameObject& owner )
        : Component{ owner }
        , _listCall{}
        , _openIndex{}
        , _screen{}
    {
        setCanEverTick( false );
    }

    PhoneComponent::~PhoneComponent() = default;

    void PhoneComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _listCall.clear();
        _listCall.resize( _listContact.size() );
        StringBuilder<constant::buffer::kMax256> sourceName;
        sourceName.appendFormat( "phone '%#'", getOwner().getName().c_str() );
        for ( size_t index = 0; index < _listContact.size(); ++index )
        {
            PlayerConditions::compileCalls( _listContact[index]._actions, sourceName.view(), _listCall[index] );
        }
        _openIndex = PawnComponent::findOwnerButton( *this, _openButton );
        setCanEverTick( _openIndex.has_value() );
    }

    void PhoneComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasButtonTriggered( _openIndex ) == false )
            return;
        // 화면을 여는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( PhoneComponent& self, GameObjectManager& )
        { (void)self.openPhone(); } ); // 이미 열려 있으면 아무 일도 없다
    }

    void PhoneComponent::onEndPlay()
    {
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    bool PhoneComponent::openPhone()
    {
        UISubsystem* const pUI = game::findSubsystem<UISubsystem>();
        if ( pUI == nullptr || _screen.find() != nullptr )
            return false;
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::FillRowsDelegate   source = SW_DELEGATE_METHOD( RowPanelScreen::FillRowsDelegate, &PhoneComponent::populateRows, this );
        const RowPanelScreen::RowClickedDelegate action = SW_DELEGATE_METHOD( RowPanelScreen::RowClickedDelegate, &PhoneComponent::handleRow, this );
        _screen                                         = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    bool PhoneComponent::isAvailable( const PhoneContact& contact ) const
    {
        if ( contact._requiredFlag.isValid() == false )
            return true;
        const GameStateComponent* const pWorld = GameStateComponent::findOpen( getOwner().getManager() );
        return pWorld != nullptr && pWorld->getFlags().hasFlag( contact._requiredFlag );
    }

    void PhoneComponent::populateRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        for ( const PhoneContact& contact : _listContact )
        {
            PanelRow row{ contact._name, hashed_string{}, hashed_string( PanelRow::kIndexed ) }; // 표식이 없으면 줄 단추가 꺼진 채라 눌리지 않는다
            row._bEnabled = isAvailable( contact );
            outListRow.push_back( std::move( row ) );
        }
    }

    bool PhoneComponent::callContact( int32 index )
    {
        const bool bKnown = 0 <= index && static_cast<size_t>( index ) < _listCall.size() && _listCall.size() == _listContact.size();
        if ( bKnown == false || isAvailable( _listContact[static_cast<size_t>( index )] ) == false )
            return false;
        ++_callCount;
        PlayerConditions::invokeForPlayer( getOwner(), getOwner().getManager(), _listCall[static_cast<size_t>( index )] );
        return true;
    }

    void PhoneComponent::handleRow( int32 row )
    {
        (void)callContact( row ); // 꺼 둔 줄은 눌리지 않는다
    }
} // namespace sw
