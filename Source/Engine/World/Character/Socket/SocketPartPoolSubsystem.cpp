#include "pch.h"

#include "Engine/World/Character/Socket/SocketPartPoolSubsystem.h"

#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/World/Character/Socket/SocketAttachmentComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

namespace sw
{
    SW_SCENE_SUBSYSTEM( SocketPartPoolSubsystem, DestroyPost, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{ SceneDataType::Structure }, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{} ) )

    SocketPartPoolSubsystem::SocketPartPoolSubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _mapResting{}
    {
    }

    void SocketPartPoolSubsystem::onSceneCleared()
    {
        _mapResting.clear();
    }

    GameObject* SocketPartPoolSubsystem::takePart( const hashed_string& assetPath )
    {
        const auto found = _mapResting.find( assetPath );
        if ( found != _mapResting.end() )
        {
            vector<GameObjectHandle>& listResting = found->second;
            while ( listResting.empty() == false )
            {
                GameObject* pObject = _pManager->resolveGameObject( listResting.back() );
                listResting.pop_back();
                if ( pObject == nullptr || pObject->isPendingDestroy() )
                    continue; // 쉬는 동안 누가 지웠다
                pObject->setActive( true );
                _takeHitCount.add();
                return pObject;
            }
        }
        _takeMissCount.add();
        return nullptr;
    }

    bool SocketPartPoolSubsystem::storePart( GameObject& object, const hashed_string& assetPath )
    {
        SocketAttachmentComponent* pBinding = object.getComponent<SocketAttachmentComponent>();
        if ( object.isPendingDestroy() || pBinding == nullptr )
            return false;
        if ( pBinding->getState() == SocketBindingState::Attached )
            (void)pBinding->release( SocketReleaseMode::Animated ); // 씬 컴포넌트가 있어 붙었으므로 떼기는 실패하지 않는다
        if ( pBinding->getState() != SocketBindingState::ReleasedAnimated )
            return false; // 물리로 떨어졌거나 되돌아가는 중이다 — 쉬게 할 수 없다
        // 앞 주인이 든 핸들은 다음 주인의 부품을 가리키지 않는다. 세대가 끝이면 쉬게 하지 않는다(부르는 쪽이 지운다).
        if ( object.invalidateHandles() == false )
            return false;
        object.setActive( false );
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 쉬는 목록은 풀의 것이다(돌려준 쪽의 용도로 세지 않는다)
        _mapResting[assetPath].push_back( object.getHandle() );
        _storedCount.add();
        return true;
    }

    uint32 SocketPartPoolSubsystem::countResting( const hashed_string& assetPath ) const
    {
        const auto found = _mapResting.find( assetPath );
        if ( found == _mapResting.end() )
            return 0;
        uint32 count = 0;
        for ( const GameObjectHandle& handle : found->second )
        {
            count += _pManager->resolveGameObject( handle ) != nullptr ? 1u : 0u;
        }
        return count;
    }
} // namespace sw
