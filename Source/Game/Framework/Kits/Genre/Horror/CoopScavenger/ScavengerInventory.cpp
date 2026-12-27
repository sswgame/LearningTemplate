#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerInventory.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    ScavengerInventory::ScavengerInventory()
        : _settings{}
    {
    }

    void ScavengerInventory::initialize( const ScavengerInventoryDef& settings )
    {
        _settings = settings;
        _listScrap.clear();
    }

    ScavengerPickupResult ScavengerInventory::evaluatePickup() const
    {
        if ( isHoldingTwoHanded() )
            return ScavengerPickupResult::HandsFull;
        if ( static_cast<int32>( _listScrap.size() ) >= _settings._slotCount )
            return ScavengerPickupResult::SlotsFull;
        return ScavengerPickupResult::Ok;
    }

    ScavengerPickupResult ScavengerInventory::add( const ScavengerScrap& scrap )
    {
        const ScavengerPickupResult result = evaluatePickup();
        if ( result == ScavengerPickupResult::Ok )
            _listScrap.push_back( scrap );
        return result;
    }

    bool ScavengerInventory::tryRemove( uint32 uid, ScavengerScrap& outScrap )
    {
        optional<ScavengerScrap> scrap = VectorUtil::extractBy<&ScavengerScrap::_uid>( _listScrap, uid );
        if ( scrap.has_value() == false )
            return false;
        outScrap = std::move( *scrap );
        return true;
    }

    void ScavengerInventory::takeAll( vector<ScavengerScrap>& outListScrap )
    {
        outListScrap.insert( outListScrap.end(), _listScrap.begin(), _listScrap.end() );
        _listScrap.clear();
    }

    float32 ScavengerInventory::computeWeight() const
    {
        float32 total = 0.0f;
        for ( const ScavengerScrap& scrap : _listScrap )
        {
            total += scrap._weight;
        }
        return total;
    }

    float32 ScavengerInventory::computeSpeedScale() const
    {
        return MathUtil::max( _settings._minSpeedScale, 1.0f - computeWeight() * _settings._speedPerWeight );
    }

    int32 ScavengerInventory::computeValue() const
    {
        int32 total = 0;
        for ( const ScavengerScrap& scrap : _listScrap )
        {
            total += scrap._value;
        }
        return total;
    }

    bool ScavengerInventory::isHoldingTwoHanded() const
    {
        return VectorUtil::containsBy<&ScavengerScrap::_bTwoHanded>( _listScrap, SW_TRUE );
    }

    void ScavengerInventory::validateRead( ValidationContext& context ) const
    {
        // 고철마다의 범위는 `ScavengerScrap` 칸의 `PROPERTY( Min · Max )` 다.
        if ( static_cast<int32>( _listScrap.size() ) > _settings._slotCount )
            context.addError( "ScavengerInventory.TooManyScraps", "carrying %# scraps in %# slots", _listScrap.size(), _settings._slotCount );
    }

} // namespace sw
