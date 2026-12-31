/**
 * @file EditorDefaultObjectSubsystem.h
 * @brief 컴포넌트 타입마다 기본값 인스턴스 하나를 만들어 둡니다(언리얼 CDO — Class Default Object). 인스펙터가 "기본값과 다름" 을 판정합니다(ImGui 없음).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Editor/Base/EditorSubsystem.h"

#include "Foundation/Reflection/TypedAddress.h"

namespace sw
{
    struct PropertyInfo;
    struct TypeInfo;

    class Component;
    class GameObject;
    class GameObjectManager;
} // namespace sw

namespace sw::editor
{
    /**
     * @class EditorDefaultObjectSubsystem
     * @brief 씬 밖의 오브젝트 매니저에 컴포넌트 타입마다 하나씩 기본 생성 컴포넌트를 둡니다. 처음 물을 때 만듭니다.
     * @details 기본값은 생성자가 정하므로(이 저장소는 초기값을 생성자에 둔다) 리플렉션 메타의 기본값 글보다 정확합니다.
     *          모듈이 언로드되면(핫 리로드) 그 모듈 코드의 컴포넌트가 남지 않게 `clear` 로 모두 지웁니다(EditorModuleUnloadSubsystem).
     */
    class SW_EDITOR_API EditorDefaultObjectSubsystem : public EditorSubsystem
    {
    public:
        EditorDefaultObjectSubsystem();
        ~EditorDefaultObjectSubsystem() override;

        // EditorSubsystem — 에디터 범위가 의존 순서로 초기화하고 역순으로 종료 · 소멸한다.
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "EditorDefaultObjectSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override {} // 타입마다의 기본값 사본이라 단계와 무관하다
        EditorDefaultObjectSubsystem( const EditorDefaultObjectSubsystem& )            = delete;
        EditorDefaultObjectSubsystem& operator=( const EditorDefaultObjectSubsystem& ) = delete;

        /** @brief @p type 의 기본 인스턴스입니다. 만들 수 없는 타입(추상 · 컴포넌트가 아님)이면 nullptr 입니다. */
        const Component* getOrCreateDefault( const TypeInfo& type );
        /**
         * @brief 프리팹 @p prefabPath 를 씬 밖 매니저에 펼친 원형 루트입니다. 프리팹을 읽지 못했거나 펼치지 못하면 nullptr 입니다.
         * @details 원형은 프리팹마다 하나를 두고, 캐시가 프리팹을 다시 읽어 에셋이 바뀌면(`PrefabCache::reload`, 중첩 · 변형의 원본을 고친 것도) 새로 펼친다. 펼치기는 루트 상태만이다(`PrefabAsset::applySpawnTemplateTo`).
         *          속성 격자의 기본값(`loadPrefabDefault`)과 프리팹 오버라이드 창(`EditorToolAssetCommands`)이 이 원형 하나를 읽는다. 원형은 읽기만 한다.
         */
        const GameObject* loadPrefabDefaultObject( string_view prefabPath );
        /** @brief 프리팹 원형(`loadPrefabDefaultObject`)에서 @p component 와 같은 자리(`ComponentStableKey`) · 같은 타입의 컴포넌트입니다. 원형이 없거나 짝이 없으면 nullptr 입니다. */
        const Component* loadPrefabDefault( const Component& component, string_view prefabPath );
        /** @brief 만들어 둔 기본 인스턴스와 프리팹 원형을 모두 지웁니다. */
        void clear();

        /**
         * @brief 프로퍼티 값이 기본값과 같은지 묻습니다. 값으로 비교합니다(`isPropertyValueEqual`).
         * @return @p defaultInstance 가 nullptr 이거나 견줄 수 없는 값이면 true 입니다 — 표시할 차이가 없다.
         */
        static bool isDefaultValue( const PropertyInfo& prop, ObjectAddress instance, ObjectAddress defaultInstance );

    private:
        struct PrefabDefault;

        /** @brief 동시에 들고 있는 프리팹 원형 수의 한도입니다. 넘으면 가장 오래 묻지 않은 것부터 내린다. */
        static constexpr size_t kMaxPrefabDefaultCount = 16;

        /** @brief 기본 인스턴스와 프리팹 원형이 함께 사는 씬 밖 매니저입니다. 처음 물을 때 만듭니다. 매니저 하나가 씬 서브시스템 전부를 세우므로 원형마다 두지 않습니다. */
        GameObjectManager& getOrCreateManager();
        /** @brief @p prefabDefault 의 루트를 그 자리에서 해체합니다. 루트가 없으면 할 일이 없습니다. */
        void destroyPrefabRoot( PrefabDefault& prefabDefault );

    private:
        unique_ptr<GameObjectManager>     _pManager; ///< 컴포넌트 훅을 부르지 않는다(`GameObjectManager::TransientTag`)
        vector<const TypeInfo*>           _listType;
        vector<Component*>                _listDefault;
        vector<unique_ptr<PrefabDefault>> _listPrefabDefault; ///< 프리팹마다 씬 밖에 펼친 원형(최근에 물은 것이 뒤)
    };
} // namespace sw::editor
