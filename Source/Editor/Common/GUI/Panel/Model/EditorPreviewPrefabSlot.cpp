#include "pch.h"

#include "Editor/Common/GUI/Panel/Model/EditorPreviewPrefabSlot.h"

#include "Editor/Common/Workspace/Scene/EditorObjectRemoval.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

namespace sw::editor
{
    EditorPreviewPrefabSlot::EditorPreviewPrefabSlot()
        : _inputPath{}
        , _activePath{}
        , _object{}
        , _bRespawnPending{ SW_FALSE }
    {
    }

    void EditorPreviewPrefabSlot::commitInputPath()
    {
        _activePath      = _inputPath;
        _bRespawnPending = SW_TRUE;
    }

    void EditorPreviewPrefabSlot::resetForNewScene()
    {
        _object          = GameObjectHandle{};
        _bRespawnPending = _activePath.empty() ? SW_FALSE : SW_TRUE;
    }

    expected<GameObject*> EditorPreviewPrefabSlot::respawn( GameObjectManager& manager )
    {
        _bRespawnPending = SW_FALSE;
        EditorObjectRemoval::remove( manager, manager.resolveGameObject( _object ) );
        _object = GameObjectHandle{};
        if ( _activePath.empty() )
            return static_cast<GameObject*>( nullptr );
        GameObject* pSpawned = PrefabCache::spawnInScene( manager, _activePath, SpawnLifetime::Persistent );
        if ( pSpawned == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "The prefab could not be spawned - see the log", _activePath } );
        _object = pSpawned->getHandle();
        return pSpawned;
    }
} // namespace sw::editor
