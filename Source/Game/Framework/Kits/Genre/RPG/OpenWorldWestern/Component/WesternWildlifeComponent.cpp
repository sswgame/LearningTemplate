#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternWildlifeComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternDeedComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

namespace sw
{
    WesternWildlifeComponent::WesternWildlifeComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( true );
    }

    void WesternWildlifeComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const int32 day = GameStateComponent::readDay( getOwner().getManager() );
        if ( day + 1 == _seenDay )
            return;
        context.deferPostTickOnComponent( *this, [day]( WesternWildlifeComponent& self, GameObjectManager& manager )
        { self.advanceTo( manager, day ); } );
    }

    int32 WesternWildlifeComponent::computeReturns( int32 living, int32 used, int32 minLiving, int32 regrowDays, int32 elapsedDays, int32& inoutProgress )
    {
        inoutProgress += MathUtil::max( 0, elapsedDays );
        int32 returned = 0;
        while ( returned < used )
        {
            const int32 interval = living + returned < minLiving ? regrowDays * 2 : regrowDays;
            if ( inoutProgress < interval )
                return returned;
            inoutProgress -= interval;
            ++returned;
        }
        inoutProgress = 0; // 빠진 마리가 없으면 날을 쌓아 두지 않는다
        return returned;
    }

    int32 WesternWildlifeComponent::getLivingCount() const
    {
        const GameObjectManager* const pManager = getOwner().getManager();
        if ( pManager == nullptr )
            return 0;
        int32 living = 0;
        for ( const WesternDeedComponent* pDeed : pManager->getComponentRegistry().getAll<WesternDeedComponent>() )
        {
            if ( pDeed->isHuntOf( _animal.key() ) && pDeed->canUse() )
                ++living;
        }
        return living;
    }

    void WesternWildlifeComponent::advanceTo( GameObjectManager& manager, int32 day )
    {
        const int32 elapsed = _seenDay > 0 ? day + 1 - _seenDay : 0;
        _seenDay            = day + 1;
        vector<WesternDeedComponent*> listUsed;
        for ( WesternDeedComponent* pDeed : manager.getComponentRegistry().getAll<WesternDeedComponent>() )
        {
            if ( pDeed->isHuntOf( _animal.key() ) && pDeed->canUse() == false )
                listUsed.push_back( pDeed );
        }
        const int32 returned = computeReturns( getLivingCount(), static_cast<int32>( listUsed.size() ), _minLiving, _regrowDays, elapsed, _progressDays );
        for ( int32 index = 0; index < returned; ++index )
        {
            listUsed[static_cast<size_t>( index )]->restore(); // 켜기는 등록부를 다 돈 뒤에 한다
        }
    }
} // namespace sw
