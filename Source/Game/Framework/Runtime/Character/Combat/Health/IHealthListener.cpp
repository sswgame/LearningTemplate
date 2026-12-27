#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Health/IHealthListener.h"

#include "Core/Container/vector.h"

#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    void IHealthListener::broadcast( const GameObject& owner, const HealthChangedEvent& event )
    {
        small_vector<IHealthListener*, 4> listeners;
        owner.findInterfaces<IHealthListener>( listeners );
        for ( IHealthListener* pListener : listeners )
        {
            pListener->onHealthChanged( event );
        }
    }
} // namespace sw
