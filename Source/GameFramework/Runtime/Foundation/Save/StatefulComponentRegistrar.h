/**
 * @file StatefulComponentRegistrar.h
 * @brief 컴포넌트 타입 하나의 상태 코덱과 세운 것 걷기를 모든 게임에 올리는 정적 등록입니다. 컴포넌트를 정의한 .cpp 만 포함합니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Foundation/SceneIterationKey.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"

#include <type_traits>
#include <utility>

namespace sw
{
    namespace StatefulComponentTraits
    {
        /** @brief @p T 에 세운 오브젝트를 걷는 `despawnViews()` 가 있는지 봅니다(C++17 이라 `requires` 를 쓰지 않는다). */
        template <typename T, typename = void>
        struct HasDespawnViews : std::false_type
        {
        };
        template <typename T>
        struct HasDespawnViews<T, std::void_t<decltype( std::declval<T&>().despawnViews() )>> : std::true_type
        {
        };
    } // namespace StatefulComponentTraits

    /**
     * @class StatefulComponentRegistrar
     * @brief @p TComponent 의 `serializeState` / `restoreState` 와 `despawnViews` 를 코덱 한 줄(`ComponentStateCodec`)로 엔진 코덱 표에 올리는 정적 등록입니다. 컴포넌트를 정의한 .cpp 에 하나 둡니다.
     * @details 상태 코덱은 세이브 · 핫 리로드 · 스트리밍 셀 · 씬 전환이 함께 쓴다. 게임마다 한 줄씩 넣으면 빠뜨린 게임만 그 상태를 조용히 잃으므로 타입을 정의한 쪽이 한 번 등록한다.
     *          층이 위인 컴포넌트(Actor 의 카메라 디렉터)도 기반 층(Foundation)의 게임 인스턴스가 include 하지 않고 올라온다. 등록은 프레임워크 모듈의 정적 초기화에서 돈다.
     *          게임 모듈의 타입은 이것을 쓰지 않고 게임 인스턴스 생성자에서 `getStateSnapshot().registerStatefulComponent<T>()` 로 등록한다(모듈 리로드와 수명이 같다).
     *          오브젝트 매니저를 include 한 .cpp 에서 만든다(순회 템플릿이 그때 인스턴스화된다).
     *          `despawnViews()` 가 있는 타입(`GameModeComponent` 파생인 키트의 부지 · 디렉터)은 상태를 실은 뒤 세운 것도 걷는다. 걷지 않으면 세운 오브젝트가 씬 섹션에 실려
     *          복원한 뒤 다시 세운 것과 겹친다. 그래서 등록 한 줄이 둘을 함께 정한다(게임마다 `registerGameMode` 를 적지 않는다).
     *          상태 없이 세운 것만 가진 타입(`CharacterAppearanceComponent`: 스폰한 부품 · 합친 구간 컴포넌트)도 같은 한 줄이고 있는 쪽만 연결한다.
     */
    template <typename TComponent>
    class StatefulComponentRegistrar final
    {
        static_assert( ComponentStateCodecTraits::kHasStateCodec<TComponent> || StatefulComponentTraits::HasDespawnViews<TComponent>::value,
                       "StatefulComponentRegistrar needs serializeState/readState or despawnViews" );

    public:
        explicit StatefulComponentRegistrar( const utf8* pTypeName, SourceLocation site = SourceLocation::current() )
            : _codec{ makeCodec( pTypeName ) }
            , _registrar{ &_codec, site }
        {
        }

        StatefulComponentRegistrar( const StatefulComponentRegistrar& )            = delete;
        StatefulComponentRegistrar& operator=( const StatefulComponentRegistrar& ) = delete;

    private:
        static ComponentStateCodec makeCodec( const utf8* pTypeName )
        {
            ComponentStateCodec codec{ pTypeName, &TComponent::StaticType, nullptr, nullptr };
            if constexpr ( ComponentStateCodecTraits::kHasStateCodec<TComponent> )
                codec = ComponentStateCodec::make<TComponent>( pTypeName );
            if constexpr ( StatefulComponentTraits::HasDespawnViews<TComponent>::value )
                codec._pDespawnViews = &StatefulComponentRegistrar::despawnAllViews;
            return codec;
        }
        /** @brief 컴포넌트를 먼저 모으고 순회 밖에서 걷는다. 순회 콜백 안(매니저 잠금)에서는 오브젝트를 지울 수 없다. */
        static void despawnAllViews( const SceneIterationKey& key, GameObjectManager& manager )
        {
            vector<TComponent*> listComponent;
            manager.template forEachComponentOfType<TComponent>( key, [&listComponent]( TComponent* pComponent )
            { listComponent.push_back( pComponent ); } );
            for ( TComponent* pComponent : listComponent )
            {
                pComponent->despawnViews();
            }
        }

        ComponentStateCodec          _codec;     ///< 표에 오르는 줄(이 등록자와 수명이 같다)
        ComponentStateCodecRegistrar _registrar; ///< 줄 다음에 만들어 줄보다 먼저 사라진다
    };
} // namespace sw
