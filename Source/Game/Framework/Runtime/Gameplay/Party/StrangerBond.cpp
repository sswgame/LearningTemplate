#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/StrangerBond.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    optional<int32> StrangerBond::findPartner( const StrangerBondRules& rules, const float3& position, const vector<float3>& listCandidate )
    {
        optional<int32> best;
        float32         bestDistance = rules._pairRange;
        for ( size_t candidateIndex = 0; candidateIndex < listCandidate.size(); ++candidateIndex )
        {
            const float32 distance = ( listCandidate[candidateIndex] - position ).getLength();
            if ( distance > bestDistance )
                continue;
            bestDistance = distance;
            best         = static_cast<int32>( candidateIndex );
        }
        return best;
    }

    void StrangerBond::addEnergy( float32& energy, const StrangerBondRules& rules, float32 amount )
    {
        energy = MathUtil::min( rules._energyMax, energy + amount );
    }

    void StrangerBond::update( const StrangerBondRules& rules, float32 distance, GameSeconds frameTime )
    {
        if ( distance > rules._warmRange )
            return;
        const float32 amount = rules._warmPerSecond * frameTime.count();
        addEnergy( _myEnergy, rules, amount );
        addEnergy( _strangerEnergy, rules, amount );
    }

    void StrangerBond::ping( const StrangerBondRules& rules, int32 sender, float32 distance )
    {
        ++_pingCount;
        if ( distance <= rules._warmRange )
            addEnergy( sender == 0 ? _strangerEnergy : _myEnergy, rules, rules._pingBonus );
    }

    bool StrangerBond::trySpend( int32 who, float32 amount )
    {
        float32& energy = who == 0 ? _myEnergy : _strangerEnergy;
        if ( amount < 0.0f || energy < amount )
            return false;
        energy -= amount;
        return true;
    }
} // namespace sw
