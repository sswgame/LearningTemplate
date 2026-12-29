#include "pch.h"

#include "Editor/Base/Workspace/Scene/EditorDefaultObjectSubsystem.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <algorithm>

namespace sw::editor
{
    namespace
    {
        constexpr float64 kDefaultValueCompareEpsilon = MathUtil::kEpsilon;
    } // namespace

    /** @brief 프리팹 하나의 씬 밖 원형입니다. 에셋이 바뀌면(다시 읽음) 매니저째 새로 짓는다. */
    struct EditorDefaultObjectSubsystem::PrefabDefault
    {
        string                        _prefabPath;
        shared_ptr<const PrefabAsset> _pAsset;
        unique_ptr<GameObjectManager> _pManager;
        GameObject*                   _pRoot{ nullptr }; ///< 펼치기에 실패했으면 nullptr(같은 에셋으로 다시 시도하지 않는다)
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
        if ( _pManager == nullptr )
            _pManager = make_unique<GameObjectManager>();
        GameObject* pOwner     = _pManager->createGameObject( type._name ); // 타입마다 하나라 타입 이름이 겹치지 않는 이름이다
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
        // 원형마다 씬 밖 매니저 하나를 든다. 최근에 물은 것을 뒤로 옮기고, 한도를 넘으면 가장 오래 묻지 않은 원형부터 내린다(인스펙터가 프리팹을 오가도 매니저가 쌓이지 않게).
        const auto itFound = std::find_if( _listPrefabDefault.begin(), _listPrefabDefault.end(), [prefabPath]( const unique_ptr<PrefabDefault>& pCandidate )
        { return string_view{ pCandidate->_prefabPath } == prefabPath; } );
        if ( itFound != _listPrefabDefault.end() )
        {
            std::rotate( itFound, itFound + 1, _listPrefabDefault.end() );
        }
        else
        {
            if ( _listPrefabDefault.size() >= kMaxPrefabDefaultCount )
                _listPrefabDefault.erase( _listPrefabDefault.begin() );
            _listPrefabDefault.push_back( make_unique<PrefabDefault>() );
            _listPrefabDefault.back()->_prefabPath = string( prefabPath );
        }
        PrefabDefault* const pEntry = _listPrefabDefault.back().get();
        if ( pEntry->_pAsset != pAsset )
        {
            // 원형은 씬 밖 매니저에 펼친다(언리얼 CDO 처럼 월드에 들지 않아 틱 · 계층 · 저장에 보이지 않는다).
            pEntry->_pAsset   = pAsset;
            pEntry->_pManager = make_unique<GameObjectManager>();
            pEntry->_pRoot    = pEntry->_pManager->createGameObject( hashed_string( "__PrefabDefault" ) );
            if ( pEntry->_pRoot != nullptr && pAsset->applyStateTo( pEntry->_pRoot ) == false )
                pEntry->_pRoot = nullptr;
        }
        return pEntry->_pRoot;
    }

    void EditorDefaultObjectSubsystem::clear()
    {
        _listType.clear();
        _listDefault.clear();
        _pManager.reset();
        _listPrefabDefault.clear();
    }

    bool EditorDefaultObjectSubsystem::isDefaultValue( const PropertyInfo& prop, const ObjectAddress instance, const ObjectAddress defaultInstance )
    {
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        if ( defaultInstance.get() != nullptr )
            return PropertySerializer::canCarryProperty( prop, context ) == false || PropertySerializer::isPropertyValueEqual( prop, instance, defaultInstance, context );
        if ( prop._metadata->_defaultValue.empty() )
            return true;
        const string current = PropertySerializer::formatPropertyText( prop, instance, context );
        // 메타 글은 사람이 쓴 꼴이라("1.0" 과 "1") 숫자는 값으로 비교한다.
        float64 currentNumber{ 0.0 };
        float64 defaultNumber{ 0.0 };
        if ( StringUtil::parseDouble( string_view{ current }, currentNumber ) && StringUtil::parseDouble( string_view{ prop._metadata->_defaultValue }, defaultNumber ) )
        {
            const float64 scale = MathUtil::max( MathUtil::abs( defaultNumber ), 1.0 );
            return MathUtil::abs( currentNumber - defaultNumber ) <= kDefaultValueCompareEpsilon * scale;
        }
        return StringUtil::equals( string_view{ current }, string_view{ prop._metadata->_defaultValue }, TextCase::IgnoreCase );
    }
} // namespace sw::editor
