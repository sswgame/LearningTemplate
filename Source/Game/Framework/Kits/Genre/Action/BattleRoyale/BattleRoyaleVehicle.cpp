#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleVehicle.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Physics/PhysicsBodyDesc.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleDamageSummary.h"

namespace sw
{
    BattleRoyaleVehicle BattleRoyaleVehicle::makeAt( const BattleRoyaleVehicleDef& def, const float2& position )
    {
        BattleRoyaleVehicle vehicle;
        vehicle._position = position;
        vehicle._fuel     = def._fuel;
        vehicle._listTireDamage.resize( kTireCount, 0.0f );
        return vehicle;
    }

    bool BattleRoyaleVehicle::board( int32 person, const BattleRoyaleVehicleDef& def )
    {
        if ( isOccupant( person ) || countOccupants() >= def._seats )
            return false;
        if ( _driver < 0 )
            _driver = person;
        else
            _listPassenger.push_back( person );
        return true;
    }

    bool BattleRoyaleVehicle::leave( int32 person )
    {
        if ( _driver == person )
        {
            _driver = constant::invalid_index::kInt32;
            return true;
        }
        const size_t before = _listPassenger.size();
        (void)VectorUtil::removeIf( _listPassenger, [person]( int32 other )
        { return other == person; } );
        return _listPassenger.size() != before;
    }

    bool BattleRoyaleVehicle::switchSeat( int32 person )
    {
        if ( _driver == person )
        {
            _driver = constant::invalid_index::kInt32;
            _listPassenger.push_back( person );
            return true;
        }
        if ( _driver >= 0 || leave( person ) == false )
            return false;
        _driver = person;
        return true;
    }

    bool BattleRoyaleVehicle::isOccupant( int32 person ) const
    {
        if ( _driver == person )
            return true;
        for ( const int32 passenger : _listPassenger )
        {
            if ( passenger == person )
                return true;
        }
        return false;
    }

    int32 BattleRoyaleVehicle::countBrokenTires( const BattleRoyaleVehicleDef& def ) const
    {
        int32 count = 0;
        for ( const float32 damage : _listTireDamage )
        {
            count += damage >= def._partHealth ? 1 : 0;
        }
        return count;
    }

    float32 BattleRoyaleVehicle::computeSpeed( const BattleRoyaleVehicleDef& def ) const
    {
        if ( _fuel <= 0.0f )
            return 0.0f;
        VehicleDamageSummary summary;
        summary._engineStage = computeVehiclePartStage( _engineDamage, def._partHealth * 0.5f, def._partHealth );
        for ( size_t tire = 0; tire < _listTireDamage.size(); ++tire )
        {
            if ( _listTireDamage[tire] < def._partHealth )
                continue;
            ++( tire < static_cast<size_t>( kTireCount / 2 ) ? summary._brokenLeftWheels : summary._brokenRightWheels );
        }
        return def._speed * summary.computeDriveModifier()._throttleScale;
    }

    void BattleRoyaleVehicle::consumeFuel( const BattleRoyaleVehicleDef& def, float32 distance )
    {
        _fuel = MathUtil::max( 0.0f, _fuel - distance * def._fuelPerMeter );
    }

    void BattleRoyaleVehicle::addFuel( const BattleRoyaleVehicleDef& def, float32 amount )
    {
        _fuel = MathUtil::min( def._fuel, _fuel + amount );
    }

    void BattleRoyaleVehicle::applyHit( const BattleRoyaleVehicleDef& def, float32 amount, DeterministicRandom32& random )
    {
        const int32    tireCount = static_cast<int32>( _listTireDamage.size() );
        const int32    part      = random.nextInt( 0, tireCount ); // 마지막 번호가 엔진
        float32* const pPart     = part < tireCount ? &_listTireDamage[static_cast<size_t>( part )] : &_engineDamage;
        *pPart                   = MathUtil::min( def._partHealth, *pPart + amount );
    }

    void BattleRoyaleVehicle::applyZoneDamage( const BattleRoyaleVehicleDef& def, float32 deltaTime, DeterministicRandom32& random )
    {
        _fuel = MathUtil::max( 0.0f, _fuel - def._zoneFuelLeak * deltaTime );
        applyHit( def, def._zoneDamage * deltaTime, random );
    }
} // namespace sw
