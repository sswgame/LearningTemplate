#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Client/ArenaDeathSquashComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaUnitComponent.h"

namespace sw
{
    ArenaDeathSquashComponent::ArenaDeathSquashComponent()
        : _spawnScale{}
    {
        setCanEverTick( true );
    }

    void ArenaDeathSquashComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const ArenaUnitComponent* const pUnit = findSiblingComponent<ArenaUnitComponent>();
        if ( pUnit != nullptr && pUnit->getDeathRemainRatio() < 1.0f )
            squash( pUnit->getDeathRemainRatio() );
    }

    SpawnStateReset ArenaDeathSquashComponent::resetToSpawnState()
    {
        MeshComponent* const pMesh = findSiblingComponent<MeshComponent>();
        if ( _spawnScale.has_value() && pMesh != nullptr )
            pMesh->setLocalScale( *_spawnScale );
        _spawnScale.reset();
        return SpawnStateReset::Reset;
    }

    void ArenaDeathSquashComponent::squash( float32 remainRatio )
    {
        MeshComponent* const pMesh = findSiblingComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return;
        if ( _spawnScale.has_value() == false )
            _spawnScale = pMesh->getLocalScale();
        pMesh->setLocalScale( float3{ _spawnScale->_x, _spawnScale->_y * MathUtil::max( _minSquashRatio, remainRatio ), _spawnScale->_z } );
    }
} // namespace sw
