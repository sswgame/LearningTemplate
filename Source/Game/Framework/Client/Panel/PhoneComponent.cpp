#include "pch.h"

#include "Game/Framework/Client/Panel/PhoneComponent.h"

#include "Core/String/StringBuilder.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

namespace sw
{
    PhoneComponent::PhoneComponent( GameObject& owner )
        : ButtonRowPanelComponent{ owner }
        , _listCall{}
    {
    }

    PhoneComponent::~PhoneComponent() = default;

    void PhoneComponent::onBeginPlay()
    {
        ButtonRowPanelComponent::onBeginPlay();
        _listCall.clear();
        _listCall.resize( _listContact.size() );
        StringBuilder<constant::buffer::kMax256> sourceName;
        sourceName.appendFormat( "phone '%#'", getOwner().getName().c_str() );
        for ( size_t index = 0; index < _listContact.size(); ++index )
        {
            (void)PlayerConditions::compileCalls( _listContact[index]._actions, sourceName.view(), _listCall[index] ); // 틀린 호출은 오류 로그가 알린다
        }
    }

    bool PhoneComponent::openPhone()
    {
        UISubsystem* const pUI = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        if ( pUI == nullptr || hasOpenScreen() )
            return false;
        return openPanelScreen<&PhoneComponent::populateRows, &PhoneComponent::handleRow>( *pUI, *this );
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
