/**
 * @file EngineSubsystemRegistration.h
 * @brief 엔진 서브시스템과 서브시스템 칸을 그 객체를 범위에 넣는 .cpp 에서 등록하는 틀입니다 — 중앙 목록이 없습니다.
 *
 * @details 언리얼 `UEngineSubsystem` 이 모듈 안에서 스스로 등록되고 `GEngine->GetEngineSubsystem<T>()` 로 타입으로 찾히는 것과 같은 모양입니다.
 *          등록 줄 하나가 그 타입의 모든 것을 말합니다.
 *          | 줄 | 하는 일 |
 *          | --- | --- |
 *          | `SW_ENGINE_SUBSYSTEM_WITH_SLOT( Type, 노출, 수명, 단계, ( 먼저 만들 타입… ), 공장 )` | 서브시스템을 만들고 서브시스템 칸에 묶는다(가장 흔한 모양) |
 *          | `SW_ENGINE_SUBSYSTEM( Type, 수명, 단계, ( 먼저 만들 타입… ), 공장 )` | 서브시스템을 만들기만 한다(서브시스템 칸이 없다 — 범위로만 찾는다) |
 *          | `SW_ENGINE_SUBSYSTEM_SLOT( Type, 노출 )` | 다른 서브시스템이 범위에 건 객체(값 묶음 · 안의 객체)를 서브시스템 칸에 묶는다 |
 *          - 필수 여부 · const 는 타입 헤더의 칸 선언(`SW_SUBSYSTEM_SLOT`, `Core/Subsystem/SubsystemSlot.h`)이 말한다 — 부르는 TU 가 컴파일 때 알아야 한다.
 *          - 노출: `GameVisible` 이면 게임 모듈(SWGame)의 범위에도 건다(`engine::linkModuleSubsystems`), `HostOnly` 면 호스트 · 에디터 전용.
 *          - 수명: `Process`(게임을 다시 시작해도 남는다) · `GameInstance`(게임 인스턴스와 함께 상태를 비운다). `GameInstance` 는 두 함수를 재정의하고 키 선언
 *            `kSimulationState`(`SubsystemSimulationState`)를 형식에 두어야 컴파일된다(`SubsystemLifetime`).
 *          - 단계: `Shared`(초기화 · 종료할 것이 없고 수명만 있는 공용 서브시스템 — 엔진 범위의 어느 것보다 먼저 서고 나중에 사라진다) · `Startup`(기동 단계).
 *          - 만드는 순서: 공장이 범위에서 다른 서브시스템을 찾으면(`scope.get<T>()`) 그 타입을 괄호 안에 적는다(언리얼 `Collection.InitializeDependency<T>()`).
 *            같은 단계 안에서 그 순서로 위상 정렬하고, 동점은 이름 순이다(링크 순서에 기대지 않는다). 모르는 타입 · 다른 단계 · 순환은 기동 오류다.
 *            공장이 받는 범위(`EngineSubsystemFactoryScope`)는 괄호에 없는 타입을 찾으면 멈춘다 — 적지 않은 찾기가 이름 순 동점 덕에 우연히 통과하지 않는다.
 *            초기화 · 종료 · 소멸 순서는 이것이 아니라 서브시스템이 선언한 의존(`Subsystem::getSubsystemDependencies`)이 정한다. 두 선언은 뜻이 달라 합치지 않되
 *            어긋나지 않게 맞춘다: 먼저 만든 서브시스템을 받아 만든 서브시스템은 그것에 수명으로도 (간접으로라도) 기대야 한다(먼저 서고 늦게 내린다) —
 *            아니면 기동이 두 이름을 대며 멈춘다(`buildSubsystems`).
 *          서브시스템을 더하려면 헤더에 칸 선언 한 줄, 범위에 넣는 .cpp 에 등록 한 줄이다. 줄이 빠지면 그 칸을 읽는 쪽이 링크 오류이고, 필수 칸이 비면 엔진이
 *          그 이름을 대며 서지 않는다(`engine::linkEngineSubsystems`). 클라이언트 전용 폴더(Renderer)는 Server 타깃이 짓지 않으므로 그 등록도 없다.
 *
 *          이 헤더는 엔진 바닥 층(0)이다 — 위 층의 형식은 앞으로 선언만 한다. 공장이 읽는 호스트 값(`StartupSetup`)도 여기 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationChain.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    struct CommandletState;

    namespace engine
    {
        /** @brief 기동 단계 공장이 읽는 호스트별 값입니다(`Engine::initialize` 가 채운다). */
        struct StartupSetup
        {
            CommandletState& _headlessState;
            bool             _bDedicatedServer{ SW_FALSE };   ///< 전용 서버 역할 — 창 · RHI · 렌더러 · 렌더 스레드 · 씬 디바이스 공장이 만들지 않고, 오디오는 장치를 열지 않는다
            bool             _bHeadlessRequested{ SW_FALSE }; ///< 명령줄이 헤드리스 작업을 청했다(`CommandletRegistration::isAnyRequested`) — 오디오는 장치를 열지 않는다
            /// 시나리오 재생(`-scenario=`)이다. 오디오는 장치를 열지 않고 게임 스레드에서 프레임 시간만큼 렌더한다(언리얼 `-deterministicaudio` 자리).
            /// 장치 스레드가 벽시계로 당기면 음악 시계가 고정 프레임 시간과 어긋나 결정성이 깨지고 배속 실행이 음악 길이에 묶인다. `-vsync` 를 끄는 판정(`IRHIDevice`)과 같은 인자다.
            bool _bScenarioPlayback{ SW_FALSE };
        };

        /**
         * @brief 공장 하나가 받는 값입니다. 서브시스템 범위 공장은 비어 있고, 기동 단계 공장은 `_pStartupSetup` 이 채워져 있다.
         * @details 호스트가 직접 쓰는 서브시스템을 공장이 여기에 적어 돌려주지 않는다 — 호스트는 범위에서 타입으로 찾는다(`SubsystemCollection::find`). 적는 칸과 범위의 칸이 두 벌이었다.
         */
        struct EngineSubsystemBuild
        {
            StartupSetup* _pStartupSetup{ nullptr };
        };
    } // namespace engine
} // namespace sw

namespace sw::engine
{
    /** @brief 서브시스템 칸을 게임 모듈에도 보이는지입니다. */
    enum class EngineSubsystemVisibility : uint8
    {
        GameVisible, ///< 게임 모듈(SWGame)의 범위에도 건다
        HostOnly,    ///< 호스트 · 에디터 전용 — 게임 모듈은 찾지 못한다
    };

    /** @brief 서브시스템을 만드는 범위(단계)입니다. 단계 사이의 순서는 호스트가 정한다(서브시스템 범위가 먼저 선다). */
    enum class EngineSubsystemStage : uint8
    {
        Shared,
        Startup,
    };

    /** @brief 서브시스템 칸 바인딩의 결과 갈래입니다(`EngineRegistrationList::linkSubsystemSlots`). */
    enum class EngineSubsystemLinkKind : uint8
    {
        Linked,          ///< 모든 필수 칸을 찾았다
        MissingRequired, ///< 필수 칸이 비었다(`_pTypeName` 이 그 타입) — 칸은 찾은 만큼 묶였고 호스트는 서지 않고 끊는다
        AlreadyLinked,   ///< 다른 범위가 이미 묶여 있다 — 프로세스당 엔진 하나라 칸을 건드리지 않았다
    };

    /**
     * @struct EngineSubsystemLinkResult
     * @brief 서브시스템 칸 바인딩의 결과입니다. `_kind` 가 `Bound` 가 아니면 호스트는 서지 않는다.
     */
    struct EngineSubsystemLinkResult
    {
        EngineSubsystemLinkKind _kind;      ///< 결과 갈래
        const utf8*             _pTypeName; ///< `MissingRequired` 면 비어 있는 필수 칸의 타입 이름(이름 순으로 첫 것), 그 밖에는 nullptr

        [[nodiscard]] bool isLinked() const { return _kind == EngineSubsystemLinkKind::Linked; }
    };

    class EngineRegistrationList;
    class EngineSubsystemFactoryScope;

    /** @brief 공장입니다. 범위에 서브시스템을 넣고, 호스트가 직접 쓰는 것이면 `build` 의 범위 값에 적고, 안의 객체를 범위에 겁니다. 찾기는 등록이 적은 먼저 만들 타입만 된다. */
    using EngineSubsystemFactory = void ( * )( EngineSubsystemFactoryScope& scope, EngineSubsystemBuild& build );

    /**
     * @struct EngineSubsystemSlotRegistration
     * @brief 서브시스템 칸 하나의 등록입니다(`SW_ENGINE_SUBSYSTEM_SLOT*` 가 정적으로 둔다). 만들 때 목록에 달리기만 한다.
     */
    struct SW_API EngineSubsystemSlotRegistration
    {
        const utf8*    _pTypeName;                                           ///< 오류 문구 · 정렬에 쓰는 타입 이름
        uint64         _typeHash;                                            ///< 범위에서 찾는 타입 해시(`Hash::computeTypeKey`)
        SubsystemSlot* _pSlot;                                               ///< 그 타입의 칸(`T::s_subsystemSlot`)
        bool ( *_pfnRegisterBorrowed )( SubsystemCollection& scope, void* ); ///< 모듈 범위에 그 타입으로 건다(`SubsystemCollection::registerBorrowed<T>`)
        Requirement                            _requirement;                 ///< 헤더의 칸 선언이 정한 필수 여부
        EngineSubsystemVisibility              _visibility;                  ///< 게임 모듈 노출
        const EngineSubsystemSlotRegistration* _pNext;                       ///< 목록의 다음(먼저 단 쪽)

        EngineSubsystemSlotRegistration( EngineRegistrationList& list, const utf8* pTypeName, uint64 typeHash, SubsystemSlot& slot, bool ( *pfnRegisterBorrowed )( SubsystemCollection&, void* ),
                                         Requirement requirement, EngineSubsystemVisibility visibility );
        EngineSubsystemSlotRegistration( const EngineSubsystemSlotRegistration& )            = delete;
        EngineSubsystemSlotRegistration& operator=( const EngineSubsystemSlotRegistration& ) = delete;
    };

    /**
     * @struct EngineSubsystemRegistration
     * @brief 서브시스템 공장 하나의 등록입니다(`SW_ENGINE_SUBSYSTEM` · `SW_ENGINE_SUBSYSTEM_WITH_SLOT` 이 정적으로 둔다).
     */
    struct SW_API EngineSubsystemRegistration
    {
        const utf8*                        _pTypeName;     ///< 오류 문구 · 동점 순서에 쓰는 타입 이름
        uint64                             _typeHash;      ///< 의존이 가리키는 타입 해시
        EngineSubsystemStage               _stage;         ///< 만드는 단계
        span<const uint64>                 _listAfterHash; ///< 먼저 만들 타입의 해시(같은 단계)
        const utf8*                        _pAfterNames;   ///< 먼저 만들 타입들의 글(`( A, B )`, 오류 문구용)
        EngineSubsystemFactory             _pfnFactory;    ///< 만드는 법
        MemoryTag                          _memoryTag;     ///< 공장이 도는 동안 거는 할당 태그(등록 줄 형식의 `kSubsystemMemoryTag` — `EngineSubsystemMemoryTag`)
        const EngineSubsystemRegistration* _pNext;         ///< 목록의 다음(먼저 단 쪽)

        EngineSubsystemRegistration( EngineRegistrationList& list, const utf8* pTypeName, uint64 typeHash, EngineSubsystemStage stage, span<const uint64> listAfterHash,
                                     const utf8* pAfterNames, EngineSubsystemFactory pfnFactory, MemoryTag memoryTag );
        EngineSubsystemRegistration( const EngineSubsystemRegistration& )            = delete;
        EngineSubsystemRegistration& operator=( const EngineSubsystemRegistration& ) = delete;
    };

    /**
     * @class EngineSubsystemFactoryScope
     * @brief 공장 하나가 받는 범위입니다 — 넣기(`emplaceSubsystem` · `addSubsystem` · `bind` · `expose` · `exposeMember`)는 그대로이고, 찾기(`get`)는 등록이 적은 먼저 만들 타입만 된다.
     * @details 예전에는 공장이 범위를 통째로 받아 아무 타입이나 찾았다. 먼저 만들 타입에 적지 않은 것을 찾아도 이름 순 동점 덕에 우연히 먼저 섰으면 통과했고,
     *          등록 하나를 더해 순서가 바뀌는 날 기동이 멈췄다. 이제 적지 않은 타입을 찾으면 그 공장이 도는 모든 기동에서 바로 멈춘다(순서와 무관) — 선언과 쓰임이 갈라질 수 없다.
     *          언리얼 `FSubsystemCollectionBase::InitializeDependency<T>()` 가 찾기와 순서 선언을 한 호출로 묶는 것과 같은 자리다(기억).
     *          만든 객체가 기동 뒤에 범위를 쓰려고 들고 가는 경우(모듈 단계 · 렌더러 창구)는 `getScope` 로 그 범위를 넘긴다 — 공장 안의 찾기에는 쓰지 않는다.
     */
    class SW_API EngineSubsystemFactoryScope
    {
    public:
        EngineSubsystemFactoryScope( SubsystemCollection& scope, const EngineSubsystemRegistration& record );
        EngineSubsystemFactoryScope( const EngineSubsystemFactoryScope& )            = delete;
        EngineSubsystemFactoryScope& operator=( const EngineSubsystemFactoryScope& ) = delete;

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
        /** @brief `SubsystemCollection::expose` 와 같습니다. */
        template <class TInterface, class TObject>
        [[nodiscard]] bool expose( TObject& object )
        {
            return _scope.expose<TInterface>( object );
        }
        /** @brief `SubsystemCollection::exposeMember` 와 같습니다. */
        template <class TInterface, class TOwner>
        [[nodiscard]] bool exposeMember( TOwner& owner, TInterface& member )
        {
            return _scope.exposeMember<TInterface>( owner, member );
        }
        /**
         * @brief 먼저 만든 서브시스템 @p T 입니다. @p T 가 이 등록의 먼저 만들 타입(`SW_ENGINE_SUBSYSTEM` 의 괄호)에 없으면 이름을 대며 멈춘다 — 폴백이 없다.
         */
        template <class T>
        T& get() const
        {
            requireDeclared( Hash::computeTypeKey<T>(), SW_FUNCTION_SIGNATURE );
            return _scope.get<T>();
        }
        /** @brief 만든 객체가 기동 뒤에 쓰려고 들고 가는 범위입니다. 공장 안의 찾기에는 `get` 을 쓴다. */
        SubsystemCollection& getScope() { return _scope; }
        /** @brief 타입 해시 @p typeHash 가 이 등록의 먼저 만들 타입에 있으면 true 입니다(`get` 이 묻는다). */
        [[nodiscard]] bool isDeclared( uint64 typeHash ) const;

    private:
        /** @brief `isDeclared` 가 거짓이면 `reportFatalError` 이다(@p pLookup 은 찾은 자리의 함수 이름 — 타입이 들어 있다). */
        void requireDeclared( uint64 typeHash, const utf8* pLookup ) const;

    private:
        SubsystemCollection&               _scope;  ///< 넣는 범위
        const EngineSubsystemRegistration& _record; ///< 지금 도는 공장의 등록(먼저 만들 타입)
    };

    /**
     * @class EngineRegistrationList
     * @brief 등록 목록입니다. 엔진은 이미지 하나의 전역 목록(`getGlobal`)만 쓰고, 테스트는 자기 목록에 자기 등록을 달아 같은 규칙을 시험한다.
     * @details 엔진 이미지 안에서만 등록한다(개발은 DLL 이라 오브젝트가 모두 들어가고, 배포 정적 링크는 Engine 을 통째로 링크한다 — `sw_link_whole_archive`).
     */
    class SW_API EngineRegistrationList
    {
    public:
        /** @brief 상수 초기화입니다(`getGlobal` 의 함수 정적이 정적 등록자보다 늦게 서도 빈 사슬로 서 있다). */
        constexpr EngineRegistrationList()
            : _slotChain{}
            , _subsystemChain{}
            , _pLinkedScope{ nullptr }
        {
        }
        EngineRegistrationList( const EngineRegistrationList& )            = delete;
        EngineRegistrationList& operator=( const EngineRegistrationList& ) = delete;

        /** @brief 엔진 이미지의 목록입니다(등록 매크로가 단다). 처음 부를 때 만든다 — 정적 등록자의 초기화 순서에 기대지 않는다. */
        static EngineRegistrationList& getGlobal();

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
        /** @brief 지금 칸에서 비어 있는 필수 칸의 타입 이름(이름 순으로 첫 것)입니다. 모두 있으면 nullptr 입니다. */
        [[nodiscard]] const utf8* findMissingRequiredSubsystem() const;
        /** @brief @p typeHash 가 `HostOnly` 로 등록한 서브시스템 칸이면 true 입니다(등록이 없는 타입은 false). */
        [[nodiscard]] bool isHostOnlySubsystem( uint64 typeHash ) const;
        /**
         * @brief 지금 칸의 객체를 @p outScope 에 그 타입으로 빌려 겁니다. 빈 칸은 걸지 않는다.
         * @param bGameModuleOnly true 면 `GameVisible` 칸만 건다.
         * @param bSkipAlreadyBound true 면 @p outScope 에 이미 걸린 타입은 건너뛴다. false 면 겹침은 결함이라 멈춘다.
         */
        void linkModuleSubsystems( SubsystemCollection& outScope, bool bGameModuleOnly, bool bSkipAlreadyBound ) const;

        /**
         * @brief @p stage 의 공장을 만드는 순서로 늘어놓습니다(선언한 먼저 만들 타입으로 위상 정렬, 동점은 이름 순).
         * @return 같은 타입 둘 · 모르는 타입 · 다른 단계의 타입 · 순환이면 무엇인지입니다.
         */
        [[nodiscard]] expected<void> orderSubsystems( EngineSubsystemStage stage, vector<const EngineSubsystemRegistration*>& outListOrder ) const;
        /**
         * @brief @p stage 의 공장을 만드는 순서로 부릅니다. 순서를 정하지 못하거나 수명 의존이 만드는 순서와 어긋나면(`findLifetimeMismatch`) 이유를 남기고 멈춘다 — 폴백이 없다.
         */
        void buildSubsystems( EngineSubsystemStage stage, SubsystemCollection& scope, EngineSubsystemBuild& build ) const;

        /**
         * @brief 만드는 순서와 수명 의존이 어긋난 곳을 찾습니다. @p listBuilt 는 공장마다 그 공장이 @p collection 에 더한 서브시스템 번호입니다(`orderSubsystems` 의 순서).
         * @details 공장 A 가 먼저 만들 타입 B 를 받았으면, A 가 만든 서브시스템은 B 가 만든 서브시스템에 선언한 의존(`getSubsystemDependencies` · 상대의 `getSubsystemDependents`)으로
         *          닿아야 한다 — 받은 것이 먼저 서고 늦게 내려야 들고 있는 참조가 산다. 서브시스템이 아닌 것을 건 공장(인터페이스만 거는 줄)은 볼 것이 없다.
         *          B 의 공장이 목록에만 더한 짝(`SubsystemCollection::add`)은 타입으로 찾을 수 없어 A 가 쥘 수 없으므로 대조하지 않는다.
         * @return 어긋난 곳이 있으면 그 두 이름(대상)입니다.
         */
        [[nodiscard]] static expected<void> findLifetimeMismatch( const vector<const EngineSubsystemRegistration*>& listOrder, const vector<vector<uint32>>& listBuilt, const SubsystemCollection& collection );

    private:
        friend struct EngineSubsystemSlotRegistration;
        friend struct EngineSubsystemRegistration;

        RegistrationChain<const EngineSubsystemSlotRegistration> _slotChain;      ///< 서브시스템 칸 등록(나중에 단 것이 앞). 칸은 등록이 가리키는 곳에 있어 등록은 읽기만 한다
        RegistrationChain<const EngineSubsystemRegistration>     _subsystemChain; ///< 공장 등록(나중에 단 것이 앞)
        const ISubsystemLocator*                                 _pLinkedScope;   ///< 칸을 묶은 범위(묶지 않았으면 nullptr) — 프로세스당 하나
    };

    /** @brief 등록 줄이 쓰는 타입별 함수입니다. */
    template <class T>
    struct EngineRegistrationOps
    {
        /** @brief @p pObject 를 @p scope 에 타입 @p T 로 겁니다. */
        static bool registerBorrowed( SubsystemCollection& scope, void* pObject ) { return scope.registerBorrowed( static_cast<T*>( pObject ) ); }
        /** @brief 인자 없이 만들어 범위에 넣습니다(가장 흔한 공장). */
        static void emplace( EngineSubsystemFactoryScope& scope, EngineSubsystemBuild& build )
        {
            (void)build;
            (void)scope.emplaceSubsystem<T>();
        }
    };

    /**
     * @brief 등록 줄 형식 @p T 의 할당 용도입니다 — 서브시스템이면 그 형식의 `kSubsystemMemoryTag`, 인터페이스만 거는 줄(서브시스템이 아닌 창구)은 `Subsystem` 기본값과 같은 EngineMisc 다.
     * @details 공장 본문이 태그를 적지 않게 등록 줄이 형식에서 읽는다(`buildSubsystems` 가 공장마다 건다). 등록 줄은 형식을 완전히 보는 .cpp 에 있다.
     */
    template <class T, class = void>
    struct EngineSubsystemMemoryTag
    {
        static constexpr MemoryTag kValue = MemoryTag::EngineMisc;
    };
    template <class T>
    struct EngineSubsystemMemoryTag<T, std::void_t<decltype( T::kSubsystemMemoryTag )>>
    {
        static constexpr MemoryTag kValue = T::kSubsystemMemoryTag;
    };

    /** @brief 먼저 만들 타입들의 해시입니다. 타입 이름이라 철자가 틀리면 컴파일 오류다(선언만 있으면 된다). */
    template <class... TAfter>
    struct EngineSubsystemAfter
    {
        /// @brief 해시 배열입니다. 끝의 0 은 빈 묶음도 배열이게 하는 자리다. 등록은 주소만 들고 값은 기동(정적 초기화가 끝난 뒤)에 읽는다 — 초기화 순서에 기대지 않는다.
        static inline const uint64 kArrHash[sizeof...( TAfter ) + 1] = { Hash::computeTypeKey<TAfter>()..., 0 };
        static span<const uint64>  getHashes() { return span<const uint64>{ kArrHash, sizeof...( TAfter ) }; }
    };
} // namespace sw::engine

// 인자가 타입 이름이라 괄호를 씌울 수 없다(`(Type)::s_subsystemSlot` 은 올바른 문법이 아니다).
// NOLINTBEGIN(bugprone-macro-parentheses)
#define SW_ENGINE_REGISTRATION_UNPAREN( ... ) __VA_ARGS__

/** @brief 서브시스템 칸을 정의하고 목록에 답니다. namespace `sw` 안에 둔다. */
#define SW_ENGINE_SUBSYSTEM_SLOT( Type, visibility )                                                                                                                                                     \
    SubsystemSlot                                              Type::s_subsystemSlot{ nullptr, nullptr }; /* 정의는 namespace `sw` 안이라야 한다(`::sw::SubsystemSlot ::sw::…` 는 한 이름으로 읽힌다) */ \
    static const ::sw::engine::EngineSubsystemSlotRegistration s_engineSubsystemSlotRegistration_##Type                                                                                                  \
    {                                                                                                                                                                                                    \
        ::sw::engine::EngineRegistrationList::getGlobal(), SubsystemSlotOf<Type>::kTypeName, ::sw::Hash::computeTypeKey<Type>(), SubsystemSlotOf<Type>::getSlot(),                                       \
            &::sw::engine::EngineRegistrationOps<Type>::registerBorrowed, SubsystemSlotOf<Type>::kRequirement, ::sw::engine::EngineSubsystemVisibility::visibility                                       \
    }

/**
 * @brief 서브시스템을 만드는 법을 목록에 답니다. @p after 는 괄호로 싼 타입 목록(`()` · `( TaskSubsystem )`)이고, @p Function 은 `void( EngineSubsystemFactoryScope&, EngineSubsystemBuild& )` 다.
 * @code
 *     SW_ENGINE_SUBSYSTEM( SceneRHISubsystem, Process, Startup, ( RHISubsystem ), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build ) { ... } );
 * @endcode
 */
#define SW_ENGINE_SUBSYSTEM( Type, lifetime, stage, after, Function )                                                                                                               \
    static_assert( ::sw::kSubsystemLifetimeMatches<Type, ::sw::SubsystemLifetime::lifetime>,                                                                                        \
                   #Type ": a GameInstance subsystem overrides resetGameInstanceState and findGameInstanceState and declares kSimulationState, a Process subsystem none of them" ); \
    static const ::sw::engine::EngineSubsystemRegistration s_engineSubsystemRegistration_##Type                                                                                     \
    {                                                                                                                                                                               \
        ::sw::engine::EngineRegistrationList::getGlobal(), #Type, ::sw::Hash::computeTypeKey<Type>(), ::sw::engine::EngineSubsystemStage::stage,                                    \
            ::sw::engine::EngineSubsystemAfter<SW_ENGINE_REGISTRATION_UNPAREN after>::getHashes(), #after, Function,                                                                \
            ::sw::engine::EngineSubsystemMemoryTag<Type>::kValue                                                                                                                    \
    }

/** @brief 서브시스템을 만들고 그 타입의 서브시스템 칸에 묶습니다(위 둘을 한 줄로). @p Function 이 넣은 것(또는 건 객체)이 @p Type 으로 찾혀야 한다. */
#define SW_ENGINE_SUBSYSTEM_WITH_SLOT( Type, visibility, lifetime, stage, after, Function ) \
    SW_ENGINE_SUBSYSTEM_SLOT( Type, visibility );                                           \
    SW_ENGINE_SUBSYSTEM( Type, lifetime, stage, after, Function )

/** @brief 인자 없이 만드는 공장입니다(`SW_ENGINE_SUBSYSTEM` 의 @p Function 자리). */
#define SW_ENGINE_DEFAULT_FACTORY( Type ) &::sw::engine::EngineRegistrationOps<Type>::emplace
// NOLINTEND(bugprone-macro-parentheses)
