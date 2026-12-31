#include "pch.h"

#include "Editor/Base/Workspace/Scene/EditorDefaultObjectSubsystem.h"

#include "Core/String/StringUtil.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Scene/EditorObjectRemoval.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Foundation/Reflection/TypeInfo.h"

#include <algorithm>

namespace sw::editor
{
    /** @brief 프리팹 하나의 씬 밖 원형입니다. 에셋이 바뀌면(다시 읽음) 루트를 새로 짓는다. */
    struct EditorDefaultObjectSubsystem::PrefabDefault
    {
        string                        _prefabPath;
        shared_ptr<const PrefabAsset> _pAsset;
        GameObject*                   _pRoot{ nullptr }; ///< `_pManager` 의 오브젝트. 펼치기에 실패했으면 nullptr(같은 에셋으로 다시 시도하지 않는다)
    };

    EditorDefaultObjectSubsystem::EditorDefaultObjectSubsystem()
        : _pManager{}
        , _listType{}
        , _listDefault{}
        , _listPrefabDefault{}
    {
    }

    EditorDefaultObjectSubsystem::~EditorDefaultObjectSubsystem()
    {
        clear();
    }

    const Component* EditorDefaultObjectSubsystem::getOrCreateDefault( const TypeInfo& type )
    {
        for ( size_t index = 0; index < _listType.size(); ++index )
        {
            if ( _listType[index] == &type )
                return _listDefault[index];
        }
        if ( type._addComponent == nullptr )
            return nullptr;
        GameObject* pOwner     = getOrCreateManager().createGameObject( type._name ); // 타입마다 하나라 타입 이름이 겹치지 않는 이름이다
        Component*  pComponent = pOwner != nullptr ? static_cast<Component*>( type._addComponent( pOwner ) ) : nullptr;
        _listType.push_back( &type );
        _listDefault.push_back( pComponent );
        return pComponent;
    }

    const Component* EditorDefaultObjectSubsystem::loadPrefabDefault( const Component& component, string_view prefabPath )
    {
        const GameObject* pRoot  = loadPrefabDefaultObject( prefabPath );
        const Component*  pMatch = pRoot != nullptr ? ComponentStableKey::findComponent( pRoot, ComponentStableKey::makeKey( &component ) ) : nullptr;
        return pMatch != nullptr && pMatch->getTypeInfo() == component.getTypeInfo() ? pMatch : nullptr;
    }

    const GameObject* EditorDefaultObjectSubsystem::loadPrefabDefaultObject( string_view prefabPath )
    {
        if ( prefabPath.empty() )
            return nullptr;
        const shared_ptr<const PrefabAsset> pAsset = editor::EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<PrefabCache>().loadPrefab( prefabPath );
        if ( pAsset == nullptr || pAsset->isValid() == false )
            return nullptr;
        // 최근에 물은 것을 뒤로 옮기고, 한도를 넘으면 가장 오래 묻지 않은 원형부터 내린다(인스펙터가 프리팹을 오가도 원형이 쌓이지 않게).
        const auto itFound = std::find_if( _listPrefabDefault.begin(), _listPrefabDefault.end(), [prefabPath]( const unique_ptr<PrefabDefault>& pCandidate )
        { return string_view{ pCandidate->_prefabPath } == prefabPath; } );
        if ( itFound != _listPrefabDefault.end() )
        {
            std::rotate( itFound, itFound + 1, _listPrefabDefault.end() );
        }
        else
        {
            if ( _listPrefabDefault.size() >= kMaxPrefabDefaultCount )
            {
                destroyPrefabRoot( *_listPrefabDefault.front() );
                _listPrefabDefault.erase( _listPrefabDefault.begin() );
            }
            _listPrefabDefault.push_back( make_unique<PrefabDefault>() );
            _listPrefabDefault.back()->_prefabPath = string( prefabPath );
        }
        PrefabDefault* const pEntry = _listPrefabDefault.back().get();
        if ( pEntry->_pAsset != pAsset )
        {
            // 원형은 씬 밖 매니저에 펼친다(언리얼 CDO 처럼 월드에 들지 않아 틱 · 계층 · 저장에 보이지 않는다).
            destroyPrefabRoot( *pEntry );
            pEntry->_pAsset = pAsset;
            if ( StringUtil::trim( pAsset->getStateData() ).empty() )
                return nullptr; // 루트 상태가 없는 프리팹은 스폰 원형도 없다 — 견줄 값이 없다
            // 캐시가 로드에서 지은 이진 원형을 읽는다 — 고른 UI 프레임에서 상태 XML 을 다시 파싱하지 않는다.
            pEntry->_pRoot = getOrCreateManager().createGameObject( hashed_string( "__PrefabDefault" ) );
            if ( pEntry->_pRoot != nullptr && pAsset->applySpawnTemplateTo( pEntry->_pRoot ) == false )
                destroyPrefabRoot( *pEntry );
        }
        return pEntry->_pRoot;
    }

    void EditorDefaultObjectSubsystem::clear()
    {
        _listType.clear();
        _listDefault.clear();
        _listPrefabDefault.clear();
        _pManager.reset();
    }

    GameObjectManager& EditorDefaultObjectSubsystem::getOrCreateManager()
    {
        // 컴포넌트 훅(`onRegister` · `onPostLoad`)을 부르지 않는 매니저다. 훅은 에셋 읽기 · 배치 짓기 · 구독을 걸어, 견줄 값만 필요한 원형이 고른 UI 프레임을 멈춘다(언리얼 CDO 도 OnRegister 를 부르지 않는다).
        if ( _pManager == nullptr )
            _pManager = make_unique<GameObjectManager>( GameObjectManager::TransientTag{} );
        return *_pManager;
    }

    void EditorDefaultObjectSubsystem::destroyPrefabRoot( PrefabDefault& prefabDefault )
    {
        if ( prefabDefault._pRoot == nullptr )
            return;
        // 이 매니저는 틱하지 않아 지연 파괴를 비우는 단계가 없다 — 여기서 끝낸다.
        EditorObjectRemoval::remove( *_pManager, prefabDefault._pRoot );
        EditorObjectDestruction::finishPendingDestruction( *_pManager );
        prefabDefault._pRoot = nullptr;
    }

    bool EditorDefaultObjectSubsystem::isDefaultValue( const PropertyInfo& prop, const ObjectAddress instance, const ObjectAddress defaultInstance )
    {
        if ( defaultInstance.get() == nullptr )
            return true;
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        return PropertySerializer::canCarryProperty( prop, context ) == false || PropertySerializer::isPropertyValueEqual( prop, instance, defaultInstance, context );
    }

    SW_EDITOR_SUBSYSTEM( EditorDefaultObjectSubsystem );
} // namespace sw::editor
