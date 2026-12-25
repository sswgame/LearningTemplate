#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CameraContextVolumeComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"

namespace sw
{
    CameraContextVolumeComponent::CameraContextVolumeComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Local ) // 보이는 것만 바꾼다
    {
        setOnce( false ); // 진입 동작도 들어올 때마다 부른다
    }

    void CameraContextVolumeComponent::onEndPlay()
    {
        _listOccupant.clear();
        if ( const GameObjectManager* const pManager = findManager() )
            releaseDirectors( *pManager );
        TriggerComponent::onEndPlay();
    }

    void CameraContextVolumeComponent::onTick( TickContext& context )
    {
        TriggerComponent::onTick( context );
        const bool bNothingInside = _listOccupant.empty() && _listDirector.empty();
        if ( bNothingInside && usesDistance() == false )
            return;
        // 디렉터(남의 오브젝트)를 읽고 쓰므로 판정까지 틱 뒤에 한다. 따라가는 대상이 바뀔 수 있어 안에 무엇이 있는 동안은 프레임마다 본다.
        context.deferPostTickOnComponent( *this, []( CameraContextVolumeComponent& self, GameObjectManager& manager )
        { self.refreshDirectors( manager ); } );
    }

    void CameraContextVolumeComponent::onPropertyChanged( PropertyName propertyName )
    {
        TriggerComponent::onPropertyChanged( propertyName );
        if ( propertyName == getActivePropertyName() )
            releaseIfInactive();
    }

    void CameraContextVolumeComponent::onOwnerActiveInHierarchyChanged()
    {
        TriggerComponent::onOwnerActiveInHierarchyChanged();
        releaseIfInactive();
    }

    void CameraContextVolumeComponent::onBodyEntered( const GameObject& other )
    {
        if ( hasActivatorTag( other ) )
            VectorUtil::addUnique( _listOccupant, other.getHandle() );
        TriggerComponent::onBodyEntered( other );
    }

    void CameraContextVolumeComponent::onBodyExited( const GameObject& other )
    {
        (void)VectorUtil::removeSingleSwap( _listOccupant, other.getHandle() ); // 태그가 맞지 않아 받지 않은 몸일 수 있다
    }

    bool CameraContextVolumeComponent::containsFollowed( const CameraDirectorComponent& director ) const
    {
        if ( isActiveInHierarchy() == false )
            return false;
        if ( isInsideByDistance( director.getTarget() ) )
            return true;
        for ( const GameObjectHandle& occupant : _listOccupant )
        {
            if ( director.isFollowing( occupant ) )
                return true;
        }
        return false;
    }

    void CameraContextVolumeComponent::refreshDirectors( GameObjectManager& manager )
    {
        // 안에서 파괴된 몸은 이탈 사건이 오지 않는다. 사라진 디렉터에는 끌 상황이 없다.
        const auto isGone = [&manager]( const GameObjectHandle& object )
        { return manager.resolveGameObject( object ) == nullptr; };
        VectorUtil::removeIf( _listOccupant, isGone );
        VectorUtil::removeIf( _listDirector, isGone );
        for ( CameraDirectorComponent* const pDirector : manager.getComponentRegistry().getAll<CameraDirectorComponent>() )
        {
            const GameObjectHandle handle   = pDirector->getOwner().getHandle();
            const bool             bApplied = VectorUtil::contains( _listDirector, handle );
            const bool             bWanted  = containsFollowed( *pDirector ) && pDirector->isViewDirector( manager );
            if ( bApplied == bWanted )
                continue;
            if ( bWanted )
            {
                _listDirector.push_back( handle );
                (void)pDirector->setContext( _context, true ); // 카탈로그에 없는 이름은 디렉터가 오류를 남긴다. 적어 두었으니 프레임마다 되풀이하지 않는다
            }
            else
            {
                (void)VectorUtil::removeSingleSwap( _listDirector, handle );
                releaseContext( *pDirector, manager );
            }
        }
    }

    void CameraContextVolumeComponent::releaseDirectors( const GameObjectManager& manager )
    {
        for ( CameraDirectorComponent* const pDirector : manager.getComponentRegistry().getAll<CameraDirectorComponent>() )
        {
            if ( VectorUtil::contains( _listDirector, pDirector->getOwner().getHandle() ) )
                releaseContext( *pDirector, manager );
        }
        _listDirector.clear();
    }

    void CameraContextVolumeComponent::releaseContext( CameraDirectorComponent& director, const GameObjectManager& manager ) const
    {
        for ( const CameraContextVolumeComponent* const pVolume : manager.getComponentRegistry().getAll<CameraContextVolumeComponent>() )
        {
            const bool bSameContext = pVolume != this && pVolume->_context == _context;
            if ( bSameContext && pVolume->containsFollowed( director ) )
                return;
        }
        if ( director.isContextActive( _context ) )
            (void)director.setContext( _context, false ); // 켜져 있는 이름이라 카탈로그에 있다
    }

    void CameraContextVolumeComponent::releaseIfInactive()
    {
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr || isActiveInHierarchy() )
            return;
        _listOccupant.clear();
        pManager->executeOrDeferPostTickOnComponent( *this, []( CameraContextVolumeComponent& self, GameObjectManager& manager )
        { self.releaseDirectors( manager ); } );
    }
} // namespace sw
