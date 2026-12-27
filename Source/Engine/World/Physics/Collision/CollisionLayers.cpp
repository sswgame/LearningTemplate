#include "pch.h"

#include "Engine/World/Physics/Collision/CollisionLayers.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    CollisionLayers::CollisionLayers()
        : _matrices{}
        , _overlaps{}
    {
        resetDefaults();
    }

    void CollisionLayers::setLayerCollision( uint8 layerA, uint8 layerB, bool bShouldCollide )
    {
        setResponse( layerA, layerB, bShouldCollide ? CollisionResponse::Block : CollisionResponse::Ignore );
    }

    void CollisionLayers::setResponse( uint8 layerA, uint8 layerB, CollisionResponse response )
    {
        if ( layerA >= kLayerCount || layerB >= kLayerCount )
            return;
        const uint32 bitA      = 1u << layerB;
        const uint32 bitB      = 1u << layerA;
        const bool   bCollides = response != CollisionResponse::Ignore;
        const bool   bOverlaps = response == CollisionResponse::Overlap;
        _matrices[layerA]      = bCollides ? ( _matrices[layerA] | bitA ) : ( _matrices[layerA] & ~bitA );
        _matrices[layerB]      = bCollides ? ( _matrices[layerB] | bitB ) : ( _matrices[layerB] & ~bitB );
        _overlaps[layerA]      = bOverlaps ? ( _overlaps[layerA] | bitA ) : ( _overlaps[layerA] & ~bitA );
        _overlaps[layerB]      = bOverlaps ? ( _overlaps[layerB] | bitB ) : ( _overlaps[layerB] & ~bitB );
    }

    CollisionResponse CollisionLayers::getResponse( uint8 layerA, uint8 layerB ) const
    {
        const bool bLayerOutside = layerA >= kLayerCount || layerB >= kLayerCount;
        if ( bLayerOutside || ( _matrices[layerA] & ( 1u << layerB ) ) == 0 )
            return CollisionResponse::Ignore;
        return ( _overlaps[layerA] & ( 1u << layerB ) ) != 0 ? CollisionResponse::Overlap : CollisionResponse::Block;
    }

    bool CollisionLayers::shouldCollide( uint8 layerA, uint8 layerB ) const
    {
        if ( layerA >= kLayerCount || layerB >= kLayerCount )
            return false;
        return ( _matrices[layerA] & ( 1u << layerB ) ) != 0;
    }

    uint32 CollisionLayers::getLayerMask( uint8 layer ) const
    {
        if ( layer >= kLayerCount )
            return 0;
        return _matrices[layer];
    }

    uint32 CollisionLayers::getOverlapMask( uint8 layer ) const
    {
        if ( layer >= kLayerCount )
            return 0;
        return _overlaps[layer];
    }

    void CollisionLayers::resetDefaults()
    {
        for ( uint32 layerIndex = 0; layerIndex < kLayerCount; ++layerIndex )
        {
            _matrices[layerIndex] = MathUtil::kMaxUInt32;
            _overlaps[layerIndex] = 0;
        }
    }
} // namespace sw
