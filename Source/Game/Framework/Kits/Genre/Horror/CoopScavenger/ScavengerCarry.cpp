#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerCarry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    ScavengerCarry::ScavengerCarry()
        : _settings{}
    {
    }

    void ScavengerCarry::initialize( const ScavengerCarryDef& settings )
    {
        _settings = settings;
        _listScrap.clear();
    }

    ScavengerPickupResult ScavengerCarry::evaluatePickup() const
    {
        if ( isHoldingTwoHanded() )
            return ScavengerPickupResult::HandsFull;
        if ( static_cast<int32>( _listScrap.size() ) >= _settings._slotCount )
            return ScavengerPickupResult::SlotsFull;
        return ScavengerPickupResult::Ok;
    }

    ScavengerPickupResult ScavengerCarry::add( const ScavengerScrap& scrap )
    {
        const ScavengerPickupResult result = evaluatePickup();
        if ( result == ScavengerPickupResult::Ok )
            _listScrap.push_back( scrap );
        return result;
    }

    bool ScavengerCarry::tryRemove( uint32 uid, ScavengerScrap& outScrap )
    {
        for ( size_t index = 0; index < _listScrap.size(); ++index )
        {
            if ( _listScrap[index]._uid != uid )
                continue;
            outScrap = _listScrap[index];
            _listScrap.erase( _listScrap.begin() + static_cast<ptrdiff_t>( index ) );
            return true;
        }
        return false;
    }

    void ScavengerCarry::takeAll( vector<ScavengerScrap>& outListScrap )
    {
        outListScrap.insert( outListScrap.end(), _listScrap.begin(), _listScrap.end() );
        _listScrap.clear();
    }

    float32 ScavengerCarry::computeWeight() const
    {
        float32 total = 0.0f;
        for ( const ScavengerScrap& scrap : _listScrap )
        {
            total += scrap._weight;
        }
        return total;
    }

    float32 ScavengerCarry::computeSpeedScale() const
    {
        return MathUtil::max( _settings._minSpeedScale, 1.0f - computeWeight() * _settings._speedPerWeight );
    }

    int32 ScavengerCarry::computeValue() const
    {
        int32 total = 0;
        for ( const ScavengerScrap& scrap : _listScrap )
        {
            total += scrap._value;
        }
        return total;
    }

    bool ScavengerCarry::isHoldingTwoHanded() const
    {
        return VectorUtil::containsBy<&ScavengerScrap::_bTwoHanded>( _listScrap, SW_TRUE );
    }

    void ScavengerCarry::validateRead( ValidationContext& context ) const
    {
        // 고철마다의 범위는 `ScavengerScrap` 칸의 `PROPERTY( Min · Max )` 다.
        if ( static_cast<int32>( _listScrap.size() ) > _settings._slotCount )
            context.addError( "ScavengerCarry.TooManyScraps", "carrying %# scraps in %# slots", _listScrap.size(), _settings._slotCount );
    }

} // namespace sw
