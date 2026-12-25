#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/BodyCaptureSource.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

namespace sw
{
    namespace
    {
        struct BodyCaptureSourceInternal
        {
            static RigidBodyComponent* findBody( GameObjectManager& manager, uint64 objectID )
            {
                GameObject* const pObject = manager.findGameObjectByID( objectID );
                return pObject != nullptr ? pObject->getComponent<RigidBodyComponent>() : nullptr;
            }
        };
    } // namespace

    void BodyCaptureSource::capture( GameObjectManager& manager, const float3& center, float32 radius, uint32 maxCount, vector<CapturedObject>& outListTaken )
    {
        manager.getTagIndex().findObjectsWithTags( _bodyTags, _listTagged );
        const float32 radiusSquared = radius * radius;
        uint32        takenCount    = 0;
        for ( GameObject* pObject : _listTagged )
        {
            RigidBodyComponent* const pBody = pObject->getComponent<RigidBodyComponent>();
            if ( pBody == nullptr )
                continue;
            const uint64 objectID = pObject->getObjectID();
            const float3 position = pBody->getWorldPosition();
            const bool   bInside  = float3::getDistanceSquared( position, center ) <= radiusSquared;
            if ( bInside == false )
            {
                (void)VectorUtil::removeSingle( _listReleasedID, objectID );
                continue;
            }
            const bool bHeld = ContainerUtil::containsIf( _listRecord, [objectID]( const CaptureBodyRecord& record )
            { return record._objectID == objectID; } );
            const bool bSkip = bHeld || VectorUtil::contains( _listReleasedID, objectID ) || takenCount >= maxCount;
            if ( bSkip || pBody->getBodyType() != PhysicsBodyType::Dynamic )
                continue;
            outListTaken.push_back( CapturedObject{ position, pBody->getLinearVelocity(), objectID } );
            _listRecord.push_back( CaptureBodyRecord{ objectID, pBody->getBodyType() } );
            pBody->setBodyType( PhysicsBodyType::Kinematic );
            ++takenCount;
        }
    }

    bool BodyCaptureSource::drive( GameObjectManager& manager, uint64 key, const float3& position )
    {
        RigidBodyComponent* const pBody = BodyCaptureSourceInternal::findBody( manager, key );
        if ( pBody == nullptr )
            return false;
        pBody->setWorldPosition( position );
        return true;
    }

    void BodyCaptureSource::release( GameObjectManager& manager, uint64 key, const float3& /*position*/, const float3& velocity )
    {
        RigidBodyComponent* const pBody = BodyCaptureSourceInternal::findBody( manager, key );
        for ( const CaptureBodyRecord& record : _listRecord )
        {
            if ( record._objectID != key || pBody == nullptr )
                continue;
            pBody->setBodyType( record._bodyType );
            pBody->setLinearVelocity( velocity );
            _listReleasedID.push_back( key );
        }
        (void)VectorUtil::removeIf( _listRecord, [key]( const CaptureBodyRecord& record )
        { return record._objectID == key; } );
    }
} // namespace sw
