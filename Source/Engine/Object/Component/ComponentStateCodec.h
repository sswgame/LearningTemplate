/**
 * @file ComponentStateCodec.h
 * @brief PROPERTY 밖의 컴포넌트 런타임 상태(`serializeState` · `restoreState`)를 오브젝트 하나씩 뜨고 되돌리는 형식마다의 코덱과 그 등록입니다.
 * @details 리플렉션 PROPERTY 는 오브젝트 상태가 이미 옮긴다. 보통 클래스로 든 시뮬레이션(지형 편집 · 부지 배치 · 디렉터)은 그 밖이라, 오브젝트를 내렸다 다시 짓는 길(스트리밍 셀 ·
 *          데이터 레이어 묶음 · 하위 레벨), 씬을 넘는 오브젝트(`SceneSubsystem::markPersistent`), 세이브 · 핫 리로드 봉투(`GameStateSnapshot`)가 모두 이 코덱 하나로 싣는다 —
 *          길마다 다른 목록을 두면 한 길만 빠진 상태가 생긴다. 언리얼 `UObject::Serialize` 재정의가 레벨 스트리밍 · 세이브에 함께 실리는 자리다.
 *          등록: 게임 형식은 `StatefulComponentRegistrar` · `GameStateSnapshot::registerStatefulComponent`, 엔진 형식은 `SW_COMPONENT_STATE_CODEC`.
 *          스냅샷 앞에 세운 것을 걷는 일(`_pDespawnViews`)도 같은 줄에 둔다. 걷기 표를 따로 두면 형식 하나의 등록이 두 표로 갈라진다.
 *
 *          컴포넌트 쪽 약속(템플릿이 이름으로 부른다):
 *          - `void serializeState( StateIO& io )`: 지금 상태를 쓴다(`SW_DECLARE_STATE_IO` 가 낸다). 첫 값은 그 컴포넌트의 형식 버전으로 둔다.
 *          - `[[nodiscard]] bool readState( Archive& archive )`: 받은 바이트를 바로 읽는다(`SW_DECLARE_STATE_IO` 가 낸다). 읽지 못하면 코덱이 경고하고 지금 값을 둔다.
 *          - `void restoreState( vector<uint8>&& bytes )`: 바로 읽지 않는 컴포넌트만 둔다(아직 `onBeginPlay` 전이면 보관했다가 시작할 때 적용, 읽은 뒤 더 할 일). 있으면 코덱은 `readState` 대신 이것을 부른다.
 *          - `const vector<uint8>& getPendingStateBytes() const`: 시작 전에 보관한 바이트다(보관하는 컴포넌트만 둔다 — `DeferredStateRestore` 를 쓰면 그 틀이 대신한다).
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include <type_traits>
#include <utility>

namespace sw
{
    struct TypeInfo;

    class Component;
    class GameObject;
    class GameObjectManager;
    class SceneIterationKey;

    namespace ComponentStateCodecTraits
    {
        /** @brief @p T 가 시작 전에 받은 상태를 보이는 `getPendingStateBytes()` 를 가졌는지 봅니다(C++17 이라 `requires` 를 쓰지 않는다). */
        template <typename T, typename = void>
        struct HasPendingState : std::false_type
        {
        };
        template <typename T>
        struct HasPendingState<T, std::void_t<decltype( std::declval<const T&>().getPendingStateBytes() )>> : std::true_type
        {
        };
        /** @brief @p T 가 받은 바이트를 스스로 다루는 `restoreState( vector<uint8>&& )` 를 가졌는지 봅니다. */
        template <typename T, typename = void>
        struct HasRestoreState : std::false_type
        {
        };
        template <typename T>
        struct HasRestoreState<T, std::void_t<decltype( std::declval<T&>().restoreState( std::declval<vector<uint8>&&>() ) )>> : std::true_type
        {
        };
        /** @brief @p T 가 바로 읽는 `readState( Archive& )` 를 가졌는지 봅니다(`SW_DECLARE_STATE_IO` 가 낸다). */
        template <typename T, typename = void>
        struct HasReadState : std::false_type
        {
        };
        template <typename T>
        struct HasReadState<T, std::void_t<decltype( std::declval<T&>().readState( std::declval<Archive&>() ) )>> : std::true_type
        {
        };
        /** @brief 코덱을 만들 수 있는 형식인지 봅니다(`restoreState` 나 `readState` 하나). */
        template <typename T>
        inline constexpr bool kHasStateCodec = HasRestoreState<T>::value || HasReadState<T>::value;
    } // namespace ComponentStateCodecTraits

    /**
     * @struct ComponentStateCodec
     * @brief 형식 하나의 코덱입니다. 등록한 쪽의 저장소에 있고 등록이 빠질 때까지 산다(정적 초기화 · 게임 인스턴스 생성자가 올리고 씬이 읽는다, 게임 스레드).
     * @details 상태 없이 세운 것만 가진 형식은 `_pWrite` · `_pRestore` 가 비고 `_pDespawnViews` 만 찬다. 뜨기 · 되돌리기는 그 줄을 건너뛴다.
     */
    struct SW_API ComponentStateCodec
    {
        using DespawnViewsFunction = void ( * )( const SceneIterationKey& key, GameObjectManager& manager );

        const utf8* _pTypeName;
        const TypeInfo* ( *_pGetType )(); ///< 정적 초기화 순서를 피하려고 쓸 때 묻는다
        void ( *_pWrite )( Component& component, vector<uint8>& outBytes );
        void ( *_pRestore )( Component& component, vector<uint8>&& bytes );
        /** @brief 세이브 상태를 뜬 뒤 이 형식이 세운 런타임 오브젝트를 걷는 일입니다. 세운 것은 상태에서 다시 나오므로 씬 섹션에 실으면 복원 뒤 겹친다. 없으면 nullptr 입니다. */
        DespawnViewsFunction _pDespawnViews{ nullptr };

        // ---- 정적 등록(`ComponentStateCodecRegistrar`)이 쓰는 이름 → 항목 표 면(`NamedEntryRegistry`) ----
        // 정적 등록은 형식 이름으로 올라 같은 이름이 두 번 오면 거절 로그를 남긴다. 게임 인스턴스의 등록(`add`)은 이름 없이 올라 인스턴스가 둘인 테스트도 겹치지 않는다.

        static constexpr const utf8* kEntryKind = "Component state codec";
        const utf8*                  getEntryName() const { return _pTypeName; }
        /** @brief 형식을 묻는 함수가 있고, 뜨기 · 되돌리기가 함께 차거나 둘 다 비고 걷기만 찼으면 true 입니다. */
        bool isEntryValid() const;
        /** @brief 코덱 표입니다(등록 순서). 정적 등록 · 게임 인스턴스 등록이 함께 오른다. */
        static RegistrationList<const ComponentStateCodec>& getEntries();

        /** @brief @p TComponent(`serializeState( StateIO& )` 와 `readState( Archive& )` 또는 `restoreState( vector<uint8>&& )`)의 코덱을 만듭니다. */
        template <typename TComponent>
        static ComponentStateCodec make( const utf8* pTypeName )
        {
            static_assert( ComponentStateCodecTraits::kHasStateCodec<TComponent>, "ComponentStateCodec needs readState or restoreState" );
            return ComponentStateCodec{ pTypeName, &TComponent::StaticType, &ComponentStateCodec::writeState<TComponent>, &ComponentStateCodec::readState<TComponent> };
        }

        /**
         * @brief 받은 상태를 @p component 에 돌려줍니다. `restoreState` 가 있으면 그것에 넘기고, 없으면 바로 읽고 읽지 못하면 경고합니다(지금 값을 둔다).
         * @details 바로 읽는 컴포넌트마다 같은 읽기 · 경고를 두지 않으려고 코덱이 맡는다. 테스트도 이 입구로 되돌린다.
         */
        template <typename TComponent>
        static void restoreComponent( TComponent& component, vector<uint8>&& bytes )
        {
            if constexpr ( ComponentStateCodecTraits::HasRestoreState<TComponent>::value )
            {
                component.restoreState( std::move( bytes ) );
            }
            else
            {
                Archive archive( bytes.data(), bytes.size() );
                if ( component.readState( archive ) == false )
                    warnUnreadableState( component );
            }
        }

        /** @brief 게임 인스턴스의 코덱을 이름 없이 더합니다. 같은 코덱을 두 번 등록하면 무시합니다(true). 같은 형식의 다른 코덱(인스턴스가 둘인 테스트)은 먼저 것을 쓴다. */
        [[nodiscard]] static bool add( const ComponentStateCodec* pCodec );
        /** @brief 코덱을 뺍니다. 올라 있지 않으면 할 일이 없다. */
        static void remove( const ComponentStateCodec* pCodec );
        /**
         * @brief @p object 의 컴포넌트 가운데 코덱이 있는 것마다 지금 상태를 @p outBytes 에 뜹니다(비우고 채운다). 파생 형식은 올린 기반 코덱으로도 뜬다. 뜰 것이 없으면 빈 바이트입니다.
         * @details 짝짓기는 (코덱 형식 이름, 지역 id 키 — `ComponentStableKey`)다.
         */
        static void captureObject( const GameObject& object, vector<uint8>& outBytes );
        /** @brief @p type 의 컴포넌트를 뜨는 코덱이 하나라도 있으면 true 입니다 — 큰 씬을 뜨는 쪽이 형식마다 한 번만 묻는다. */
        [[nodiscard]] static bool hasCodecFor( const TypeInfo& type );
        /**
         * @brief 떠 둔 상태를 다시 지은 @p object 의 컴포넌트에 돌려줍니다(등록을 마친 뒤 — 시작 전이면 컴포넌트가 보관했다가 시작할 때 적용한다).
         * @details 컴포넌트가 없거나(데이터가 바뀌었다) 코덱이 내려갔으면 그 상태를 경고하고 버린다. 바이트가 깨졌으면 오류를 남기고 남은 상태를 버린다.
         */
        static void restoreObject( GameObject& object, const vector<uint8>& bytes );
        /** @brief 올라 있는 줄의 `_pDespawnViews` 를 등록 순서대로 부릅니다. 세이브 봉투가 모든 상태를 뜬 뒤 부른다(걷기가 다른 형식의 상태를 바꾸지 않게). */
        static void despawnViews( const SceneIterationKey& key, GameObjectManager& manager );

    private:
        template <typename TComponent>
        static void writeState( Component& component, vector<uint8>& outBytes )
        {
            TComponent& typed = static_cast<TComponent&>( component );
            if constexpr ( ComponentStateCodecTraits::HasPendingState<TComponent>::value )
            {
                // 보관한 동안은 그 바이트가 곧 상태다 — 지금 값을 쓰면 세이브를 기본값으로 덮는다.
                if ( typed.getPendingStateBytes().empty() == false )
                {
                    outBytes = typed.getPendingStateBytes();
                    return;
                }
            }
            Archive archive;
            StateIO::writeObject( typed, archive );
            archive.writeData( outBytes );
        }
        template <typename TComponent>
        static void readState( Component& component, vector<uint8>&& bytes )
        {
            restoreComponent( static_cast<TComponent&>( component ), std::move( bytes ) );
        }
        /** @brief 바로 읽지 못한 상태를 경고합니다(형식 · 오브젝트 이름). */
        static void warnUnreadableState( const Component& component );
    };

    /** @brief `SW_COMPONENT_STATE_CODEC` · `StatefulComponentRegistrar` 가 두는 정적 등록자입니다. 형식 이름으로 올라 겹치면 거절하고, 모듈이 내려가면 뺀다. */
    SW_DEFINE_NAMED_ENTRY_REGISTRAR( ComponentStateCodecRegistrar, ComponentStateCodec );
} // namespace sw

/** @brief 엔진 컴포넌트 @p Type 의 상태 코덱을 등록합니다(그 컴포넌트의 .cpp, 파일 범위, `namespace sw` 안). */
#define SW_COMPONENT_STATE_CODEC( Type )                                                                                            \
    static const ::sw::ComponentStateCodec          sw_componentStateCodec_##Type = ::sw::ComponentStateCodec::make<Type>( #Type ); \
    static const ::sw::ComponentStateCodecRegistrar sw_componentStateCodecRegistrar_##Type{ &sw_componentStateCodec_##Type, ::sw::SourceLocation::current() };
