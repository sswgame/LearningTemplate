#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/ProjectileCaptureSource.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/TurretComponent.h"

namespace sw
{
    void ProjectileCaptureSource::setOwner( int32 team, ProjectileTargetID owner )
    {
        _team  = team;
        _owner = owner;
    }

    void ProjectileCaptureSource::capture( GameObjectManager& manager, const float3& center, float32 radius, uint32 maxCount, vector<CapturedObject>& outListTaken )
    {
        uint32 remaining = maxCount;
        manager.forEachActiveRegistered<TurretComponent>( _listHandleScratch, [this, &center, radius, &remaining, &outListTaken]( TurretComponent& turret )
        {
            const bool bExcluded = turret.getShotTags().hasAnyTag( _excludedTags );
            if ( remaining == 0 || bExcluded )
                return;
            remaining -= turret.takeProjectiles( center, radius, remaining, _listTakeScratch );
            for ( const ProjectileState& shot : _listTakeScratch )
            {
                const uint32 heldID = _held.spawn( shot );
                outListTaken.push_back( CapturedObject{ shot._position, shot._velocity, heldID } );
            }
        } );
    }

    bool ProjectileCaptureSource::drive( GameObjectManager& /*manager*/, uint64 key, const float3& position )
    {
        for ( ProjectileState& shot : _held.getMutableProjectiles() )
        {
            if ( shot._id == key )
            {
                shot._previousPosition = shot._position;
                shot._position         = position;
                return true;
            }
        }
        return false;
    }

    void ProjectileCaptureSource::release( GameObjectManager& /*manager*/, uint64 key, const float3& position, const float3& velocity )
    {
        for ( ProjectileState& shot : _held.getMutableProjectiles() )
        {
            if ( shot._id != key )
                continue;
            ProjectileState thrown   = shot;
            thrown._position         = position;
            thrown._previousPosition = position;
            thrown._velocity         = velocity;
            thrown._team             = _team;
            thrown._owner            = _owner;
            thrown._target           = ProjectileTargetID{};
            thrown._turnRate         = _turnRate;
            thrown._travelled        = 0.0f;
            thrown._age              = 0.0f;
            thrown._bReflected       = SW_TRUE;
            thrown.clearHits();
            (void)_released.spawn( thrown );
            shot._bAlive = SW_FALSE;
        }
        _held.removeDead();
    }
} // namespace sw
