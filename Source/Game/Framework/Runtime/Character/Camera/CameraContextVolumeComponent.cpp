#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CameraContextVolumeComponent.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"

namespace sw
{
    CameraContextVolumeComponent::CameraContextVolumeComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Local ) // 보이는 것만 바꾼다
        , _bHoldsContext{ SW_FALSE }
    {
        setOnce( false ); // 진입 동작도 들어올 때마다 부른다
    }

    void CameraContextVolumeComponent::onBeginPlay()
    {
        TriggerComponent::onBeginPlay();
        if ( _context.empty() && _view.empty() )
            SW_LOG_ERROR_ID( "CameraContextVolume.NothingToHold", "'%#' 의 카메라 볼륨에 상황(_context)도 시점 규칙(_view)도 없다 - 들어가도 아무 일이 없다", getOwnerName().c_str() );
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
        const bool bNothingInside = _listOccupant.empty() && _bHoldsContext == false;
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

    void CameraContextVolumeComponent::onBodyOverlapped( const GameObject& other )
    {
        VectorUtil::addUnique( _listOccupant, other.getHandle() ); // 태그는 볼 때 거른다 — 안에 선 채 태그가 붙고 떨어질 수 있다
    }

    void CameraContextVolumeComponent::onBodyExited( const GameObject& other )
    {
        (void)VectorUtil::removeSingleSwap( _listOccupant, other.getHandle() ); // 거리로 재는 활성자의 몸은 받지 않았다
    }

    bool CameraContextVolumeComponent::containsFollowed( const CameraDirectorComponent& director, const GameObjectManager& manager ) const
    {
        if ( isActiveInHierarchy() == false )
            return false;
        const auto isFollowedActivator = [&]( const GameObjectHandle& object )
        {
            const GameObject* const pObject = director.isFollowing( object ) ? manager.resolveGameObject( object ) : nullptr;
            return pObject != nullptr && hasActivatorTag( *pObject );
        };
        const optional<GameObjectHandle> measured = findMeasuredOccupant();
        if ( measured.has_value() && isFollowedActivator( *measured ) )
            return true;
        return ContainerUtil::containsIf( _listOccupant, isFollowedActivator );
    }

    void CameraContextVolumeComponent::refreshDirectors( GameObjectManager& manager )
    {
        // 안에서 파괴된 몸은 이탈 사건이 오지 않는다.
        VectorUtil::removeIf( _listOccupant, [&manager]( const GameObjectHandle& object )
        { return manager.resolveGameObject( object ) == nullptr; } );
        _bHoldsContext = false;
        for ( CameraDirectorComponent* const pDirector : manager.getComponentRegistry().getAll<CameraDirectorComponent>() )
        {
            if ( containsFollowed( *pDirector, manager ) && pDirector->isViewDirector( manager ) )
            {
                pDirector->holdContext( getHandle(), _context, _view );
                _bHoldsContext = true;
            }
            else
            {
                pDirector->releaseContext( getHandle() );
            }
        }
    }

    void CameraContextVolumeComponent::releaseDirectors( const GameObjectManager& manager )
    {
        for ( CameraDirectorComponent* const pDirector : manager.getComponentRegistry().getAll<CameraDirectorComponent>() )
        {
            pDirector->releaseContext( getHandle() );
        }
        _bHoldsContext = false;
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
