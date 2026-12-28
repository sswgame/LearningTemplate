#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/Component/PreparedMatchGameModeComponent.h"

namespace sw
{
    PreparedMatchGameModeComponent::PreparedMatchGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _bPreparing{ SW_TRUE }
        , _reserved{ 0 }
    {
    }

    PreparedMatchGameModeComponent::~PreparedMatchGameModeComponent() = default;

    void PreparedMatchGameModeComponent::depart()
    {
        if ( isPreparing() && startEncounter() )
            _bPreparing = SW_FALSE;
    }

    optional<int32> PreparedMatchGameModeComponent::findPreparing() const
    {
        return isStarted() ? optional<int32>{ _bPreparing == SW_TRUE ? 1 : 0 } : nullopt;
    }

    void PreparedMatchGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( isEncounterOpen() )
        {
            updateEncounter( frameTime );
            return;
        }
        if ( canAutoDepart() && consumeAutoPlayStep( frameTime ) )
            depart();
    }
} // namespace sw
