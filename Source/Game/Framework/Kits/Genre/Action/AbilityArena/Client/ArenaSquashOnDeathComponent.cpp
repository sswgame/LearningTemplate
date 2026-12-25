#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Client/ArenaSquashOnDeathComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaUnitComponent.h"

namespace sw
{
    ArenaSquashOnDeathComponent::ArenaSquashOnDeathComponent( GameObject& owner )
        : Component{ owner }
        , _spawnScale{}
        , _transform{}
    {
    }

    void ArenaSquashOnDeathComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const ArenaUnitComponent* const pUnit = getOwner().getComponent<ArenaUnitComponent>();
        if ( pUnit != nullptr && pUnit->getDeathRemainRatio() < 1.0f )
            squash( pUnit->getDeathRemainRatio() );
    }

    SpawnStateReset ArenaSquashOnDeathComponent::resetToSpawnState()
    {
        MeshComponent* const pMesh = getOwner().getComponent<MeshComponent>();
        if ( _spawnScale.has_value() && pMesh != nullptr )
            pMesh->setLocalScale( *_spawnScale );
        _spawnScale.reset();
        return SpawnStateReset::Reset;
    }

    void ArenaSquashOnDeathComponent::squash( float32 remainRatio )
    {
        if ( _spawnScale.has_value() == false || _transform.isTargetAlive() == false )
        {
            MeshComponent* const pMesh = getOwner().getComponent<MeshComponent>();
            if ( pMesh == nullptr )
                return;
            if ( _spawnScale.has_value() == false )
                _spawnScale = pMesh->getLocalScale();
            _transform.link( *pMesh );
        }
        _transform.setLocalScale( float3{ _spawnScale->_x, _spawnScale->_y * MathUtil::max( _minSquashRatio, remainRatio ), _spawnScale->_z } );
    }
} // namespace sw
