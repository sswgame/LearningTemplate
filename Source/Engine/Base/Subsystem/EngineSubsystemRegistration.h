/**
 * @file EngineSubsystemRegistration.h
 * @brief 엔진 서브시스템과 서브시스템 칸을 그 객체를 범위에 넣는 .cpp 에서 등록하는 틀입니다 — 중앙 목록이 없습니다.
 *
 * @details 언리얼 `UEngineSubsystem` 이 모듈 안에서 스스로 등록되고 `GEngine->GetEngineSubsystem<T>()` 로 타입으로 찾히는 것과 같은 모양입니다.
 *          | 줄 | 하는 일 |
 *          | --- | --- |
 *          | `SW_ENGINE_SUBSYSTEM( Type, 단계, 공장 )` | 서브시스템을 만들고 그 칸을 묶는다. 공장 자리에 `engine::kDefaultSubsystemFactory` 를 두면 인자 없이 만든다 |
 *          | `SW_ENGINE_SUBSYSTEM_SLOT( Type )` | 다른 공장이 범위에 건 `Type`(값 묶음 · 안의 객체 · 창구)을 서브시스템 칸에 묶는다 |
 *          - 필수 여부 · const · 게임 모듈 노출은 타입 헤더의 칸 선언(`SW_SUBSYSTEM_SLOT`, `Core/Subsystem/SubsystemSlot.h`)이 말한다 — 부르는 TU 가 컴파일 때 알아야 한다.
 *            `GameVisible` 이면 게임 모듈(SWGame)의 범위에도 건다(`engine::EngineScopeUtil::linkModuleSubsystems`), `HostOnly` 면 호스트 · 에디터 전용, `ScopeOnly` 면 엔진 안에서만 찾는다.
 *          - 게임 인스턴스와 함께 비울 상태가 있는지도 형식이 말한다. 경계 함수 둘(`resetGameInstanceState` · `findGameInstanceStateName`)과 키 선언 `kSimulationState` 를 함께 둔다
 *            (`kGameInstanceStateConsistent` — 하나라도 빠지면 등록 줄이 컴파일되지 않는다).
 *          - 단계: `Shared`(초기화 · 종료할 것이 없고 수명만 있는 공용 서브시스템 — 엔진 범위의 어느 것보다 먼저 서고 나중에 사라진다) · `Startup`(기동 단계).
 *          - 의존은 한 번만 적는다. 공장이 다른 서브시스템을 받으면(`scope.get<T>()`) 그 자리에서 T 의 공장을 먼저 돌리고, 받은 서브시스템에 수명으로 기댄다고
 *            범위에 적는다(`SubsystemCollection::addDependency` — 먼저 서고 늦게 내린다). 언리얼 `Collection.InitializeDependency<T>()` 와 같은 자리다.
 *            받지 않는 순서(초기화 때 칸으로 읽는 것)만 서브시스템이 선언한다(`Subsystem::getSubsystemDependencies`).
 *            받지 않은 공장끼리는 이름 순으로 돈다(링크 순서에 기대지 않는다). 순환 · 더 늦은 단계의 타입 · 등록 없이 같은 단계에 걸린 타입을 받으면 기동이 멈춘다.
 *          서브시스템을 더하려면 클래스(칸 선언 포함)를 쓰고 그 .cpp 에 등록 한 줄을 둔다. 칸 선언이 빠지면 등록 줄이 컴파일되지 않고, 등록 줄이 빠지면 그 칸을 읽는 쪽이
 *          링크 오류이며, 필수 칸이 비면 엔진이 그 이름을 대며 서지 않는다(`engine::EngineScopeUtil::linkEngineSubsystems`). 클라이언트 전용 폴더(Renderer)는 Server 타깃이 짓지 않으므로 그 등록도 없다.
 *          호스트가 다른 서브시스템은 형식의 `kSubsystemHost` 로 말하고(전용 서버는 창 · RHI · 렌더러 · 렌더 스레드 · 씬 디바이스를 만들지 않는다), 목록이 `EngineSubsystemFactoryContext::_host` 로 거른다.
 *
 *          이 헤더는 엔진 바닥 층(0)이다 — 위 층의 형식은 앞으로 선언만 한다. 공장이 읽는 호스트 값(`engine::EngineSubsystemFactoryContext::StartupContext`)도 여기 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationChain.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

#include <type_traits>

namespace sw
{
    struct CommandletState;

    namespace engine
    {
        /**
         * @brief 공장 하나가 받는 값입니다. `_host` 는 모든 공장이 받고, 기동 단계 공장만 `_pStartupContext` 이 채워져 있다.
         * @details 호스트가 직접 쓰는 서브시스템을 공장이 여기에 적어 돌려주지 않는다 — 호스트는 범위에서 타입으로 찾는다(`SubsystemCollection::find`). 적는 칸과 범위의 칸이 두 벌이었다.
         *          `_host` 는 이 프로세스의 호스트 하나다(`EngineSubsystemHost`). 이 호스트와 겹치지 않는 등록의 공장은 `createSubsystems` 가 부르지 않는다 — 공장이 역할을 보고 거르지 않는다.
         *          기본값이 없다: 호스트를 넘기지 않은 빌드가 모든 공장을 조용히 거르거나 모두 만들지 않게 한다.
         */
        struct EngineSubsystemFactoryContext
        {
            /** @brief 기동 단계 공장이 읽는 호스트별 값입니다(`Engine::initialize` 가 채운다). */
            struct StartupContext
            {
                CommandletState& _headlessState;
                bool             _bHeadlessRequested{ SW_FALSE }; ///< 명령줄이 헤드리스 작업을 청했다(`CommandletRegistration::isAnyRequested`) — 오디오는 장치를 열지 않는다
                /// 시나리오 재생(`-scenario=`)이다. 오디오는 장치를 열지 않고 게임 스레드에서 프레임 시간만큼 렌더한다(언리얼 `-deterministicaudio` 자리).
                /// 장치 스레드가 벽시계로 당기면 음악 시계가 고정 프레임 시간과 어긋나 결정성이 깨지고 배속 실행이 음악 길이에 묶인다. `-vsync` 를 끄는 판정(`IRHIDevice`)과 같은 인자다.
                bool _bScenarioPlayback{ SW_FALSE };
            };

            SubsystemHostMask _host;
            StartupContext*   _pStartupContext{ nullptr };

            explicit EngineSubsystemFactoryContext( SubsystemHostMask host )
                : _host{ host }
            {
            }
        };

        /** @brief 서브시스템을 만드는 범위(단계)입니다. 단계 사이의 순서는 호스트가 정한다(서브시스템 범위가 먼저 선다). 앞 단계일수록 값이 작다. */
        ENUM()
        enum class EngineSubsystemPhase : uint8
        {
            Shared,
            Startup,
        };

        /** @brief 서브시스템 칸 바인딩의 결과 갈래입니다(`EngineRegistrationList::SlotTable::linkSubsystemSlots`). */
        ENUM()
        enum class EngineSubsystemLinkType : uint8
        {
            Linked,          ///< 모든 필수 칸을 찾았다
            MissingRequired, ///< 필수 칸이 비었다(`_pTypeName` 이 그 타입) — 칸은 찾은 만큼 묶였고 호스트는 서지 않고 끊는다
            AlreadyLinked,   ///< 다른 범위가 이미 묶여 있다 — 프로세스당 엔진 하나라 칸을 건드리지 않았다
        };

        /**
         * @struct EngineSubsystemLinkResult
         * @brief 서브시스템 칸 바인딩의 결과입니다. `_type` 가 `Linked` 가 아니면 호스트는 서지 않는다.
         */
        struct EngineSubsystemLinkResult
        {
            EngineSubsystemLinkType _type;      ///< 결과 갈래
            const utf8*             _pTypeName; ///< `MissingRequired` 면 비어 있는 필수 칸의 타입 이름(이름 순으로 첫 것), 그 밖에는 nullptr

            [[nodiscard]] bool isLinked() const { return _type == EngineSubsystemLinkType::Linked; }
        };

        class ScopedEngineSubsystemFactory;
        class EngineSubsystemPhaseState;

        /** @brief 공장입니다. 범위에 서브시스템을 넣고 안의 객체를 범위에 겁니다. 다른 서브시스템은 `scope.get<T>()` 로 받는다. */
        using EngineSubsystemFactory = void ( * )( ScopedEngineSubsystemFactory& scope, EngineSubsystemFactoryContext& build );

        /**
         * @struct EngineSubsystemSlotRegistration
         * @brief 서브시스템 칸 하나의 등록입니다(`SW_ENGINE_SUBSYSTEM_SLOT` 이 정적으로 둔다). 만들 때 목록에 달리기만 한다.
         */
        struct SW_API EngineSubsystemSlotRegistration
        {
            const utf8*    _pTypeName;                                           ///< 오류 문구 · 정렬에 쓰는 타입 이름
            uint64         _typeHash;                                            ///< 범위에서 찾는 타입 해시(`Hash::computeTypeKey`)
            SubsystemSlot* _pSlot;                                               ///< 그 타입의 칸(`T::s_subsystemSlot`)
            bool ( *_pfnRegisterBorrowed )( SubsystemCollection& scope, void* ); ///< 모듈 범위에 그 타입으로 건다(`SubsystemCollection::registerBorrowed<T>`)
            Requirement                            _requirement;                 ///< 헤더의 칸 선언이 정한 필수 여부
            SubsystemVisibility                    _visibility;                  ///< 헤더의 칸 선언이 정한 게임 모듈 노출
            const EngineSubsystemSlotRegistration* _pNext;                       ///< 목록의 다음(먼저 단 쪽)

            EngineSubsystemSlotRegistration( RegistrationChain<const EngineSubsystemSlotRegistration>& chain, const utf8* pTypeName, uint64 typeHash, SubsystemSlot& slot, bool ( *pfnRegisterBorrowed )( SubsystemCollection&, void* ),
                                             Requirement requirement, SubsystemVisibility visibility ) noexcept; // 정적 등록 계약: 사슬에 다는 일뿐이다(`StaticAutoRegisterSite`)
            EngineSubsystemSlotRegistration( const EngineSubsystemSlotRegistration& )            = delete;
            EngineSubsystemSlotRegistration& operator=( const EngineSubsystemSlotRegistration& ) = delete;

            /** @brief 엔진 이미지의 칸 등록 사슬입니다(`SW_ENGINE_SUBSYSTEM_SLOT` 이 단다). 읽는 쪽은 엔진이 든 `EngineRegistrationList` 하나다. */
            static RegistrationChain<const EngineSubsystemSlotRegistration>& getChain();
        };

        /**
         * @struct EngineSubsystemRegistration
         * @brief 서브시스템 공장 하나의 등록입니다(`SW_ENGINE_SUBSYSTEM` 이 정적으로 둔다).
         */
        struct SW_API EngineSubsystemRegistration
        {
            const utf8*                        _pTypeName;  ///< 오류 문구 · 공장 순서에 쓰는 타입 이름
            uint64                             _typeHash;   ///< `get<T>` 가 찾는 타입 해시
            EngineSubsystemPhase               _stage;      ///< 만드는 단계
            EngineSubsystemFactory             _pfnFactory; ///< 만드는 법
            MemoryTag                          _memoryTag;  ///< 공장이 도는 동안 거는 할당 태그(등록 줄 형식의 `kSubsystemMemoryTag` — `EngineSubsystemMemoryTag`)
            SubsystemHostMask                  _host;       ///< 공장을 부르는 호스트(`EngineRegistrationOps::computeFactoryHost`). 겹치지 않는 호스트에서는 공장을 부르지 않는다
            const EngineSubsystemRegistration* _pNext;      ///< 목록의 다음(먼저 단 쪽)

            EngineSubsystemRegistration( RegistrationChain<const EngineSubsystemRegistration>& chain, const utf8* pTypeName, uint64 typeHash, EngineSubsystemPhase stage, EngineSubsystemFactory pfnFactory, MemoryTag memoryTag,
                                         SubsystemHostMask host ) noexcept;
            EngineSubsystemRegistration( const EngineSubsystemRegistration& )            = delete;
            EngineSubsystemRegistration& operator=( const EngineSubsystemRegistration& ) = delete;

            /** @brief 엔진 이미지의 공장 등록 사슬입니다(`SW_ENGINE_SUBSYSTEM` 이 단다). 읽는 쪽은 엔진이 든 `EngineRegistrationList` 하나다. */
            static RegistrationChain<const EngineSubsystemRegistration>& getChain();
        };

        /**
         * @class ScopedEngineSubsystemFactory
         * @brief 공장 하나가 받는 범위입니다 — 넣기(`emplaceSubsystem` · `addSubsystem` · `registerBorrowed` · `expose` · `exposeMember`)는 범위 그대로이고, 받기(`get`)는 의존을 적는다.
         * @details `get<T>` 는 T 를 만드는 같은 단계 공장을 아직 돌리지 않았으면 먼저 돌리고, 이 공장이 만든 서브시스템이 T 의 주인에 기댄다고 범위에 적는다
         *          (언리얼 `FSubsystemCollectionBase::InitializeDependency<T>()`). 그래서 만드는 순서와 수명 의존을 따로 적지 않는다 — 두 벌이면 어긋났다.
         *          만든 객체가 기동 뒤에 범위를 쓰려고 들고 가는 경우(모듈 단계 · 렌더러 창구)는 `getScope` 로 그 범위를 넘긴다 — 공장 안의 받기에는 쓰지 않는다.
         */
        REFLECT( DevReflect )
        class SW_API ScopedEngineSubsystemFactory
        {
        public:
            REFLECT_BODY( DevReflect );
            ScopedEngineSubsystemFactory( EngineSubsystemPhaseState& state, SubsystemCollection& scope, uint32 recordIndex );
            ScopedEngineSubsystemFactory( const ScopedEngineSubsystemFactory& )            = delete;
            ScopedEngineSubsystemFactory& operator=( const ScopedEngineSubsystemFactory& ) = delete;

            /** @brief `SubsystemCollection::emplaceSubsystem` 과 같습니다. */
            template <class TSubsystem, class... TArgs>
            TSubsystem& emplaceSubsystem( TArgs&&... args )
            {
                return _scope.emplaceSubsystem<TSubsystem>( std::forward<TArgs>( args )... );
            }
            /** @brief `SubsystemCollection::addSubsystem` 과 같습니다(호스트가 넘긴 대역). */
            template <class TSubsystem>
            TSubsystem& addSubsystem( unique_ptr<TSubsystem> subsystem )
            {
                return _scope.addSubsystem( std::move( subsystem ) );
            }
            /** @brief `SubsystemCollection::registerBorrowed` 와 같습니다. */
            template <class T>
            [[nodiscard]] bool registerBorrowed( T* pObject )
            {
                return _scope.registerBorrowed( pObject );
            }
            /** @brief `SubsystemCollection::exposeMember` 와 같습니다. */
            template <class TInterface, class TOwner>
            [[nodiscard]] bool exposeMember( TOwner& owner, TInterface& member )
            {
                return _scope.exposeMember<TInterface>( owner, member );
            }
            /**
             * @brief 서브시스템 @p T 를 받습니다. 같은 단계의 등록이면 그 공장을 먼저 돌리고 수명 의존을 적으며, 앞 단계의 것 · 등록이 없는 상위 범위의 것은 그대로 찾는다.
             * @details 받을 수 없으면(`resolveDependency` 의 오류) 두 이름을 대며 멈춘다 — 폴백이 없다.
             */
            template <class T>
            T& get() const
            {
                requireDependency( Hash::computeTypeKey<std::remove_const_t<T>>(), Hash::computeTypeKey<T>(), SW_FUNCTION_SIGNATURE );
                return ISubsystemLocator::getSubsystemFrom<T>( &_scope );
            }
            /** @brief 만든 객체가 기동 뒤에 쓰려고 들고 가는 범위이고, 몸통이 함수 하나인 짝을 `addStep` 으로 넣는 자리입니다. 공장 안의 받기에는 `get` 을 쓴다. */
            SubsystemCollection& getScope() { return _scope; }

        private:
            /** @brief @p typeHash(등록 키, const 를 뗀 타입)와 @p lookupHash(찾는 타입) 판정입니다. */
            [[nodiscard]] FUNCTION( TestCallable )
            expected<void> resolveDependencyOf( uint64 typeHash, uint64 lookupHash ) const;
            /** @brief `resolveDependencyOf` 가 오류면 `FatalFormat::reportFatalError` 이다(@p pLookup 은 받은 자리의 함수 이름 — 타입이 들어 있다). */
            void requireDependency( uint64 typeHash, uint64 lookupHash, const utf8* pLookup ) const;

        private:
            EngineSubsystemPhaseState& _state;       ///< 단계 하나를 짓는 동안의 공장 상태(`EngineRegistrationList::FactoryTable::createSubsystems`)
            SubsystemCollection&       _scope;       ///< 넣는 범위
            uint32                     _recordIndex; ///< 지금 도는 공장의 자리(단계 상태 안)
        };

        /**
         * @struct EngineRegistrationList
         * @brief 등록 목록입니다. 등록자가 정적 초기화 때 단 사슬 둘을 하는 일로 나눠 읽는다: 칸 묶기(`_slots`)와 공장 돌리기(`_factories`). `Engine` 이 엔진 이미지의 사슬로 하나를 들고,
         *        테스트는 자기 사슬에 자기 등록을 달아 같은 규칙을 시험한다.
         * @details 엔진 이미지 안에서만 등록한다(개발은 DLL 이라 오브젝트가 모두 들어가고, 배포 정적 링크는 Engine 을 통째로 링크한다 — `sw_link_whole_archive_internal`).
         *          사슬은 목록보다 오래 살아야 한다(엔진 이미지의 사슬은 프로세스 수명이다).
         */
        struct SW_API EngineRegistrationList
        {
            /** @class SlotTable @brief 서브시스템 칸의 등록이고, 칸을 묶은 범위를 든다. */
            REFLECT( DevReflect )
            class SW_API SlotTable
            {
            public:
                REFLECT_BODY( DevReflect );
                explicit SlotTable( const RegistrationChain<const EngineSubsystemSlotRegistration>& chain )
                    : _chain{ chain }
                    , _pLinkedScope{ nullptr }
                {
                }
                SlotTable( const SlotTable& )            = delete;
                SlotTable& operator=( const SlotTable& ) = delete;

                /**
                 * @brief @p subsystems(부모 범위까지)에서 칸마다 그 타입을 한 번 찾아 둡니다.
                 * @details 칸은 타입마다 프로세스에 하나라 묶는 범위도 하나다(프로세스당 엔진 하나 — 언리얼 `GEngine` 하나와 같은 계약). 이미 다른 범위가 묶여 있으면
                 *          칸을 덮지 않고 `AlreadyLinked` 다 — 뒤의 엔진이 앞 엔진의 조회 대상을 소리 없이 바꾸지 않는다. 동시에 엔진 둘이 필요해지면(에디터 다중 미리보기 ·
                 *          인프로세스 서버) 칸을 컨텍스트로 옮긴다.
                 */
                [[nodiscard]] EngineSubsystemLinkResult linkSubsystemSlots( const ISubsystemLocator& subsystems );
                /** @brief @p subsystems 가 묶은 범위면 칸을 모두 비웁니다. 다른 범위(묶지 못한 두 번째 엔진)는 아무것도 하지 않는다 — 앞 엔진의 칸을 비우지 않는다. */
                void unlinkSubsystemSlots( const ISubsystemLocator& subsystems );
                /** @brief 지금 묶인 범위입니다. 묶지 않았으면 nullptr 입니다. */
                [[nodiscard]] const ISubsystemLocator* findLinkedScope() const { return _pLinkedScope; }
                /** @brief @p typeHash 가 게임 모듈에 보이지 않는(`GameVisible` 이 아닌) 서브시스템 칸이면 true 입니다(등록이 없는 타입은 false). */
                [[nodiscard]] bool isHostOnlySubsystem( uint64 typeHash ) const;
                /**
                 * @brief 지금 칸의 객체를 @p outScope 에 그 타입으로 빌려 겁니다. 빈 칸은 걸지 않는다.
                 * @param bGameModuleOnly true 면 `GameVisible` 칸만, false 면 `HostOnly` 칸까지 건다. `ScopeOnly` 칸은 어느 쪽에도 걸지 않는다.
                 * @param bSkipAlreadyBound true 면 @p outScope 에 이미 걸린 타입은 건너뛴다. false 면 겹침은 결함이라 멈춘다.
                 */
                void linkModuleSubsystems( SubsystemCollection& outScope, bool bGameModuleOnly, bool bSkipAlreadyBound ) const;

            private:
                /** @brief 지금 칸에서 비어 있는 필수 칸의 타입 이름(이름 순으로 첫 것)입니다. 모두 있으면 nullptr 입니다. */
                [[nodiscard]] FUNCTION( TestCallable )
                const utf8* findMissingRequiredSubsystem() const;

            private:
                const RegistrationChain<const EngineSubsystemSlotRegistration>& _chain;        ///< 칸 등록(나중에 단 것이 앞). 칸은 등록이 가리키는 곳에 있어 등록은 읽기만 한다
                const ISubsystemLocator*                                        _pLinkedScope; ///< 칸을 묶은 범위(묶지 않았으면 nullptr) — 프로세스당 하나
            };

            /** @class FactoryTable @brief 공장의 등록이고, 단계마다 받기 순서로 돌린다. */
            REFLECT( DevReflect )
            class SW_API FactoryTable
            {
            public:
                REFLECT_BODY( DevReflect );
                explicit FactoryTable( const RegistrationChain<const EngineSubsystemRegistration>& chain )
                    : _chain{ chain }
                {
                }
                FactoryTable( const FactoryTable& )            = delete;
                FactoryTable& operator=( const FactoryTable& ) = delete;

                /**
                 * @brief @p stage 의 공장을 이름 순으로 부릅니다. 공장이 받는 타입(`ScopedEngineSubsystemFactory::get`)의 공장은 그 자리에서 먼저 돈다.
                 * @details 모으지 못하거나 받기가 어긋나면(순환 · 더 늦은 단계 · 등록 없이 같은 단계에 걸린 타입 · 이 호스트에서 만들지 않는 타입) 이유를 남기고 멈춘다 — 폴백이 없다.
                 *          `build._host` 와 겹치지 않는 등록의 공장은 돌지 않는다.
                 */
                void createSubsystems( EngineSubsystemPhase stage, SubsystemCollection& scope, EngineSubsystemFactoryContext& build ) const;
                /** @brief @p typeHash 의 공장 등록입니다(단계와 무관). 없으면 nullptr 입니다. */
                [[nodiscard]] const EngineSubsystemRegistration* findSubsystemRegistration( uint64 typeHash ) const;

            private:
                /**
                 * @brief @p stage 의 공장 등록을 이름 순으로 모읍니다(받지 않는 공장끼리의 순서 — 링크 순서에 기대지 않는다).
                 * @return 같은 타입을 둘이 등록했으면 오류입니다.
                 */
                [[nodiscard]] FUNCTION( TestCallable )
                expected<void> collectStageSubsystems( EngineSubsystemPhase stage, vector<const EngineSubsystemRegistration*>& outListRecord ) const;

            private:
                const RegistrationChain<const EngineSubsystemRegistration>& _chain; ///< 공장 등록(나중에 단 것이 앞)
            };

            SlotTable    _slots;     ///< 칸
            FactoryTable _factories; ///< 공장

            EngineRegistrationList( const RegistrationChain<const EngineSubsystemSlotRegistration>& slotChain, const RegistrationChain<const EngineSubsystemRegistration>& subsystemChain )
                : _slots{ slotChain }
                , _factories{ subsystemChain }
            {
            }
        };

        /** @brief 등록 줄의 공장 자리에 두면 인자 없이 만든다(`EngineRegistrationOps::emplace`). */
        struct EngineDefaultSubsystemFactory
        {
        };
        inline constexpr EngineDefaultSubsystemFactory kDefaultSubsystemFactory{};

        /** @brief 등록 줄이 쓰는 타입별 함수입니다. */
        template <class T>
        struct EngineRegistrationOps
        {
            /** @brief @p pObject 를 @p scope 에 타입 @p T 로 겁니다. */
            static bool registerBorrowed( SubsystemCollection& scope, void* pObject ) { return scope.registerBorrowed( static_cast<T*>( pObject ) ); }
            /** @brief 등록 줄의 공장 자리를 공장으로 바꿉니다 — 기본 공장 표지면 인자 없이 만드는 공장, 그 밖에는 받은 함수(갈무리 없는 람다)다. */
            static constexpr EngineSubsystemFactory makeFactory( EngineDefaultSubsystemFactory ) noexcept { return &EngineRegistrationOps::emplace; }
            static constexpr EngineSubsystemFactory makeFactory( EngineSubsystemFactory pfnFactory ) noexcept { return pfnFactory; }

            /**
             * @brief 공장을 부르는 호스트입니다. 필수 칸을 가진 형식은 어디서나 만들고, 그 밖에는 형식의 `kSubsystemHost` 다. 서브시스템이 아닌 창구는 어디서나 만든다.
             * @details 필수 칸은 어느 호스트에서도 객체가 있다는 약속이다(`EngineScopeUtil::getSubsystem`). 클라이언트 전용이어도 만들어 두고, 초기화만 목록이 `kSubsystemHost` 로 거른다.
             */
            static constexpr SubsystemHostMask computeFactoryHost() noexcept
            {
                if constexpr ( SubsystemSlotOf<T>::kRegistered )
                {
                    if constexpr ( SubsystemSlotOf<T>::kRequirement == Requirement::Required )
                        return SubsystemHostMask::All;
                }
                if constexpr ( std::is_base_of_v<Subsystem, T> )
                    return T::kSubsystemHost;
                else
                    return SubsystemHostMask::All;
            }

        private:
            /** @brief 인자 없이 만들어 범위에 넣습니다(가장 흔한 공장). */
            static void emplace( ScopedEngineSubsystemFactory& scope, EngineSubsystemFactoryContext& /*build*/ )
            {
                (void)scope.emplaceSubsystem<T>();
            }
        };

        /**
         * @brief 등록 줄 형식 @p T 의 할당 용도입니다 — 서브시스템이면 그 형식의 `kSubsystemMemoryTag`, 인터페이스만 거는 줄(서브시스템이 아닌 창구)은 EngineMisc 다. 용도를 적지 않은 서브시스템은 컴파일 오류다.
         * @details 공장 본문이 태그를 적지 않게 등록 줄이 형식에서 읽는다(`createSubsystems` 가 공장마다 건다). 등록 줄은 형식을 완전히 보는 .cpp 에 있다.
         */
        template <class T, class = void>
        struct EngineSubsystemMemoryTag
        {
            static_assert( std::is_base_of_v<Subsystem, T> == false, "A subsystem states its memory tag (SW_SUBSYSTEM_NAME( Name, MemoryTag::... ))" );
            static constexpr MemoryTag kValue = MemoryTag::EngineMisc;
        };
        template <class T>
        struct EngineSubsystemMemoryTag<T, std::void_t<decltype( T::kSubsystemMemoryTag )>>
        {
            static constexpr MemoryTag kValue = T::kSubsystemMemoryTag;
        };

        /**
         * @brief 칸 등록 줄(`SW_ENGINE_SUBSYSTEM_SLOT`)이 두는 것입니다 — 타입 @p T 의 칸을 목록에 답니다. 배포의 개발 창구(`SW_DEV_SUBSYSTEM_SLOT`)는 아래 특수화라 달지 않는다.
         */
        template <class T, bool bAbsent = SubsystemSlotOf<T>::kIsAbsent>
        struct EngineSubsystemSlotLine
        {
            const EngineSubsystemSlotRegistration _registration{ EngineSubsystemSlotRegistration::getChain(), SubsystemSlotOf<T>::kTypeName, Hash::computeTypeKey<T>(),
                                                                 SubsystemSlotOf<T>::getSlot(), &EngineRegistrationOps<T>::registerBorrowed, SubsystemSlotOf<T>::kRequirement,
                                                                 SubsystemSlotOf<T>::kVisibility };
        };
        template <class T>
        struct EngineSubsystemSlotLine<T, true>
        {
        };
    } // namespace engine
} // namespace sw

/** @brief 다른 공장이 범위에 거는 형식의 칸을 정의하고 목록에 답니다(제 공장이 있는 형식은 `SW_ENGINE_SUBSYSTEM` 이 함께 한다). 필수 여부 · 노출은 형식의 칸 선언에서 읽는다. namespace `sw` 안에 둔다. */
#define SW_ENGINE_SUBSYSTEM_SLOT( Type )                                                                                                                                                              \
    SubsystemSlotOf<Type>::Storage                                            Type::s_subsystemSlot{}; /* 정의는 namespace `sw` 안이라야 한다(`::sw::SubsystemSlot ::sw::…` 는 한 이름으로 읽힌다) */ \
    [[maybe_unused]] static const ::sw::engine::EngineSubsystemSlotLine<Type> s_engineSubsystemSlotRegistration_##Type                                                                                \
    {                                                                                                                                                                                                 \
    }

/**
 * @brief 서브시스템을 만드는 법과 그 형식의 칸(`SW_SUBSYSTEM_SLOT`)을 목록에 답니다. namespace `sw` 안에 둔다. @p Function 은 `void( ScopedEngineSubsystemFactory&, EngineSubsystemFactoryContext& )` 이거나 `engine::kDefaultSubsystemFactory` 다.
 *        서는 호스트는 형식에서 읽는다(`kSubsystemHost`) — 공장은 호스트를 보고 거르지 않는다.
 * @code
 *     SW_ENGINE_SUBSYSTEM( SceneRHISubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& build ) { ... } );
 *     SW_ENGINE_SUBSYSTEM( QuitRequestSubsystem, Shared, engine::kDefaultSubsystemFactory );
 * @endcode
 */
#define SW_ENGINE_SUBSYSTEM( Type, stage, Function )                                                                                                                                                  \
    SW_ENGINE_SUBSYSTEM_SLOT( Type );                                                                                                                                                                 \
    static_assert( ::sw::kGameInstanceStateConsistent<Type>,                                                                                                                                          \
                   #Type ": a subsystem with kSimulationState overrides resetGameInstanceState and findGameInstanceStateName, a subsystem without it overrides none of them" );                       \
    static const ::sw::engine::EngineSubsystemRegistration s_engineSubsystemRegistration_##Type                                                                                                       \
    {                                                                                                                                                                                                 \
        ::sw::engine::EngineSubsystemRegistration::getChain(), #Type, ::sw::Hash::computeTypeKey<Type>(), ::sw::engine::EngineSubsystemPhase::stage,                                                  \
            ::sw::engine::EngineRegistrationOps<Type>::makeFactory( Function ), ::sw::engine::EngineSubsystemMemoryTag<Type>::kValue, ::sw::engine::EngineRegistrationOps<Type>::computeFactoryHost() \
    }
