#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/TurnOrderDemoComponent.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        struct TurnOrderDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDTO" };
        };
    } // namespace

    TurnOrderDemoComponent::TurnOrderDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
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
        StringUtil::appendJoined( text, listCombatant, "," ); // StringBuilder::append( int32 ) 가 수를 바로 쓴다
        _orderText = text.toString();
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

    void TurnOrderDemoComponent::updateGame( GameSeconds /*frameTime*/ )
    {
        // 순서는 명령으로만 바뀐다
    }

    void TurnOrderDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( TurnOrderDemoComponentInternal::kStateFormat ); // 순서는 상태 칸이라 `reflectedAs` 가 싣는다
    }
} // namespace sw
