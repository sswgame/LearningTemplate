#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/BarricadeComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"

namespace sw
{
    BarricadeComponent::BarricadeComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void BarricadeComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        showState();
    }

    void BarricadeComponent::damage( float32 amount )
    {
        _damageTaken = MathUtil::min( _maxHealth, _damageTaken + amount );
        showState();
    }

    void BarricadeComponent::repair( float32 amount )
    {
        DepletingValue::take( _damageTaken, amount );
        _pileHeight = 0.0f;
        showState();
    }

    void BarricadeComponent::showState()
    {
        GimmickUtil::setBodyActive( getOwner(), isStanding(), this );
    }
} // namespace sw
