#include "pch.h"

#include "Engine/World/Physics/Collision/PhysicsPairFilter.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    PhysicsPairFilter::PhysicsPairFilter()
        : _mapBodyToDisabled{}
    {
    }

    void PhysicsPairFilter::setPairCollisionEnabled( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB, bool bCollide )
    {
        const bool bInvalidPair = bodyA == bodyB || bodyA.isValid() == false || bodyB.isValid() == false;
        if ( bInvalidPair )
            return;
        const uint64 keyA = bodyA.getPacked();
        const uint64 keyB = bodyB.getPacked();
        if ( bCollide )
        {
            unordered_map<uint64, vector<uint64>>::iterator iterA = _mapBodyToDisabled.find( keyA );
            if ( iterA != _mapBodyToDisabled.end() )
            {
                (void)VectorUtil::removeSingleSwap( iterA->second, keyB ); // 없으면 지울 것이 없다
                if ( iterA->second.empty() )
                    _mapBodyToDisabled.erase( iterA );
            }
            unordered_map<uint64, vector<uint64>>::iterator iterB = _mapBodyToDisabled.find( keyB );
            if ( iterB != _mapBodyToDisabled.end() )
            {
                (void)VectorUtil::removeSingleSwap( iterB->second, keyA ); // 없으면 지울 것이 없다
                if ( iterB->second.empty() )
                    _mapBodyToDisabled.erase( iterB );
            }
            return;
        }
        vector<uint64>& listA = _mapBodyToDisabled[keyA];
        VectorUtil::addUnique( listA, keyB );
        vector<uint64>& listB = _mapBodyToDisabled[keyB];
        VectorUtil::addUnique( listB, keyA );
    }

    bool PhysicsPairFilter::canCollide( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB ) const
    {
        if ( _mapBodyToDisabled.empty() )
            return true;
        unordered_map<uint64, vector<uint64>>::const_iterator iter = _mapBodyToDisabled.find( bodyA.getPacked() );
        if ( iter == _mapBodyToDisabled.end() )
            return true;
        return VectorUtil::contains( iter->second, bodyB.getPacked() ) == false;
    }

    void PhysicsPairFilter::removeBodies( span<const PhysicsBodyHandle> listBody )
    {
        for ( const PhysicsBodyHandle& body : listBody )
        {
            unordered_map<uint64, vector<uint64>>::iterator iter = _mapBodyToDisabled.find( body.getPacked() );
            if ( iter == _mapBodyToDisabled.end() )
                continue;
            const vector<uint64> listOther = std::move( iter->second ); // 아래에서 항목을 지우므로 사본 대신 넘겨 받는다
            _mapBodyToDisabled.erase( iter );
            for ( const uint64 other : listOther )
            {
                unordered_map<uint64, vector<uint64>>::iterator iterOther = _mapBodyToDisabled.find( other );
                if ( iterOther == _mapBodyToDisabled.end() )
                    continue;
                (void)VectorUtil::removeSingleSwap( iterOther->second, body.getPacked() ); // 없으면 지울 것이 없다
                if ( iterOther->second.empty() )
                    _mapBodyToDisabled.erase( iterOther );
            }
        }
    }
} // namespace sw
