#include "pch.h"

#include "Engine/Gameplay/Time/RewindDestroyHold.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Gameplay/Time/TimeClockComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    void RewindDestroyHold::switchOff( const Component& recorder )
    {
        _elapsed = Duration::zero();
        _listComponentID.clear();
        _listChildID.clear();
        const GameObject& object = recorder.getOwner();
        object.forEachComponent( [this, &recorder]( Component* pComponent )
        {
            // 시계가 꺼지면 되감을 배속을 잃는다
            const bool bKeepsRunning = pComponent == &recorder || TypeCastUtil::castTo<TimeClockComponent>( pComponent ) != nullptr;
            if ( bKeepsRunning == false && pComponent->isActiveSelf() )
            {
                _listComponentID.push_back( pComponent->getComponentID() );
                pComponent->setActive( false );
            }
        } );
        vector<GameObject*> listChild;
        object.getChildren( listChild );
        for ( GameObject* pChild : listChild )
        {
            if ( pChild->isKeptWhenParentDestroyed() || pChild->isActiveSelf() == false )
                continue;
            _listChildID.push_back( pChild->getObjectID() );
            pChild->setActive( false );
        }
    }

    void RewindDestroyHold::switchOn( const GameObject& object, GameObjectManager& manager )
    {
        object.forEachComponent( [this]( Component* pComponent )
        {
            if ( VectorUtil::contains( _listComponentID, pComponent->getComponentID() ) )
                pComponent->setActive( true );
        } );
        for ( const uint64 childID : _listChildID )
        {
            GameObject* pChild = manager.findGameObjectByID( childID );
            if ( pChild != nullptr )
                pChild->setActive( true );
        }
        _listComponentID.clear();
        _listChildID.clear();
    }

    Duration RewindDestroyHold::advance( Duration delta )
    {
        _elapsed += delta;
        return _elapsed;
    }

    bool RewindDestroyHold::rewind( Duration& inoutRewound )
    {
        if ( inoutRewound < _elapsed )
        {
            _elapsed -= inoutRewound;
            return false;
        }
        inoutRewound -= _elapsed;
        _elapsed = Duration::zero();
        return true;
    }

    DestroyUndoResult RewindDestroyHold::askUndo( GameObjectManager& manager, const ObjectRemovalKey& key )
    {
        const DestroyUndo       undo   = _undo; // 부르는 동안 기록이 비워져도(`clear`) 사본을 부른다
        const DestroyUndoResult result = undo.isBound() ? undo( manager, key ) : DestroyUndoResult::Undone;
        _bWaiting                      = result == DestroyUndoResult::NotYet;
        if ( _bWaiting == false )
            _undo = DestroyUndo{};
        return result;
    }

    void RewindDestroyHold::clear()
    {
        _undo     = DestroyUndo{};
        _elapsed  = Duration::zero();
        _bWaiting = false;
        _bRequested.store( false, std::memory_order_release );
    }
} // namespace sw
