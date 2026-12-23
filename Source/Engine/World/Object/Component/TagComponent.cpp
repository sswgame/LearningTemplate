#include "pch.h"

#include "Engine/World/Object/Component/TagComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"

namespace sw
{
    TagComponent::TagComponent( GameObject& owner )
        : Component{ owner }
        , _spawnTags{}
        , _pTagIndex{ nullptr }
    {
    }

    const TagContainer& TagComponent::getTags() const
    {
        return _tags;
    }

    void TagComponent::addTag( TagID tag )
    {
        captureSpawnTags();
        _tags.addTag( tag );
        syncTagIndex();
    }

    void TagComponent::removeTag( TagID tag )
    {
        captureSpawnTags();
        _tags.removeTag( tag );
        syncTagIndex();
    }

    void TagComponent::clearTags()
    {
        captureSpawnTags();
        _tags.clear();
        syncTagIndex();
    }

    void TagComponent::captureSpawnTags()
    {
        if ( _spawnTags.has_value() == false )
            _spawnTags = _tags;
    }

    SpawnStateReset TagComponent::resetToSpawnState()
    {
        if ( _spawnTags.has_value() )
        {
            _tags = std::move( *_spawnTags );
            _spawnTags.reset();
            syncTagIndex();
        }
        return SpawnStateReset::Reset;
    }

    void TagComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _pTagIndex = &manager.getTagIndex();
        syncTagIndex();
    }

    void TagComponent::onUnregister( GameObjectManager& manager )
    {
        manager.getTagIndex().remove( *this );
        _pTagIndex = nullptr;
        Component::onUnregister( manager );
    }

    void TagComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        _tags.normalizeAndReport( getOwnerName().c_str() );
        syncTagIndex();
    }

    void TagComponent::onPostLoad()
    {
        Component::onPostLoad();
        _spawnTags.reset(); // 저작 값이 새로 실렸다(정렬 · 유일은 `TagContainer` 의 읽은 뒤 처리기가 세웠다)
        syncTagIndex();
    }

    void TagComponent::syncTagIndex()
    {
        if ( _pTagIndex == nullptr )
            return;
        _pTagIndex->update( *this, &getOwner(), _tags );
        GameObjectEvents::broadcast( getOwner(), &GameObjectEvents::_tagsChanged, _tags );
    }
} // namespace sw
