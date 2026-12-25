#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternWildlifeComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternInteractionComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

#include <algorithm>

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
        if ( day + 1 == _seenDay && _placedCount == _migrationCount )
            return;
        context.deferPostTickOnComponent( *this, []( WesternWildlifeComponent& self, GameObjectManager& manager )
        { self.advanceToToday( manager ); } );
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

    void WesternWildlifeComponent::computeDays( const vector<WesternHabitat>& listHabitat, const WesternHerdRules& rules, bool bPredators, int32 elapsedDays,
                                                WesternHerdState& inoutState )
    {
        const int32 habitatCount = static_cast<int32>( listHabitat.size() );
        if ( static_cast<int32>( inoutState._listFood.size() ) != habitatCount )
        {
            inoutState._listFood.clear();
            for ( const WesternHabitat& habitat : listHabitat )
            {
                inoutState._listFood.push_back( habitat._foodMax );
            }
            inoutState._habitat = 0;
        }
        for ( int32 day = 0; day < elapsedDays; ++day )
        {
            if ( habitatCount > 0 )
            {
                int32& food = inoutState._listFood[static_cast<size_t>( inoutState._habitat )];
                food        = MathUtil::max( 0, food - inoutState._living * rules._foodPerAnimal );
            }
            const bool bHunted = bPredators && rules._predationDays > 0;
            if ( bHunted == false )
            {
                inoutState._predationProgress = 0;
            }
            else if ( inoutState._living > 0 && ++inoutState._predationProgress >= rules._predationDays )
            {
                inoutState._predationProgress = 0;
                --inoutState._living;
                ++inoutState._used;
            }
            int32 best = inoutState._habitat;
            for ( int32 index = 0; index < habitatCount; ++index )
            {
                const WesternHabitat& habitat = listHabitat[static_cast<size_t>( index )];
                int32&                food    = inoutState._listFood[static_cast<size_t>( index )];
                food                          = MathUtil::min( habitat._foodMax, food + habitat._foodPerDay );
                if ( food > inoutState._listFood[static_cast<size_t>( best )] )
                    best = index;
            }
            bool bFed = true;
            if ( habitatCount > 0 )
            {
                const bool bShort = inoutState._listFood[static_cast<size_t>( inoutState._habitat )] < inoutState._living * rules._foodPerAnimal;
                if ( bShort && best != inoutState._habitat )
                {
                    inoutState._habitat = best;
                    ++inoutState._migrationCount;
                }
                bFed = inoutState._listFood[static_cast<size_t>( inoutState._habitat )] > 0;
            }
            if ( bFed == false )
                continue; // 굶는 무리는 새끼를 늘리지 않는다
            const int32 returned = computeReturns( inoutState._living, inoutState._used, rules._minLiving, rules._regrowDays, 1, inoutState._returnProgress );
            inoutState._living += returned;
            inoutState._used -= returned;
        }
    }

    int32 WesternWildlifeComponent::countLiving( const hashed_string& animal ) const
    {
        const GameObjectManager* const pManager = getOwner().getManager();
        if ( pManager == nullptr )
            return 0;
        int32 living = 0;
        for ( const WesternInteractionComponent* pDeed : pManager->getComponentRegistry().getAll<WesternInteractionComponent>() )
        {
            if ( pDeed->isHuntOf( animal ) && pDeed->canUse() )
                ++living;
        }
        return living;
    }

    void WesternWildlifeComponent::advanceToToday( GameObjectManager& manager )
    {
        const int32 day     = GameStateComponent::readDay( &manager );
        const int32 elapsed = _seenDay > 0 ? day + 1 - _seenDay : 0;
        _seenDay            = day + 1;

        vector<WesternInteractionComponent*> listLiving;
        vector<WesternInteractionComponent*> listUsed;
        for ( WesternInteractionComponent* pDeed : manager.getComponentRegistry().getAll<WesternInteractionComponent>() )
        {
            if ( pDeed->isHuntOf( _animal.key() ) == false )
                continue;
            if ( pDeed->canUse() )
                listLiving.push_back( pDeed );
            else
                listUsed.push_back( pDeed );
        }

        WesternHerdState state;
        state._listFood          = _listFood;
        state._living            = static_cast<int32>( listLiving.size() );
        state._used              = static_cast<int32>( listUsed.size() );
        state._habitat           = _habitat;
        state._returnProgress    = _progressDays;
        state._predationProgress = _predationProgress;
        state._migrationCount    = _migrationCount;
        const WesternHerdRules rules{ _foodPerAnimal, _predationDays, _minLiving, _regrowDays };
        computeDays( _listHabitat, rules, countLiving( _predator.key() ) > 0, elapsed, state );
        _listFood          = state._listFood;
        _habitat           = state._habitat;
        _progressDays      = state._returnProgress;
        _predationProgress = state._predationProgress;
        _migrationCount    = state._migrationCount;

        // 켜고 끄기는 등록부를 다 돈 뒤에 한다
        const int32 change = state._living - static_cast<int32>( listLiving.size() );
        for ( int32 index = 0; index < change; ++index )
        {
            listUsed[static_cast<size_t>( index )]->restore();
        }
        for ( int32 index = 0; index < -change; ++index )
        {
            listLiving[static_cast<size_t>( index )]->takeByPredator();
        }
        if ( _placedCount != _migrationCount )
            placeHerd( manager );
    }

    void WesternWildlifeComponent::placeHerd( GameObjectManager& manager )
    {
        _placedCount = _migrationCount;
        if ( _habitat >= static_cast<int32>( _listHabitat.size() ) )
            return;
        vector<WesternInteractionComponent*> listHerd;
        for ( WesternInteractionComponent* pDeed : manager.getComponentRegistry().getAll<WesternInteractionComponent>() )
        {
            if ( pDeed->isHuntOf( _animal.key() ) )
                listHerd.push_back( pDeed );
        }
        // 등록 차례는 판마다 다를 수 있다 — 오브젝트 id 차례로 세워 같은 동물이 같은 자리에 선다
        std::sort( listHerd.begin(), listHerd.end(), []( const WesternInteractionComponent* pLeft, const WesternInteractionComponent* pRight )
        { return pLeft->getOwner().getObjectID() < pRight->getOwner().getObjectID(); } );
        const float3 center = _listHabitat[static_cast<size_t>( _habitat )]._position;
        for ( size_t index = 0; index < listHerd.size(); ++index )
        {
            SceneComponent* const pRoot = listHerd[index]->getOwner().getPrimarySceneComponent();
            if ( pRoot != nullptr )
                pRoot->teleportTo( center + float3( _spacing * static_cast<float32>( index ), 0.0f, 0.0f ), TeleportType::ResetPhysics );
        }
    }
} // namespace sw
