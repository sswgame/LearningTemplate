#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/StrangerBond.h"

#include "Core/Algorithm/VectorUtil.h"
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

    void StrangerPairSet::update( const StrangerBondRules& rules, const vector<StrangerCandidate>& listCandidate, GameSeconds frameTime )
    {
        VectorUtil::removeIf( _listPair, [&]( Pair& pair )
        {
            const StrangerCandidate* pFirst  = VectorUtil::findBy<&StrangerCandidate::_id>( listCandidate, pair._first );
            const StrangerCandidate* pSecond = VectorUtil::findBy<&StrangerCandidate::_id>( listCandidate, pair._second );
            if ( pFirst == nullptr || pSecond == nullptr )
                return true;
            pair._distance = ( pSecond->_position - pFirst->_position ).getLength();
            return pair._distance > rules._pairRange;
        } );
        vector<float3> listPosition;
        vector<int32>  listID;
        for ( const StrangerCandidate& candidate : listCandidate )
        {
            if ( findPair( candidate._id ) != nullptr )
                continue;
            listPosition.clear();
            listID.clear();
            for ( const StrangerCandidate& other : listCandidate )
            {
                if ( other._id == candidate._id || findPair( other._id ) != nullptr )
                    continue;
                listPosition.push_back( other._position );
                listID.push_back( other._id );
            }
            const optional<int32> found = StrangerBond::findPartner( rules, candidate._position, listPosition );
            if ( found.has_value() == false )
                continue;
            Pair pair;
            pair._first    = candidate._id;
            pair._second   = listID[static_cast<size_t>( *found )];
            pair._distance = ( listPosition[static_cast<size_t>( *found )] - candidate._position ).getLength();
            _listPair.push_back( pair );
        }
        for ( Pair& pair : _listPair )
        {
            pair._bond.update( rules, pair._distance, frameTime );
            pair._firstPingWait  = MathUtil::max( 0.0f, pair._firstPingWait - frameTime.count() );
            pair._secondPingWait = MathUtil::max( 0.0f, pair._secondPingWait - frameTime.count() );
        }
    }

    bool StrangerPairSet::ping( const StrangerBondRules& rules, int32 id )
    {
        for ( Pair& pair : _listPair )
        {
            if ( pair._first != id && pair._second != id )
                continue;
            float32& wait = pair._first == id ? pair._firstPingWait : pair._secondPingWait;
            if ( wait > 0.0f )
                return false;
            wait = rules._pingCooldown.toSecondsFloat32();
            pair._bond.ping( rules, pair._first == id ? 0 : 1, pair._distance );
            return true;
        }
        return false;
    }

    StrangerPartnerView StrangerPairSet::describe( int32 id ) const
    {
        StrangerPartnerView view;
        const Pair* const   pPair = findPair( id );
        if ( pPair == nullptr )
            return view;
        const int32 who     = pPair->_first == id ? 0 : 1;
        view._myEnergy      = static_cast<int32>( pPair->_bond.getEnergy( who ) );
        view._partnerEnergy = static_cast<int32>( pPair->_bond.getEnergy( 1 - who ) );
        view._pingCount     = pPair->_bond.getPingCount();
        view._bPaired       = true;
        return view;
    }

    const StrangerPairSet::Pair* StrangerPairSet::findPair( int32 id ) const
    {
        for ( const Pair& pair : _listPair )
        {
            if ( pair._first == id || pair._second == id )
                return &pair;
        }
        return nullptr;
    }
} // namespace sw
