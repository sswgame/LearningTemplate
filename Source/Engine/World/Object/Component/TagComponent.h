/**
 * @file TagComponent.h
 * @brief GameObject 에 태그 집합을 붙이는 컴포넌트입니다.
 */
#pragma once
#include "Core/Base/StdHeaders.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class TagIndex;

    /**
     * @brief GameObject 의 태그를 담는 컴포넌트입니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Tag Component", Tooltip = "GameObject Tag Container Component", Meta = "Icon=Tag" )
    class SW_API TagComponent : public Component
    {
        friend class GameObject; ///< 태그 쓰기는 `GameObject::addTag` · `removeTag` · `clearTags` 하나로 들어온다(틱 중이면 그쪽이 미룬다)

    public:
        REFLECT_BODY();
        explicit TagComponent( GameObject& owner );
        ~TagComponent() override = default;

        TagComponent( const TagComponent& )            = delete;
        TagComponent& operator=( const TagComponent& ) = delete;

        /** @brief 태그 컨테이너입니다. 읽기 전용이고 질의(`hasTag` · `matchesTags`)는 이 컨테이너에 한다. 쓰기는 `GameObject::addTag` 를 지난다. */
        const TagContainer& getTags() const;

        /** @brief 인스펙터가 `_tags` 를 직접 썼으면 정렬 · 유일을 다시 세우고(`TagContainer::normalizeAndReport`) 색인을 맞춥니다. */
        void onPropertyChanged( hashed_string propertyName ) override;
        /** @brief 상태 읽기가 `_tags` 를 채웠으면 스폰 태그를 버리고 색인을 맞춥니다. 정렬 · 유일은 읽기 끝이 세웠다(`TagContainer` 의 `SW_SERIALIZE_POST_READ`). */
        void onPostLoad() override;
        /** @brief 실행 중에 쓴 태그(쓰러짐 · 숨음)를 걷고 처음 쓰기 전의 태그로 되돌립니다(풀 반환). 쓴 적이 없으면 그대로입니다. */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

    protected:
        /** @brief 매니저의 태그 색인(`TagIndex`)을 받아 두고 지금 태그로 칸을 맞춥니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 태그 색인에서 칸을 뺍니다. */
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 태그를 더합니다. 틱 중 미루기는 부르는 쪽(`GameObject::addTag`)이 이미 했다. 살아 있는 컨테이너에 틱 중에 쓰면 다른 워커의 읽기와 겹친다. */
        void addTag( TagID tag );
        /** @brief 태그를 뺍니다(`GameObject::removeTag` 가 부른다). */
        void removeTag( TagID tag );
        /** @brief 태그를 모두 지웁니다(`GameObject::clearTags` 가 부른다). */
        void clearTags();
        /** @brief 실행 중의 첫 쓰기 앞에서 지금 태그를 스폰 태그로 적습니다. 저작 값은 직렬화기가 `_tags` 를 직접 채우므로 이 길을 지나지 않습니다. */
        void captureSpawnTags();
        /** @brief 색인의 칸을 지금 태그에 맞춥니다. 등록 전(색인이 없음)이면 할 일이 없습니다. `_tags` 를 바꾸는 곳은 모두 이 함수를 부릅니다. */
        void syncTagIndex();

    private:
        PROPERTY()
        TagContainer _tags{};
        PROPERTY( Transient )
        optional<TagContainer> _spawnTags; ///< 처음 쓰기 전의 태그(쓴 적이 없으면 비었다)
        TagIndex*              _pTagIndex; ///< 등록한 매니저의 태그 색인이다. 등록 전과 해제 뒤에는 nullptr 이다
    };
} // namespace sw
