#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/RPGSystemsDemoComponent.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

namespace sw
{
    RPGSystemsDemoComponent::RPGSystemsDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
    {
    }

    RPGSystemsDemoComponent::~RPGSystemsDemoComponent() = default;

    bool RPGSystemsDemoComponent::startGame()
    {
        if ( loadRequired( _elementChart.path(), _pChart ) == false )
            return false;
        _draw.setSeed( _seed );
        _optionRandom.setSeed( _seed );
        return true;
    }

    void RPGSystemsDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( kStateFormat ); // 진행은 상태 칸이라 `reflectedAs` 가 싣는다
    }
} // namespace sw
