#include "pch.h"

#include "Games/Playground/FeatureDemo/TurnOrderDemoComponent.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/Format/FormatDesc.h"
#include "Engine/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        struct TurnOrderDemoComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "FDTO" };
        };
    } // namespace

    TurnOrderDemoComponent::TurnOrderDemoComponent()
        : _mode{ TurnOrderMode::Rounds }
        , _listSpeed{}
        , _previewCount{ 6 }
        , _seed{ 1 }
        , _currentCombatant{ constant::invalid_index::kInt32 }
        , _round{ 0 }
        , _orderText{}
        , _order{}
    {
    }

    TurnOrderDemoComponent::~TurnOrderDemoComponent() = default;

    bool TurnOrderDemoComponent::startGame()
    {
        if ( _listSpeed.empty() )
        {
            SW_LOG_ERROR_ID( "FeatureDemo.TurnOrderNoActors", "Turn order demo needs at least one actor speed" );
            return false;
        }
        _order.initialize( _mode, _seed );
        for ( size_t combatantIndex = 0; combatantIndex < _listSpeed.size(); ++combatantIndex )
        {
            _order.addCombatant( static_cast<int32>( combatantIndex ), _listSpeed[combatantIndex] );
        }
        refreshState();
        return true;
    }

    void TurnOrderDemoComponent::refreshState()
    {
        vector<int32> listCombatant;
        _order.previewOrder( _previewCount, listCombatant );
        StringBuilder<constant::buffer::kMax128> text;
        for ( const int32 combatantID : listCombatant )
        {
            text.appendFormat( "%#%#", text.size() == 0 ? "" : ",", combatantID );
        }
        _orderText = string( text.view() );
        _round     = _order.getRound();
    }

    void TurnOrderDemoComponent::advanceTurn()
    {
        _currentCombatant = _order.next().value_or( constant::invalid_index::kInt32 );
        refreshState();
    }

    void TurnOrderDemoComponent::delayCombatant( int32 combatantID, float32 amount )
    {
        _order.delayCombatant( combatantID, amount );
        refreshState();
    }

    void TurnOrderDemoComponent::setPriority( int32 combatantID, int32 priority )
    {
        _order.setPriority( combatantID, priority );
        _order.restartRound();
        refreshState();
    }

    void TurnOrderDemoComponent::removeCombatant( int32 combatantID )
    {
        _order.removeCombatant( combatantID );
        refreshState();
    }

    void TurnOrderDemoComponent::updateGame( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        (void)deltaTime;
    }

    void TurnOrderDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( TurnOrderDemoComponentInternal::kStateFormat );
        io.value( _order );
    }
} // namespace sw
