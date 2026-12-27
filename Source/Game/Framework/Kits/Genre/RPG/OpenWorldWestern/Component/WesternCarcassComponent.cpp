#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternCarcassComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    void WesternCarcassComponent::place( const WesternCarcass& carcass )
    {
        _carcass = carcass;
        getOwner().setActive( true );
    }

    void WesternCarcassComponent::clear()
    {
        _carcass = WesternCarcass{};
        getOwner().setActive( false );
    }

    void WesternCarcassComponent::addGameHours( float32 gameHours )
    {
        if ( hasCarcass() )
            WesternCarcass::ageCarcass( _carcass, gameHours );
    }
} // namespace sw
