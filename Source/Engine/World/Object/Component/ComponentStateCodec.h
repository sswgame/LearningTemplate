/**
 * @file ComponentStateCodec.h
 * @brief PROPERTY 밖의 컴포넌트 런타임 상태(`serializeState` · `readState`)를 오브젝트 하나씩 뜨고 되돌리는 형식마다의 코덱과 그 등록입니다.
 * @details 리플렉션 PROPERTY 는 오브젝트 상태가 이미 옮긴다. 보통 클래스로 든 시뮬레이션(지형 편집 · 부지 배치 · 디렉터)은 그 밖이라, 오브젝트를 내렸다 다시 짓는 길(스트리밍 셀 ·
 *          데이터 레이어 묶음 · 하위 레벨), 씬을 넘는 오브젝트(`SceneSubsystem::markPersistent`), 세이브 · 핫 리로드 봉투(`GameStateSnapshot`)가 모두 이 코덱 하나로 싣는다 —
 *          길마다 다른 목록을 두면 한 길만 빠진 상태가 생긴다. 언리얼 `UObject::Serialize` 재정의가 레벨 스트리밍 · 세이브에 함께 실리는 자리다.
 *          등록: 게임 형식은 `StatefulComponentAutoRegister` · `GameStateSnapshot::registerStatefulComponent`, 엔진 형식은 `SW_COMPONENT_STATE_CODEC`.
 *          상태에서 다시 세우는 오브젝트는 스냅샷 앞에 걷지 않는다. 세울 때 파생으로 적혀(`Component::recordSpawnedChild`) 씬 섹션에 실리지 않고, 복원이 (주인, 차례)로 짝짓는다.
 *
 *          컴포넌트 쪽 약속(`make` 가 static_assert 로 본다):
 *          - `void serializeState( StateIO& io )`: 지금 상태를 쓴다. 첫 값은 그 컴포넌트의 형식 버전으로 둔다.
 *          - `[[nodiscard]] bool readState( Archive& archive )`: 받은 바이트를 읽는다(`SW_DECLARE_STATE_IO` 류가 낸다). 읽지 못하면 지금 값을 둔다.
 *          - 받은 자리에서 읽지 못하는 컴포넌트(카탈로그 · 플레이 시작을 기다린다)는 `SW_DEFERRED_STATE_RESTORE( 멤버 )` 로 선언한다. 코덱은 그 `DeferredStateRestore` 에 바이트를 넘기고,
 *            들고 있는 동안은 그 바이트를 그대로 뜬다. 손으로 바이트를 보관하는 `restoreState` · `getPendingStateBytes` 는 `make` 가 거절한다.
 *          읽은 뒤에는 두 길 모두 `Component::onStateApplied` 가 불린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include <type_traits>
#include <utility>

namespace sw
{
    struct TypeInfo;

    class Component;
    class GameObject;
    struct ObjectIDRemap;

    namespace ComponentStateCodecTraits
    {
        /** @brief @p T 가 `SW_DEFERRED_STATE_RESTORE` 로 늦은 적용을 선언했는지 봅니다(C++17 이라 `requires` 를 쓰지 않는다). */
        template <typename T, typename = void>
        struct IsDeferred : std::false_type
        {
        };
        template <typename T>
        struct IsDeferred<T, std::void_t<decltype( std::declval<T&>().getDeferredStateRestore() )>> : std::true_type
        {
        };
        /** @brief @p T 가 bool 을 돌려주는 `readState( Archive& )` 를 가졌는지 봅니다. */
        template <typename T, typename = void>
        struct HasReadState : std::false_type
        {
        };
        template <typename T>
        struct HasReadState<T, std::void_t<decltype( std::declval<T&>().readState( std::declval<Archive&>() ) )>>
            : std::is_same<bool, decltype( std::declval<T&>().readState( std::declval<Archive&>() ) )>
        {
        };
        /** @brief 손으로 바이트를 보관하는 `restoreState` 가 있는지 봅니다. 있으면 코덱이 거절한다(보관은 `DeferredStateRestore` 하나로 한다). */
        template <typename T, typename = void>
        struct HasHandRestore : std::false_type
        {
        };
        template <typename T>
        struct HasHandRestore<T, std::void_t<decltype( std::declval<T&>().restoreState( std::declval<vector<uint8>&&>() ) )>> : std::true_type
        {
        };
        /** @brief 손으로 보관한 바이트를 보이는 `getPendingStateBytes` 가 있는지 봅니다. 있으면 코덱이 거절한다. */
        template <typename T, typename = void>
        struct HasHandPendingBytes : std::false_type
        {
        };
        template <typename T>
        struct HasHandPendingBytes<T, std::void_t<decltype( std::declval<const T&>().getPendingStateBytes() )>> : std::true_type
        {
        };
    } // namespace ComponentStateCodecTraits

    /**
     * @struct ComponentStateCodec
     * @brief 형식 하나의 코덱입니다. 등록한 쪽의 저장소에 있고 등록이 빠질 때까지 산다(정적 초기화 · 게임 인스턴스 생성자가 올리고 씬이 읽는다, 게임 스레드).
     */
    struct SW_API ComponentStateCodec
    {
        const utf8* _pTypeName;
        const TypeInfo* ( *_pGetType )(); ///< 정적 초기화 순서를 피하려고 쓸 때 묻는다
        /** 쓰지 못하면(길이 한도) 빈 바이트와 false 다. 실을 상태가 없는 빈 바이트와 true 와 다르다. @p pObjectIDRecord 가 있으면 실은 오브젝트 id 를 더한다 */
        bool ( *_pWrite )( Component& component, vector<uint8>& outBytes, vector<uint64>* pObjectIDRecord );
        void ( *_pRestore )( Component& component, vector<uint8>&& bytes, const shared_ptr<const ObjectIDRemap>& pRemap );

        // ---- 정적 등록(`ComponentStateCodecAutoRegister`)이 쓰는 이름 → 항목 표 면(`NamedEntryRegistry`) ----
        // 정적 등록은 형식 이름으로 올라 같은 이름이 두 번 오면 거절 로그를 남긴다. 게임 인스턴스의 등록(`subscribe`)은 이름 없이 올라 인스턴스가 둘인 테스트도 겹치지 않는다.

        static constexpr const utf8* kEntryType = "Component state codec";
        const utf8*                  getEntryName() const { return _pTypeName; }
        /** @brief 코덱 표입니다(등록 순서). 정적 등록 · 게임 인스턴스 등록이 함께 오른다. */
        static RegistrationList<const ComponentStateCodec>& getEntries();

        /** @brief @p TComponent 의 코덱을 만듭니다. 약속(파일 머리말)을 어긴 형식은 컴파일이 멈춘다. */
        template <typename TComponent>
        static ComponentStateCodec make( const utf8* pTypeName ) noexcept
        {
            using namespace ComponentStateCodecTraits;
            static_assert( HasReadState<TComponent>::value, "ComponentStateCodec needs [[nodiscard]] bool readState( Archive& ) - declare SW_DECLARE_STATE_IO or its variants" );
            static_assert( HasHandRestore<TComponent>::value == false && HasHandPendingBytes<TComponent>::value == false,
                           "do not hold restore bytes by hand (restoreState / getPendingStateBytes) - declare SW_DEFERRED_STATE_RESTORE( member ) and open it when ready" );
            return ComponentStateCodec{ pTypeName, &TComponent::StaticType, &ComponentStateCodec::writeState<TComponent>, &ComponentStateCodec::readState<TComponent> };
        }

        /**
         * @brief 받은 상태를 @p component 에 돌려줍니다. 늦은 적용을 선언했으면 그 칸(`DeferredStateRestore::receive`)에 넘기고, 아니면 바로 읽고 읽지 못하면 경고합니다(지금 값을 둔다).
         * @details 바로 읽는 컴포넌트마다 같은 읽기 · 경고를 두지 않으려고 코덱이 맡는다. 테스트도 이 입구로 되돌린다.
         */
        template <typename TComponent>
        // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): 늦은 적용 갈래가 옮긴다 — 바로 읽는 형식의 인스턴스에서는 `if constexpr` 가 그 갈래를 뺀다
        static void restoreComponent( TComponent& component, vector<uint8>&& bytes, const shared_ptr<const ObjectIDRemap>& pRemap = {} )
        {
            if constexpr ( ComponentStateCodecTraits::IsDeferred<TComponent>::value )
            {
                component.getDeferredStateRestore().receive( component, std::move( bytes ), pRemap );
            }
            else
            {
                Archive archive( bytes.data(), bytes.size() );
                archive.setObjectIDRemap( pRemap.get() );
                const bool bRestored = component.readState( archive );
                finishRestore( component, bRestored );
            }
        }

        /**
         * @brief 게임 인스턴스의 코덱을 이름 없이 올리고 그 등록을 소유하는 구독을 돌려줍니다. 구독을 놓으면 빠진다. 코덱은 구독보다 오래 살아야 한다.
         * @details 같은 형식의 다른 코덱(인스턴스가 둘인 테스트)은 먼저 것을 쓴다. null 이거나 이미 오른 코덱이면 빈 구독이다(먼저 받은 구독이 그 등록을 쥔다).
         */
        [[nodiscard]] static Subscription subscribe( const ComponentStateCodec* pCodec );
        /**
         * @brief @p object 의 컴포넌트 가운데 코덱이 있는 것마다 지금 상태를 @p outBytes 에 뜹니다(비우고 채운다). 파생 형식은 올린 기반 코덱으로도 뜬다. 뜰 것이 없으면 빈 바이트와 true 입니다.
         * @return 코덱 하나라도 쓰지 못했거나(길이 한도) 몸 상태를 못 떴으면 오류를 남기고 false 이며 @p outBytes 는 비어 있다 — 일부만 뜬 상태를 내지 않는다.
         *         부르는 쪽이 실패에서 무엇을 멈출지 정한다(세이브 · 리플레이 키는 통째로 거절한다).
         * @details 짝짓기는 (코덱 형식 이름, 지역 id 키 — `ComponentStableKey`)다.
         *          파생을 세운 컴포넌트(`Component::recordSpawnedChild` 의 주인)마다 그 몸들의 상태도 (차례 열쇠, 몸을 이 함수로 뜬 바이트)로 함께 싣는다.
         *          주인이 몸의 상태를 손으로 싣지 않아도 디렉터의 적 · 외형 부품 · 절단 조각 · 플레이어 몸이 모두 같은 길로 실린다(언리얼 리플레이가 스폰 액터를 Owner 아래 싣는 자리).
         *          @p pObjectIDRecord 가 있으면 바이트에 값 그대로 실은 오브젝트 id 를 더합니다(겹칠 수 있다). `DeferredStateRestore` 가 들고 있는 바이트의 id 는 모르고 지나갑니다.
         */
        [[nodiscard]] static bool captureObject( const GameObject& object, vector<uint8>& outBytes, vector<uint64>* pObjectIDRecord = nullptr );
        /** @brief @p type 의 컴포넌트를 뜨는 코덱이 하나라도 있으면 true 입니다 — 큰 씬을 뜨는 쪽이 형식마다 한 번만 묻는다. */
        [[nodiscard]] static bool hasCodecFor( const TypeInfo& type );
        /**
         * @brief 떠 둔 상태를 다시 지은 @p object 의 컴포넌트에 돌려줍니다(등록을 마친 뒤 — 시작 전이면 늦은 적용을 선언한 컴포넌트가 들고 있다가 열 때 적용한다).
         * @details 컴포넌트가 없거나(데이터가 바뀌었다) 코덱이 내려갔으면 그 상태를 경고하고 버린다. 바이트가 깨졌으면 오류를 남기고 남은 상태를 버린다.
         *          파생 몸의 상태는 주인 컴포넌트의 상태보다 먼저 매니저에 둔다(`GameObjectManager::restoreDerivedStates`). 주인이 상태를 받으며 바로 다시 세워도 짝지어진다.
         *          @p pRemap 은 바이트에 raw 로 실린 오브젝트 id(`StateIO::objectID`)를 지금 id 로 옮기는 표입니다. 늦게 적용하는 컴포넌트는 바이트와 함께 쥔다.
         */
        static void restoreObject( GameObject& object, const vector<uint8>& bytes, const shared_ptr<const ObjectIDRemap>& pRemap = {} );
        /**
         * @brief 떠 둔 상태 @p bytes 가운데 지금 상태 @p current(`captureObject`)와 바이트가 다르거나 지금 쪽에 없는 컴포넌트 기록만 @p object 에 다시 입힙니다. 파생 몸 기록은 다시 두지 않습니다.
         * @details 되살린 파생 몸이 시작(onBeginPlay)하며 스폰 초기화로 바꾼 칸을 읽은 상태로 돌려놓는 데 쓴다(`GameObjectManager::dispatchPendingBeginPlay`).
         */
        static void restoreChangedEntries( GameObject& object, const vector<uint8>& bytes, const vector<uint8>& current, const shared_ptr<const ObjectIDRemap>& pRemap = {} );
        /**
         * @brief `captureObject` 바이트 둘(@p before · @p after)에서 바이트가 다르거나 한쪽에만 있는 기록을 `형식(열쇠)` 로 쉼표로 이어 돌려줍니다. 같으면 빈 글입니다.
         * @details 진단이다 — 오브젝트 하나의 상태가 바뀌었다는 것만으로는 어느 컴포넌트의 칸을 고칠지 모른다(`GameObjectManager.DerivedStateOverwritten`).
         */
        static string describeChangedEntries( const vector<uint8>& before, const vector<uint8>& after );
        /** @brief 읽은 결과를 마칩니다. 거절이면 경고(형식 · 오브젝트 이름)를 남기고, 두 경우 모두 `onStateApplied` 를 부릅니다. 바로 읽기와 늦은 적용(`DeferredStateRestore`)이 함께 쓴다. */
        static void finishRestore( Component& component, bool bRestored );

    private:
        template <typename TComponent>
        static bool writeState( Component& component, vector<uint8>& outBytes, vector<uint64>* pObjectIDRecord )
        {
            TComponent& typed = static_cast<TComponent&>( component );
            if constexpr ( ComponentStateCodecTraits::IsDeferred<TComponent>::value )
            {
                // 들고 있는 동안은 그 바이트가 곧 상태다. 지금 값을 쓰면 세이브를 기본값으로 덮는다.
                const vector<uint8>& heldBytes = typed.getDeferredStateRestore().getHeldBytes();
                if ( heldBytes.empty() == false )
                {
                    outBytes = heldBytes;
                    return true;
                }
            }
            return StateIO::writeBytes( typed, outBytes, pObjectIDRecord ); // 상태 값 0 바이트(성공)와 한도를 넘은 실패를 반환값이 가른다
        }
        template <typename TComponent>
        static void readState( Component& component, vector<uint8>&& bytes, const shared_ptr<const ObjectIDRemap>& pRemap )
        {
            restoreComponent( static_cast<TComponent&>( component ), std::move( bytes ), pRemap );
        }

        /** @brief 형식을 묻는 함수와 뜨기 · 되돌리기가 모두 찼으면 true 입니다. */
        bool isEntryValid() const;
    };

    /** @brief `SW_COMPONENT_STATE_CODEC` · `StatefulComponentAutoRegister` 가 두는 정적 등록자입니다. 형식 이름으로 올라 겹치면 거절하고, 모듈이 내려가면 뺀다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( ComponentStateCodecAutoRegister, ComponentStateCodec );
} // namespace sw

/** @brief 엔진 컴포넌트 @p Type 의 상태 코덱을 등록합니다(그 컴포넌트의 .cpp, 파일 범위, `namespace sw` 안). */
#define SW_COMPONENT_STATE_CODEC( Type ) \
    SW_STATIC_REGISTRATION( componentStateCodec, ::sw::ComponentStateCodec, ::sw::ComponentStateCodecAutoRegister, Type, ::sw::ComponentStateCodec::make<Type>( #Type ) );
