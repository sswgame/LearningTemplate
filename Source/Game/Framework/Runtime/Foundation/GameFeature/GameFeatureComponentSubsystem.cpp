#include "pch.h"

#include "Game/Framework/Runtime/Foundation/GameFeature/GameFeatureComponentSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Game/Framework/Runtime/Foundation/GameFeature/GameFeatureReceiverComponent.h"
#include "Game/Framework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    GameFeatureComponentSubsystem::GameFeatureComponentSubsystem()
        : _listRule{}
        , _listReceiver{}
        , _ruleIDAllocator{}
    {
    }

    GameFeatureComponentSubsystem::~GameFeatureComponentSubsystem()
    {
        for ( GameFeatureReceiverComponent* pReceiver : _listReceiver )
        {
            pReceiver->linkComponents( nullptr );
        }
    }

    uint32 GameFeatureComponentSubsystem::addRule( const hashed_string& receiver, const hashed_string& componentType, void ( *pConfigure )( Component& ) )
    {
        GameFeatureComponentRule rule;
        rule._ruleID        = _ruleIDAllocator.allocate();
        rule._receiver      = receiver;
        rule._componentType = componentType;
        rule._pConfigure    = pConfigure;
        _listRule.push_back( rule );
        for ( GameFeatureReceiverComponent* pReceiver : _listReceiver )
        {
            if ( pReceiver->getReceiver() == receiver )
                pReceiver->addFeatureComponent( rule );
        }
        return rule._ruleID;
    }

    void GameFeatureComponentSubsystem::removeRule( uint32 ruleID )
    {
        (void)VectorUtil::removeIf( _listRule, [ruleID]( const GameFeatureComponentRule& rule ) // 없는 번호면 붙인 것도 없다
        { return rule._ruleID == ruleID; } );
        for ( GameFeatureReceiverComponent* pReceiver : _listReceiver )
        {
            pReceiver->removeFeatureComponent( ruleID );
        }
    }

    void GameFeatureComponentSubsystem::addReceiver( GameFeatureReceiverComponent& receiver )
    {
        if ( VectorUtil::contains( _listReceiver, &receiver ) )
            return;
        _listReceiver.push_back( &receiver );
        receiver.linkComponents( this );
        for ( const GameFeatureComponentRule& rule : _listRule )
        {
            if ( receiver.getReceiver() == rule._receiver )
                receiver.addFeatureComponent( rule );
        }
    }

    void GameFeatureComponentSubsystem::removeReceiver( const GameFeatureReceiverComponent& receiver )
    {
        (void)VectorUtil::removeIf( _listReceiver, [&receiver]( const GameFeatureReceiverComponent* pOther ) // 두 번 빼도 된다
        { return pOther == &receiver; } );
    }

    uint32 GameFeatureComponentSubsystem::countAddedComponents() const
    {
        uint32 count = 0;
        for ( const GameFeatureReceiverComponent* pReceiver : _listReceiver )
        {
            count += pReceiver->getAddedCount();
        }
        return count;
    }
} // namespace sw
