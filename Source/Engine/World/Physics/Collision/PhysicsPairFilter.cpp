#include "pch.h"

#include "Engine/World/Physics/Collision/PhysicsPairFilter.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    PhysicsPairFilter::PhysicsPairFilter()
        : _bodyToDisabled{}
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
            unordered_map<uint64, vector<uint64>>::iterator iterA = _bodyToDisabled.find( keyA );
            if ( iterA != _bodyToDisabled.end() )
            {
                (void)VectorUtil::removeSingleSwap( iterA->second, keyB ); // 없으면 지울 것이 없다
                if ( iterA->second.empty() )
                    _bodyToDisabled.erase( iterA );
            }
            unordered_map<uint64, vector<uint64>>::iterator iterB = _bodyToDisabled.find( keyB );
            if ( iterB != _bodyToDisabled.end() )
            {
                (void)VectorUtil::removeSingleSwap( iterB->second, keyA ); // 없으면 지울 것이 없다
                if ( iterB->second.empty() )
                    _bodyToDisabled.erase( iterB );
            }
            return;
        }
        vector<uint64>& listA = _bodyToDisabled[keyA];
        VectorUtil::addUnique( listA, keyB );
        vector<uint64>& listB = _bodyToDisabled[keyB];
        VectorUtil::addUnique( listB, keyA );
    }

    bool PhysicsPairFilter::canCollide( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB ) const
    {
        if ( _bodyToDisabled.empty() )
            return true;
        unordered_map<uint64, vector<uint64>>::const_iterator iter = _bodyToDisabled.find( bodyA.getPacked() );
        if ( iter == _bodyToDisabled.end() )
            return true;
        return VectorUtil::contains( iter->second, bodyB.getPacked() ) == false;
    }

    void PhysicsPairFilter::removeBodies( span<const PhysicsBodyHandle> bodies )
    {
        for ( const PhysicsBodyHandle& body : bodies )
        {
            unordered_map<uint64, vector<uint64>>::iterator iter = _bodyToDisabled.find( body.getPacked() );
            if ( iter == _bodyToDisabled.end() )
                continue;
            const vector<uint64> otherList = std::move( iter->second ); // 아래에서 항목을 지우므로 사본 대신 넘겨 받는다
            _bodyToDisabled.erase( iter );
            for ( const uint64 other : otherList )
            {
                unordered_map<uint64, vector<uint64>>::iterator iterOther = _bodyToDisabled.find( other );
                if ( iterOther == _bodyToDisabled.end() )
                    continue;
                (void)VectorUtil::removeSingleSwap( iterOther->second, body.getPacked() ); // 없으면 지울 것이 없다
                if ( iterOther->second.empty() )
                    _bodyToDisabled.erase( iterOther );
            }
        }
    }
} // namespace sw
