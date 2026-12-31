/**
 * @file Core/Subsystem/SubsystemCollection.h
 * @brief 서브시스템(`Subsystem`)을 소유하고 의존 순서로 세우고 내리는 범위(scope)와 그 읽기 전용 조회 창구입니다. 타입으로 찾고, 이 범위에 없으면 상위 범위를 봅니다.
 * @details 언리얼 `FSubsystemCollection`(엔진 · 에디터 · 게임 인스턴스가 하나씩 들고 `GetSubsystem<T>()` 로 찾는 묶음)과 같은 자리입니다. 컬렉션 하나는
 *          - 소유하는 서브시스템(`addSubsystem`)을 선언된 의존으로 위상 정렬한 순서로 초기화 · 역순 종료 · 역순 소멸하고,
 *          - 소유하지 않는 객체(`registerBorrowed`, 게임 카탈로그 · 테스트의 스택 객체. 건 쪽이 컬렉션보다 오래 살아야 한다)를 걸어
 *          둘 다 타입 해시로 찾게 합니다. 조회(`findSubsystemFrom`)는 그 범위에서 찾고 없으면 상위 범위로 올라갑니다.
 *          순서는 서브시스템이 선언한 의존 하나로 정하고, 추가한 순서는 뜻이 없습니다(준비된 것이 여럿이면 이름이 앞인 것이 먼저라 결정적입니다).
 *          정렬은 같은 이름 · 모르는 의존 · 순환 · 호스트 어긋남(어느 호스트에서 도는 것이 그 호스트에서 돌지 않는 것에 의존)을 오류로 거절합니다.
 *          이 목록은 로그를 남기지 않습니다. 오류는 `getError` 의 글이고 알리는 것은 부른 쪽이다. 그래서 로거도 이 목록의 첫 서브시스템이 될 수 있다
 *          (의존이 없는 루트부터 초기화하므로 그 뒤 서브시스템의 로그는 정상이다). 정렬 자체의 오류(선언 오타 · 순환)는 로거가 서기 전이라
 *          부른 쪽이 표준 오류로 내야 한다. 그 오류는 개발 때 실제 목록의 기동에서 드러나는 프로그래머 오류라 이것으로 좁힐 뿐 없애지는 않는다.
 *          컬렉션은 그것을 든 객체(게임 인스턴스 · 에디터 범위)와 수명이 같아, 모듈 라이브러리가 내려갈 때 그 객체와 함께 사라진다.
 *          "건 칸을 풀지 않고 내려간 이미지" 를 훑어 회수할 일이 없다.
 *          매단 자식 범위(`mountChildScope`): 컬렉션이 이름 붙은 자식 컬렉션을 소유하고, 자식이 공개한(`publish`) 칸은 이 컬렉션의 조회에도 보인다.
 *          모듈 라이브러리 하나가 자기 서브시스템을 프로세스 · 엔진 범위에 더했다가 내려갈 때 통째로 걷는 자리다(`ModuleSubsystemAutoRegister`).
 *          언리얼이 모듈을 올릴 때 그 모듈의 `UEngineSubsystem` 을 컬렉션에 더하고 내릴 때 빼는 것과 같다. 자식의 부모는 이 컬렉션이라 자식 서브시스템은 위로 찾는다.
 *          구현은 제 상태와 규칙을 가진 내부 클래스 셋이 나눠 맡는다: 조회 칸(`LookupTable`) · 의존에서 계산한 순서(`SortedOrder`) · 초기화해 도는 것과 그 종료(`RunList`).
 * @note 같은 범위에 같은 타입을 두 번 걸 수 없다(`registerBorrowed` · `exposeMember` 가 false). 조회는 선형 검색이라 핫 패스에서는 한 번 얻은 포인터를 들거나 엔진 칸(`SubsystemSlot`)을 쓴다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Hash/Hash.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"

#include <type_traits>

namespace sw
{
    // 칸의 타입 해시는 `Hash::computeTypeKey<T>()` 다. `T` 와 `const T` 는 해시가 달라 칸의 const 가 곧 그 해시다(`registerBorrowed`). 찾는 규칙은 `findInLocator` 한 곳에 있다.

    /** @brief @p T 가 개발 창구(`build::PresentInDev` 칸)이고 배포 구성이면 true 입니다. 조회는 찾지 않고 컴파일 때 nullptr 입니다. */
    template <typename T, typename = void>
    inline constexpr bool kIsAbsentSubsystem = false;
    // 칸 선언이 남긴 숨은 friend 를 ADL 로 읽는다 — `SubsystemSlot.h` 를 여기서 포함하지 않는다(칸을 선언한 타입의 헤더가 이미 포함한다).
    template <typename T>
    inline constexpr bool kIsAbsentSubsystem<T, std::void_t<decltype( getSubsystemSlotTraits( static_cast<std::remove_const_t<T>*>( nullptr ) ) )>> =
        decltype( getSubsystemSlotTraits( static_cast<std::remove_const_t<T>*>( nullptr ) ) )::kIsAbsent;

    /**
     * @brief @p T 가 `static constexpr bool kPublishedByMany = true;` 를 둔 인터페이스인지입니다. 한 범위의 서브시스템 여럿이 같은 @p T 로 공개해도 되고, 쓰는 쪽은 하나를 찾지 않고
     *        `SubsystemCollection::visitMounted` 로 모두 부른다. 두지 않은 인터페이스는 구현이 하나라 겹친 공개를 거절한다.
     */
    template <typename T, typename = void>
    inline constexpr bool kIsPublishedByMany = false;
    template <typename T>
    inline constexpr bool kIsPublishedByMany<T, std::enable_if_t<T::kPublishedByMany>> = true;

    /**
     * @class ISubsystemLocator
     * @brief 범위 하나의 읽기 전용 조회 창구입니다. 타입 해시로 이 범위만 찾고, 상위 범위를 알려 줍니다.
     */
    class ISubsystemLocator
    {
    public:
        virtual ~ISubsystemLocator() = default;

        /** @brief 이 범위에 @p typeHash 로 걸린 객체입니다. 없으면 nullptr 이고, 상위 범위는 보지 않습니다. */
        virtual void* findInScope( uint64 typeHash ) const = 0;
        /** @brief 상위 범위입니다. 없으면 nullptr 입니다. */
        virtual const ISubsystemLocator* getParentScope() const = 0;
        /**
         * @brief 이 범위의 칸 중 호스트 모듈(에디터)에 보인다고 선언한 것(`SubsystemVisibility::HostOnly` 이상)에서만 @p typeHash 를 찾습니다. 상위는 보지 않습니다.
         * @details 호스트 모듈 창구(`ModuleRegistrationHostSubsystem::getHostModuleLocator`)가 엔진 범위부터 상위로 올라가며 묻는다. 칸을 갖지 않는 창구는 없다(nullptr).
         *          매단 자식 범위(모듈 서브시스템, `SW_MODULE_SUBSYSTEM`)의 선언한 칸도 본다. 서브시스템이 어느 모듈 이미지에 섰든 선언 하나로 에디터에 보인다(`AutomationSessionSubsystem`).
         */
        virtual void* findHostModuleVisibleInScope( uint64 /*typeHash*/ ) const
        {
            return nullptr;
        }
        /**
         * @brief 이 범위 자신의 칸 @p typeHash 를 가진, 이 범위의 컬렉션이 소유한 서브시스템입니다. 빌려 건 칸 · 없는 칸 · 매단 자식의 칸이면 nullptr 입니다.
         * @details 엔진 서브시스템 칸(`SubsystemSlot::_pOwner`)이 바인딩 때 한 번 묻는다. 칸 길 조회도 범위 조회와 같은 초기화 의존 검사를 지나게 한다.
         */
        virtual const Subsystem* findOwnerInScope( uint64 /*typeHash*/ ) const
        {
            return nullptr;
        }
        /** @brief 이 범위(와 매단 자식)가 소유한 서브시스템 가운데 지금 초기화돼 있는 것을 초기화 순서로 @p outListSubsystem 뒤에 덧붙입니다. 상위는 보지 않습니다. 소유하지 않는 창구는 없다. */
        virtual void collectInitializedSubsystems( vector<Subsystem*>& /*outListSubsystem*/ ) const {}
        /** @brief `collectInitializedSubsystems` 순서에서 이름이 @p name 인 첫 서브시스템입니다. 목록을 만들지 않는다. 없으면 nullptr 입니다. */
        virtual Subsystem* findInitializedByName( string_view /*name*/ ) const
        {
            return nullptr;
        }

        /**
         * @brief 범위 하나에서 @p T 를 찾습니다(상위는 보지 않는다). `const T` 로 찾으면 const 칸과 일반 칸을 모두 보고, `T` 로 찾으면 일반 칸만 봅니다.
         * @details const 로 건 객체(공유 캐시의 카탈로그)는 `T*` 로 내주지 못한다. 형식이 쓰기를 막으므로 찾는 쪽이 const 를 적어야 찾는다.
         */
        template <typename T>
        static T* findInLocator( const ISubsystemLocator& scope )
        {
            void* pFound = scope.findInScope( Hash::computeTypeKey<T>() );
            if constexpr ( std::is_const_v<T> )
            {
                if ( pFound == nullptr )
                    pFound = scope.findInScope( Hash::computeTypeKey<std::remove_const_t<T>>() );
            }
            return static_cast<T*>( pFound );
        }

        /** @brief @p pScope 부터 상위로 올라가며 @p T 를 찾습니다. 어느 범위에도 없으면 nullptr 입니다. */
        template <typename T>
        static T* findSubsystemFrom( const ISubsystemLocator* pScope )
        {
            if constexpr ( kIsAbsentSubsystem<T> == false )
            {
                for ( ; pScope != nullptr; pScope = pScope->getParentScope() )
                {
                    T* const pFound = findInLocator<T>( *pScope );
                    if ( pFound != nullptr )
                        return pFound;
                }
            }
            return nullptr;
        }

        /**
         * @brief 지금 범위 @p pCurrent(와 그 상위)에서 먼저 찾고, 없으면 호스트 창구 @p pHost(와 그 상위)에서 @p T 를 찾습니다. 없으면 nullptr 이고 받는 쪽이 확인합니다.
         * @details `GameInstanceSubsystem` · `editor::EditorSubsystem` 의 `findSubsystem<T>()` · `getSubsystem<T>()` 가 쓴다. 상태(지금 범위 · 호스트 창구)는 그 창구를 가진 모듈의 .cpp 가 든다 — 헤더의 정적 칸은
         *          모듈 이미지마다 따로 생긴다. 핫 패스는 엔진 칸(`SubsystemSlot`)을 쓴다.
         */
        template <typename T>
        static T* findSubsystemFrom( const ISubsystemLocator* pCurrent, const ISubsystemLocator* pHost )
        {
            T* const pFound = findSubsystemFrom<T>( pCurrent );
            return pFound != nullptr ? pFound : findSubsystemFrom<T>( pHost );
        }

        /** @brief 범위 @p pScope 부터 찾은, 반드시 있어야 하는 @p T 입니다. 없거나 범위가 nullptr(묶기 전 · 푼 뒤)이면 그 실행의 잘못이라 모든 구성에서 형식 이름을 대고 멈춥니다. */
        template <typename T>
        static T& getSubsystemFrom( const ISubsystemLocator* pScope )
        {
            return ::sw::internal::LowLevelReportUtil::requireNonNull( findSubsystemFrom<T>( pScope ), SW_FUNCTION_SIGNATURE );
        }
    };

    /**
     * @class SubsystemCollection
     * @brief 서브시스템 묶음이자 조회 범위입니다. 추가(`addSubsystem`) → 정렬 → `initializeAll( host )` → `shutdownAll()` → `destroyAll()`(소멸자도 같다).
     * @details 자리(인덱스)는 추가한 순서이고, 순서 목록은 그 자리를 담습니다. 서브시스템은 넘긴 타입으로 소멸합니다(정렬 할당 타입도 받는다).
     *          소멸하면 매단 자식을 먼저 지우고, 소유한 서브시스템을 역순으로 내리고 지웁니다. 빌려 건 객체는 건드리지 않습니다.
     */
    class SW_API SubsystemCollection final : public ISubsystemLocator
    {
    public:
        explicit SubsystemCollection( const ISubsystemLocator* pParent = nullptr );
        /** @brief 소유한 서브시스템을 `destroyAll` 과 같이 종료 · 역순 소멸합니다. 빌려 건 객체는 건드리지 않습니다. */
        ~SubsystemCollection() override;

        SubsystemCollection( const SubsystemCollection& )            = delete;
        SubsystemCollection& operator=( const SubsystemCollection& ) = delete;

        /** @brief @p args 로 서브시스템을 만들어 더합니다. 만드는 동안 그 형식의 용도 태그(`kSubsystemMemoryTag`)를 겁니다(부르는 쪽이 태그를 적지 않는다). */
        template <class TSubsystem, class... TArgs>
        TSubsystem& emplaceSubsystem( TArgs&&... args )
        {
            const ScopedMemoryTag memoryScope{ TSubsystem::kSubsystemMemoryTag };
            return addSubsystem( sw::make_unique<TSubsystem>( std::forward<TArgs>( args )... ) );
        }

        /**
         * @brief 서브시스템을 넘겨받아 더하고 타입 @p TSubsystem 으로 찾게 합니다. 넘긴 객체를 돌려줍니다(소유는 컬렉션).
         * @details 같은 타입이 이미 걸려 있으면 부른 쪽의 잘못이라 모든 구성에서 멈춘다(`internal::LowLevelReportUtil::reportContractViolation`). 단언만 두면 배포 구성에서
         *          둘째가 목록에서는 초기화 · 종료되면서 조회에는 없어 조용히 갈라진다.
         */
        template <class TSubsystem>
        TSubsystem& addSubsystem( unique_ptr<TSubsystem> subsystem )
        {
            TSubsystem& added = add( std::move( subsystem ) );
            if ( _lookup.add( Hash::computeTypeKey<TSubsystem>(), &added, &added, kSubsystemVisibilityOf<TSubsystem> ) == false )
                ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE, ::sw::internal::LowLevelReportUtil::ContractViolation::DuplicateEntry );
            return added;
        }

        /**
         * @brief 서브시스템을 넘겨받아 목록에만 더합니다(타입으로 찾게 하지 않는다). 정렬은 다음 `initializeAll` 이 다시 합니다. 넘긴 객체를 돌려줍니다(소유는 목록).
         * @details 한 타입에 인스턴스가 여럿인 노드(서버 키트의 노드)나 순서만 보는 테스트가 쓴다. 찾게 할 것은 `addSubsystem` 으로 더한다.
         */
        template <class TSubsystem>
        TSubsystem& add( unique_ptr<TSubsystem> subsystem )
        {
            static_assert( std::is_base_of_v<Subsystem, TSubsystem>, "SubsystemCollection::add takes a Subsystem" );
            static_assert( kSubsystemSimulationStateMissing<TSubsystem> == false,
                           "A game instance subsystem declares static constexpr SubsystemSimulationState kSimulationState (carried, derived or presentation)" );
            TSubsystem& added = *subsystem;
            // 형식 없는 길(`Subsystem*` → `void*` → 반사 호출 · 칸 캐스트)은 기반이 객체 맨 앞에 있어야 맞다. 다중 상속으로 밀리면 여기서 멈춘다(RTTI 가 없어 다른 길로 못 고친다).
            if ( static_cast<const void*>( static_cast<Subsystem*>( &added ) ) != static_cast<const void*>( &added ) )
                ::sw::internal::LowLevelReportUtil::reportFatal( "SubsystemCollection::add: the Subsystem base is not at the start of the object (multiple inheritance) - keep one base chain" );
            linkTypeDeclarations( added );
            _listOwned.push_back( OwnedSubsystem{ subsystem.release(), &destroyAs<TSubsystem> } );
            _order.invalidate();
            return added;
        }

        /**
         * @brief 이름 · 의존 · 몸통 함수로 서는 단계를 목록에 더합니다. 몸통이 함수 하나를 부르는 일뿐이면 `Subsystem` 파생 형식을 만들지 않고 이것을 쓴다.
         * @details 다른 서브시스템과 같은 의존 순서로 시작하고 역순으로 정지한다. 형식이 없어 형식으로 찾지 못하고, 다른 선언은 이름으로 기댄다. 언리얼은 이런 단계도 `USubsystem` 파생으로 둔다.
         * @param pName 프로그램 내내 사는 글 @param memoryTag 시작이 할당하는 용도 @param listDependency 먼저 서야 하는 이름. 프로세스 수명 배열
         * @param onStart false 를 돌려주면 기동이 멈춘다. 비워 둘 수 있다 @param onStop 모든 멈춤(`stopSubsystem`) 뒤에 불린다. 비워 둘 수 있다
         * @param listDependent 이것 뒤에 서야 하는 이름(역방향 의존, `Subsystem::getSubsystemDependents`). 프로세스 수명 배열
         */
        Subsystem& addStep( const utf8* pName, MemoryTag memoryTag, span<const utf8* const> listDependency, Delegate<bool()> onStart, Delegate<void()> onStop,
                            span<const utf8* const> listDependent = {} );

        /**
         * @brief 이미 걸린 객체 @p object 를 인터페이스 @p TInterface 로도 찾게 합니다(예: `EditorPanelCollectionSubsystem` 를 `IEditorPanelSubsystem` 로).
         * @return 그 인터페이스가 이미 걸려 있으면 false 입니다.
         */
        template <class TInterface, class TObject>
        [[nodiscard]] bool expose( TObject& object )
        {
            static_assert( std::is_base_of_v<TInterface, TObject>, "SubsystemCollection::expose needs a base interface" );
            // 소유한 서브시스템을 드러낸 칸은 그 서브시스템과 함께 지워져야 한다(destroyAll).
            return _lookup.add( Hash::computeTypeKey<TInterface>(), static_cast<TInterface*>( &object ), _lookup.findOwner( Hash::computeTypeKey<TObject>() ) );
        }

        /**
         * @brief 이 컬렉션이 소유한 서브시스템 @p owner 의 멤버 @p member 를 타입 @p TInterface 로 찾게 합니다. 멤버 어댑터 · 서브시스템이 든 값 묶음(설정 · 타입 표)의 자리다.
         * @details 칸의 주인은 @p owner 다. 초기화 중 조회(범위 · 서브시스템 칸)가 의존 검사를 지나고(`recordInitializeLookup`), 칸은 그 서브시스템과 함께 지워진다(`destroyAll`).
         *          `registerBorrowed` 로 걸면 주인이 비어(빌린 칸) 선언을 빠뜨린 조회가 검사를 빠져나간다. 서브시스템의 멤버는 이것으로 건다. @p member 는 @p owner 와 수명이 같아야 한다.
         *          @p TInterface 가 const 면 `registerBorrowed` 와 같이 `const T` 로 찾는 쪽만 찾는다. @p owner 가 이 컬렉션이 소유한 서브시스템이 아니면 부른 쪽의 잘못이라 멈춘다.
         *          호스트 모듈(에디터)에 보이는지는 @p TInterface 가 선언한다(`kSubsystemVisibilityOf`).
         * @return 같은 타입이 const 든 아니든 이미 걸려 있으면 false 입니다.
         */
        template <class TInterface, class TOwner>
        [[nodiscard]] bool exposeMember( TOwner& owner, TInterface& member )
        {
            using TPlain = std::remove_const_t<TInterface>;
            static_assert( std::is_base_of_v<Subsystem, std::remove_const_t<TOwner>>, "SubsystemCollection::exposeMember needs the owning subsystem" );
            Subsystem* const pOwner = _lookup.findOwner( Hash::computeTypeKey<std::remove_const_t<TOwner>>() );
            // 단언만 두면 배포 구성에서 주인 없는 칸(빌린 칸)으로 걸려 주인이 지워진 뒤 매달린다. 모든 구성에서 멈춘다.
            if ( pOwner != static_cast<const Subsystem*>( &owner ) )
            {
                ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
                return false; // 단언 가로채기를 건 테스트만 여기 닿는다
            }
            if ( _lookup.contains<TPlain>() )
                return false;
            return _lookup.add( Hash::computeTypeKey<TInterface>(), const_cast<TPlain*>( &member ), pOwner, kSubsystemVisibilityOf<TPlain> );
        }

        /**
         * @brief 이미 걸린 객체 @p object 를 타입 @p TInterface 로 공개합니다. 이 컬렉션을 매단 부모의 조회(`findInScope`)에도 보입니다.
         * @details 낮은 층이 높은 층의 구현을 받는 자리(공개 슬롯)다. 함수 칸 · 정적 포인터를 두고 높은 층이 채우게 하는 대신, 높은 층의 서브시스템이 자기 모듈 범위에서
         *          인터페이스를 공개하고 낮은 층은 그 인터페이스 타입으로 찾는다(언리얼 `IModularFeatures` 의 구현 등록과 같은 자리). @p TInterface 가 이미 같은 객체로
         *          걸려 있으면(소유한 서브시스템의 제 타입) 공개 표시만 더한다.
         * @return 같은 타입이 다른 객체로 이미 걸려 있으면 false 입니다(여럿이 공개하는 인터페이스 `kIsPublishedByMany` 는 거절하지 않는다).
         */
        template <class TInterface, class TObject>
        [[nodiscard]] bool publish( TObject& object )
        {
            static_assert( std::is_base_of_v<TInterface, TObject>, "SubsystemCollection::publish needs a base interface" );
            return _lookup.publish( Hash::computeTypeKey<TInterface>(), static_cast<TInterface*>( &object ), _lookup.findOwner( Hash::computeTypeKey<TObject>() ), kIsPublishedByMany<TInterface> );
        }

        /**
         * @brief 이미 걸린 객체 @p owner 가 멤버로 든 @p part 를 타입 @p TInterface 로 공개합니다. 인터페이스를 상속하지 않고 멤버 객체로 든 서브시스템이 쓴다.
         * @details 칸의 소유 여부는 @p owner 의 칸을 따른다. 멤버는 주인과 수명이 같아, 소유한 서브시스템의 멤버 칸은 `destroyAll` 에서 함께 지워진다.
         * @return 같은 타입이 다른 객체로 이미 걸려 있으면 false 입니다.
         */
        template <class TInterface, class TOwner, class TPart>
        [[nodiscard]] bool publishPart( TOwner& /*owner*/, TPart& part )
        {
            static_assert( std::is_base_of_v<TInterface, TPart>, "SubsystemCollection::publishPart needs a base interface of the part" );
            // 소유 여부를 정하는 타입만 쓴다
            return _lookup.publish( Hash::computeTypeKey<TInterface>(), static_cast<TInterface*>( &part ), _lookup.findOwner( Hash::computeTypeKey<TOwner>() ), kIsPublishedByMany<TInterface> );
        }

        /**
         * @brief 이름 @p name 의 자식 컬렉션을 만들어 매답니다(이미 있으면 그것). 자식은 이 컬렉션이 소유하고, 자식의 부모는 이 컬렉션입니다.
         * @details 자식이 공개한 칸은 이 컬렉션의 조회에 보인다. 서브시스템을 더한 뒤 초기화는 부른 쪽이 한다(자식의 `initializeAll`).
         *          `shutdownAll` · `destroyAll` · 소멸은 자식을 매단 역순으로 먼저 지운 뒤 이 컬렉션의 서브시스템을 내린다.
         */
        SubsystemCollection& mountChildScope( string_view name );
        /** @brief 이름 @p name 의 자식 컬렉션을 떼고 지웁니다(그 서브시스템을 종료 · 역순 소멸). 없으면 아무것도 하지 않습니다. */
        void unmountChildScope( string_view name );
        /** @brief 이름 @p name 의 자식 컬렉션입니다. 없으면 nullptr 입니다. */
        SubsystemCollection* findChildScope( string_view name ) const;
        /** @brief 매단 자식이 공개한 칸에서만 찾습니다(이 컬렉션 자신의 칸 · 상위 범위는 보지 않는다). 모듈에 넘기는 "모듈이 공개한 것" 창구가 쓴다. 없으면 nullptr 입니다. */
        void* findInMounted( uint64 typeHash ) const;
        /** @brief 매단 자식이 @p T 로 공개한 객체마다 @p visit( T& ) 를 부릅니다(매단 순서, 한 자식 안은 공개한 순서). 할당이 없어 프레임마다 불러도 된다. @p visit 안에서 범위를 매달거나 떼지 않는다. */
        template <class T, class TVisit>
        void visitMounted( TVisit&& visit ) const
        {
            for ( const ScopedMount& mounted : _listMounted )
            {
                for ( const LookupTable::Entry& entry : mounted._scope->_lookup.getEntries() )
                {
                    if ( entry._bPublished && entry._typeHash == Hash::computeTypeKey<T>() )
                        visit( *static_cast<T*>( entry._pObject ) );
                }
            }
        }
        /** @brief 초기화된 서브시스템(매단 자식 포함, `collectInitializedSubsystems` 순서) 가운데 @p predicate( const Subsystem& ) 가 참인 것이 있으면 true 입니다. 할당이 없어 프레임마다 불러도 된다. */
        template <class TPredicate>
        [[nodiscard]] bool containsInitializedIf( const TPredicate& predicate ) const
        {
            for ( const uint32 index : _running.getIndices() )
            {
                if ( predicate( *_listOwned[index]._pSubsystem ) )
                    return true;
            }
            for ( const ScopedMount& mounted : _listMounted )
            {
                if ( mounted._scope->containsInitializedIf( predicate ) )
                    return true;
            }
            return false;
        }

        /**
         * @brief 소유하지 않는 객체를 타입 @p T 로 겁니다. 객체는 컬렉션보다 오래 살아야 하고, 먼저 사라지면 `unbind` 합니다.
         * @note 이 컬렉션이 소유한 서브시스템의 멤버는 `exposeMember` 로 건다. 빌린 칸은 주인이 없어 초기화 중 조회의 의존 검사를 지나지 않는다.
         * @details @p T 가 const 면(공유 캐시의 카탈로그) `const T` 로 찾는 쪽만 찾는다(`findInLocator`). 칸의 `void*` 는 형식을 지운 저장일 뿐 const 는 해시에 남는다.
         * @return 같은 타입이 const 든 아니든 이미 걸려 있으면 false 이고 걸지 않습니다(먼저 `unregisterBorrowed`).
         */
        template <class T>
        [[nodiscard]] bool registerBorrowed( T* pObject )
        {
            using TPlain = std::remove_const_t<T>;
            if ( pObject == nullptr )
                return false;
            if ( _lookup.contains<TPlain>() )
                return false;
            return _lookup.add( Hash::computeTypeKey<T>(), const_cast<TPlain*>( pObject ), nullptr );
        }

        /** @brief 타입 @p T(건 때와 같은 const)로 빌려 건 객체를 풉니다. 소유한 서브시스템은 풀지 않습니다. */
        template <class T>
        void unregisterBorrowed()
        {
            _lookup.removeBorrowed( Hash::computeTypeKey<T>() );
        }

        /**
         * @brief const 로 빌려 건 칸 @p T 를 @p pLatest 로 바꿔 겁니다. 바꿨으면 true, @p pLatest 가 비었거나 이미 그 객체면 false 입니다.
         * @details 다시 읽힌 공유 카탈로그를 칸에 따라 거는 두 자리(`ScopedGameFeature::registerCatalog` · `GameInstance::followScopedSubsystem`)가 함께 쓴다.
         */
        template <class T>
        bool rebindBorrowed( const T* pLatest )
        {
            if ( pLatest == nullptr || find<const T>() == pLatest )
                return false;
            unregisterBorrowed<const T>();
            (void)registerBorrowed( pLatest ); // 방금 푼 칸이라 겹치지 않는다
            return true;
        }

        /** @brief 이 컬렉션(과 매단 자식이 공개한 칸)만 봐서 @p T 를 찾습니다. 상위 범위는 보지 않습니다. 없으면 nullptr 입니다. */
        template <class T>
        T* find() const
        {
            return findInLocator<T>( *this );
        }

        /**
         * @brief 이 컬렉션에 있어야 하는 @p T 입니다. 없으면 부른 쪽의 잘못이라 모든 구성에서 오류를 남기고 멈춥니다(`internal::LowLevelReportUtil::reportContractViolation`, 소유한 서브시스템을 초기화 뒤에 묻는 자리).
         * @details 같은 목록의 서브시스템을 초기화 중에 찾으면(`find` · `get` · `findSubsystemFrom` 모두) 찾는 쪽이 그것을 의존으로 선언했어야 한다. 아니면 그 초기화가 진다
         *          (`recordInitializeLookup`).
         */
        template <class T>
        T& get() const
        {
            return ::sw::internal::LowLevelReportUtil::requireNonNull( find<T>(), SW_FUNCTION_SIGNATURE );
        }

        /** @brief 이 컬렉션 자신의 칸(소유 · 빌림)에 걸린 타입 해시를 건 순서로 @p outListTypeHash 에 씁니다(자식 · 상위는 보지 않는다). 게임 기능 범위(`ScopedGameFeature`)의 해제 검사가 켜기 전후를 견준다. */
        void collectBoundTypes( vector<uint64>& outListTypeHash ) const;

        /**
         * @brief @p dependent 가 @p dependency 에 기댄다고 적습니다. 다음 정렬이 서브시스템이 선언한 의존(`getSubsystemDependencies`)에 이 간선을 더한다.
         * @details 엔진 서브시스템 공장이 다른 서브시스템을 받아 만들면(`engine::ScopedEngineSubsystemFactory::get`) 그 사실을 여기 적는다. 받은 것이 먼저 서고 늦게 내리며,
         *          교체(`shutdownDependents`)도 따라 내린다(언리얼 `InitializeDependency`). 둘 중 하나라도 이 컬렉션이 소유한 서브시스템이 아니거나 둘이 같으면 멈춘다.
         */
        void addDependency( const Subsystem& dependent, const Subsystem& dependency );

        /**
         * @brief 위상 순서로 `initializeSubsystem` 을 부릅니다. 각 초기화는 그 서브시스템의 메모리 태그 아래에서 돕니다. 매단 자식은 따로 초기화한다.
         * @details `Failed` 면 거기서 멈추고 false 입니다(`getError` 에 어느 것인지 적는다). `SkipDependents` 면 그에 의존하는 서브시스템을 건너뜁니다.
         *          @p host 와 겹치지 않는 호스트의 서브시스템은 부르지 않고 건너뜁니다(전용 서버의 RHI · 렌더러 · 플레이어 설정).
         * @return 정렬이 유효하고 실패한 서브시스템이 없으면 true 입니다.
         */
        [[nodiscard]] bool initializeAll( SubsystemHostMask host );
        /**
         * @brief 매단 자식을 매단 역순으로 지운 뒤, 초기화한 서브시스템을 역순으로 모두 멈추고(`stopSubsystem`) 다시 역순으로 모두 종료합니다(`shutdownSubsystem`). 두 번 불러도 됩니다.
         * @details 자식 서브시스템은 이 컬렉션의 서브시스템에 기댄다(모듈의 데이터 캐시가 에셋 매니저에 올라 있다). 그래서 소멸뿐 아니라 종료도 자식이 먼저다.
         *          자기 서브시스템만 종료하면 자식이 아직 등록을 쥔 채 부모가 내려간다(배포의 `Asset cache '…' is still registered`).
         */
        void shutdownAll();
        /**
         * @brief 매단 자식과 소유한 서브시스템의 조회 칸을 지운 뒤, 모든 서브시스템을 초기화 순서의 역순으로 소멸시키고 목록을 비웁니다. 빌려 건 객체는 남습니다.
         * @details 아직 종료하지 않은 것이 있으면 먼저 종료한다. 초기화한 것뿐 아니라 실패한 것, 건너뛴 것, 닿지 못한 것도 소멸합니다. 정렬이 안 됐으면(오류) 추가의 역순입니다.
         */
        void destroyAll();

        /**
         * @brief @p subsystem 에 (간접으로라도) 의존하는 초기화된 서브시스템을 `shutdownAll` 과 같이 역순으로 멈춘 뒤 역순으로 종료합니다. @p subsystem 자신은 그대로 둡니다.
         * @details 기동 중에 하나를 갈아 끼울 때 씁니다(백엔드 교체: RHI 의 디바이스를 다시 만든다). 내린 것은 `restartStopped` 가 다시 세웁니다.
         */
        void shutdownDependents( const Subsystem& subsystem );
        /**
         * @brief `shutdownDependents` 가 내린 서브시스템을 위상 순서로 다시 초기화합니다.
         * @return 모두 다시 섰으면 true 입니다. 실패한 것에서 멈추고(`getError` 에 적는다), 그것과 나머지는 내린 채로 남습니다(종료 대상에서도 빠진다).
         */
        [[nodiscard]] bool restartStopped();

        /** @brief 서브시스템 수입니다(추가한 수). */
        uint32 getSubsystemCount() const { return static_cast<uint32>( _listOwned.size() ); }
        /** @brief @p index(추가한 자리)의 서브시스템입니다. `destroyAll` 뒤에는 없습니다. */
        Subsystem& getSubsystem( uint32 index ) const { return *_listOwned[index]._pSubsystem; }
        /** @brief 의존에서 계산한 초기화 순서(자리)입니다. 종료 · 소멸은 이 역순입니다. 정렬 전이나 오류면 빕니다. */
        const vector<uint32>& getInitializeOrder() const { return _order.getOrder(); }
        /** @brief 지금 초기화돼 있는 서브시스템(자리, 초기화한 순서)입니다. */
        const vector<uint32>& getInitializedIndices() const { return _running.getIndices(); }
        /** @brief 서브시스템 하나의 기동 시간입니다(시동 요약 로그의 재료). */
        struct SubsystemTiming
        {
            const utf8* _pName;  ///< `getSubsystemName()`. 서브시스템이 사는 동안 유효한 상수 글
            int64       _micros; ///< `initializeSubsystem` 의 벽시계 마이크로초
        };
        /** @brief 기동 시간을 잴지 정합니다(기본은 재지 않음). 단조 시계(`MonotonicClock`)를 직접 읽는다. */
        void setTimingEnabled( bool bEnabled ) { _bTimingEnabled = bEnabled ? SW_TRUE : SW_FALSE; }
        /** @brief 종료 단계 하나가 끝날 때마다 부르는 함수입니다. @p pStepName 은 부르는 동안만 유효합니다. */
        using ShutdownStepFunction = void ( * )( const utf8* pOwnerName, const utf8* pStepName );
        /**
         * @brief `shutdownAll` · `destroyAll` 이 서브시스템을 멈출(`<이름> stop`) 때와 내릴(`<이름>`) 때마다 @p pfnStepEnded 를 바로 부르게 합니다.
         * @details 끝에 모아 알리면 도중에 강제로 끝난 프로세스에 남지 않는다. 걸지 않은 목록(코어)은 알리지 않는다. @p pOwnerName 은 목록이 사는 동안 유효해야 한다.
         */
        void setShutdownStepListener( const utf8* pOwnerName, ShutdownStepFunction pfnStepEnded )
        {
            _running._pShutdownOwnerName = pOwnerName;
            _running._pfnShutdownStep    = pfnStepEnded;
        }
        /** @brief 정렬 오류 · 초기화 실패입니다. 없으면 빈 글입니다. */
        const string& getError() const { return _error; }

        /** @brief 상위 범위를 바꿉니다(없으면 nullptr). */
        void setParentScope( const ISubsystemLocator* pParent ) { _pParent = pParent; }

        void*                    findInScope( uint64 typeHash ) const override;
        const ISubsystemLocator* getParentScope() const override { return _pParent; }
        void*                    findHostModuleVisibleInScope( uint64 typeHash ) const override;
        const Subsystem*         findOwnerInScope( uint64 typeHash ) const override { return _lookup.findOwner( typeHash ); }
        void                     collectInitializedSubsystems( vector<Subsystem*>& outListSubsystem ) const override;
        Subsystem*               findInitializedByName( string_view name ) const override;

        /**
         * @brief 주인이 @p pSlotOwner 인 서브시스템 칸(`SubsystemSlot`)을 읽었음을 초기화 중 의존 검사(`recordInitializeLookup`)에 알립니다 — 칸 길도 범위 조회와 같은 검사를 지난다.
         * @details 칸은 `initializeAll` 앞에 묶여 아직 서지 않은 서브시스템을 줄 수 있다. 초기화 밖에서는 스레드 지역 값 하나를 읽고 끝나고(범위 길과 같다),
         *          창구는 프레임마다 많이 불리므로 배포(Shipping)에서는 통째로 빠진다(`SW_DO_CHECKS` — 언리얼 `DO_CHECK` 자리). 빌려 건 객체(주인 nullptr)는 볼 것이 없다.
         */
        static SW_INLINE void recordSlotLookup( [[maybe_unused]] const Subsystem* pSlotOwner )
        {
#if defined( SW_DO_CHECKS )
            if ( pSlotOwner != nullptr )
                recordInitializeLookup( *pSlotOwner );
#endif
        }

        /**
         * @class ScopedHostedCommandlet
         * @brief 초기화 안에서 그 서브시스템의 것이 아닌 일(단위 테스트 실행 · 쿠킹 같은 헤드리스 작업)을 도는 동안 초기화 조회 기록을 내려 둡니다. 소멸이 되돌립니다.
         * @details 그 일의 조회는 초기화하는 서브시스템의 의존이 아니다. 언리얼 커맨드릿처럼 엔진을 빌려 쓰는 다른 프로그램이다. 기록을 그대로 두면 테스트 본문이
         *          찾은 서브시스템(UI 등)이 `Headless` 의 빠진 의존으로 잡혀 기동이 졌다. 작업을 엔진 초기화 뒤로 옮기는 것이 상용 구조지만, 작업이 기동 단계 사이(의존 뒤 · 피의존 앞)에 서야 하는 지금은 이 경계로 가른다.
         */
        class ScopedHostedCommandlet
        {
        public:
            ScopedHostedCommandlet();
            ~ScopedHostedCommandlet();
            ScopedHostedCommandlet( const ScopedHostedCommandlet& )            = delete;
            ScopedHostedCommandlet& operator=( const ScopedHostedCommandlet& ) = delete;

        private:
            void* _pSaved; ///< 내려 둔 프레임(`SubsystemCollection.cpp` 의 내부 형식이라 헤더에 드러내지 않는다)
        };

    private:
        friend struct SubsystemCollectionTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 소유한 서브시스템 하나와 그것을 넘긴 타입으로 소멸시키는 함수입니다. */
        struct OwnedSubsystem
        {
            Subsystem* _pSubsystem;
            void ( *_pDestroy )( Subsystem* pSubsystem );
        };

        /**
         * @class LookupTable
         * @brief 이 컬렉션 자신의 조회 칸(소유 · 빌림)입니다. 같은 타입의 칸은 하나다(여럿이 공개하는 인터페이스 `kIsPublishedByMany` 만 뺀다). 자식 · 상위 범위는 컬렉션이 본다.
         */
        class SW_API LookupTable
        {
        public:
            /** @brief 조회 칸 하나입니다. */
            struct Entry
            {
                uint64              _typeHash{};                                   ///< 걸린 타입의 해시
                void*               _pObject{};                                    ///< 걸린 객체(그 타입으로 바꾼 주소)
                Subsystem*          _pOwner{};                                     ///< 이 칸을 가진, 이 컬렉션이 소유한 서브시스템(빌려 건 칸은 nullptr). 초기화 중 조회의 의존 검사가 쓴다
                bool                _bPublished{ false };                          ///< 매단 부모의 조회에도 보이면 true(`publish`)
                SubsystemVisibility _visibility{ SubsystemVisibility::ScopeOnly }; ///< 모듈 서브시스템 범위에도 보이는지(걸린 형식의 `kSubsystemVisibilityOf`)
            };

        private:
            static constexpr uint32 kInlineEntryCount = 16; ///< 힙 없이 드는 조회 칸 수
            using EntryList                           = small_vector<Entry, kInlineEntryCount>;

        public:
            /** @brief 칸을 더합니다. 같은 타입이 이미 있으면 false 입니다. */
            [[nodiscard]] bool add( uint64 typeHash, void* pObject, Subsystem* pOwner, SubsystemVisibility visibility = SubsystemVisibility::ScopeOnly );
            /** @brief 칸을 공개합니다. 같은 객체로 이미 걸렸으면 표시만 더하고, 다른 객체로 걸렸으면 @p bAllowMany 일 때만 칸을 하나 더한다(아니면 false). */
            [[nodiscard]] bool publish( uint64 typeHash, void* pObject, Subsystem* pOwner, bool bAllowMany );
            /** @brief 빌려 건 칸 하나를 지웁니다. 소유한 서브시스템의 칸은 두고, 없으면 아무것도 하지 않습니다. */
            void removeBorrowed( uint64 typeHash );
            /** @brief 소유한 서브시스템의 칸을 모두 지웁니다. 빌린 칸도 없으면 저장소를 놓는다(기동 뒤에 자란 칸이 종료 누수 보고에 남지 않게). */
            void removeOwned();
            /** @brief @p typeHash 의 칸입니다. 없으면 nullptr 입니다. */
            const Entry* find( uint64 typeHash ) const;
            /** @brief @p typeHash 칸을 가진 소유한 서브시스템입니다. 빌려 건 칸 · 없는 칸이면 nullptr 입니다. */
            Subsystem* findOwner( uint64 typeHash ) const;
            /** @brief @p TPlain 이 const 든 아니든 이미 걸려 있으면 true 입니다. */
            template <class TPlain>
            bool contains() const
            {
                return find( Hash::computeTypeKey<TPlain>() ) != nullptr || find( Hash::computeTypeKey<const TPlain>() ) != nullptr;
            }
            /** @brief 칸 전체입니다(건 순서). */
            const EntryList& getEntries() const { return _listEntry; }

        private:
            /// @brief 범위 대부분(호스트 · 모듈 · 키트)은 칸이 열 몇 개라 인라인에 든다(언리얼 `TInlineAllocator` 자리). 기동 뒤에 칸을 빌려 걸고
            ///        풀어도(시나리오 재생기) 힙 저장소가 새로 자라지 않는다. 힙이면 그 저장소가 허물어도 남는 빌린 칸과 함께 종료 누수 보고에 찍혔다.
            EntryList _listEntry{};
        };

        /**
         * @class SortedOrder
         * @brief 의존(서브시스템의 선언 + 적은 간선)에서 계산한 초기화 순서입니다. 자리는 소유 목록(`_listOwned`)의 자리입니다.
         */
        class SW_API SortedOrder
        {
        public:
            /** @brief 의존 그래프의 노드 하나입니다(이름과 먼저 서야 하는 이름들). */
            struct Node
            {
                const utf8*             _pName;           ///< 이름
                span<const utf8* const> _listDependency;  ///< 먼저 서야 하는 이름들(없으면 오류)
                span<const utf8* const> _listDependent{}; ///< 뒤에 서야 하는 이름들(역방향 의존, 없으면 건너뛴다)
            };

            /** @brief `computeGraph` 의 결과입니다. 인덱스는 노드 목록의 자리입니다. */
            struct Graph
            {
                vector<uint32>         _listOrder;      ///< 초기화 순서(위상 순서). 준비된 노드가 여럿이면 이름이 앞인 것이 먼저입니다
                vector<vector<uint32>> _listDependency; ///< 노드마다 먼저 서야 하는 노드
            };

            /** @brief @p dependent 가 @p dependency 에 기댄다는 간선을 적습니다. 순서는 다음 `sort` 가 다시 낸다. */
            void addEdge( const Subsystem& dependent, const Subsystem& dependency );
            /** @brief 소유 목록이 바뀌었음을 적습니다. */
            void invalidate() { _bSorted = SW_FALSE; }
            /** @brief 마지막 추가 뒤에 `sort` 를 불렀으면 true 입니다(졌어도 true — 같은 목록을 다시 정렬하지 않는다). */
            bool isSorted() const { return _bSorted == SW_TRUE; }
            /** @brief @p listOwned 를 의존으로 정렬합니다. 같은 이름 · 모르는 의존 · 순환 · 호스트 어긋남이면 오류이고 순서는 빕니다. */
            [[nodiscard]] expected<void> sort( const vector<OwnedSubsystem>& listOwned );
            /** @brief 초기화 순서(자리)입니다. 정렬 전이나 오류면 빕니다. */
            const vector<uint32>& getOrder() const { return _listOrder; }
            /** @brief @p index 보다 먼저 서야 하는 자리입니다. */
            const vector<uint32>& getDependencies( uint32 index ) const { return _listDependency[index]; }
            /** @brief 자리마다 @p dependencyIndex 에 기대면(간접 포함) `SW_TRUE` 인 표입니다. 초기화 중 의존 검사와 `shutdownDependents` 가 함께 쓴다. */
            vector<uint8> computeDependentFlags( uint32 dependencyIndex ) const;
            /** @brief 적은 간선까지 지우고 저장소를 놓습니다. */
            void reset();
            /**
             * @brief 노드 목록을 위상 정렬합니다. 준비된 노드가 여럿이면 이름이 앞인 것이 먼저입니다(목록 순서는 보지 않습니다).
             * @return 정렬한 그래프. 같은 이름(`Error::Type::AlreadyExists`) · 모르는 의존(`NotFound`, 대상 `A -> B`) · 순환(`Cycle`, 대상은 남은 이름들)이면 오류입니다.
             */
            [[nodiscard]] static expected<Graph> computeGraph( const vector<Node>& listNode );

        private:
            /** @brief `addEdge` 가 적은 간선 하나입니다. */
            struct Edge
            {
                const Subsystem* _pDependent;
                const Subsystem* _pDependency;
            };

        private:
            vector<uint32>         _listOrder{};         ///< 초기화 순서(자리)
            vector<vector<uint32>> _listDependency{};    ///< 자리마다 먼저 서야 하는 자리
            vector<Edge>           _listEdge{};          ///< 적은 간선
            uint8                  _bSorted{ SW_FALSE }; ///< 마지막 추가 뒤에 정렬했는가
        };

        /**
         * @class RunList
         * @brief 초기화해 지금 도는 서브시스템(자리, 초기화한 순서)과 그 종료입니다. 내릴 때는 늘 역순으로 모두 멈춘 뒤 역순으로 모두 종료한다 — 한 서브시스템이 비우는 남은
         *        일(완료 콜백)이 먼저 놓인 다른 서브시스템을 부르지 않게.
         */
        class SW_API RunList
        {
        public:
            const utf8*          _pShutdownOwnerName{ nullptr }; ///< `_pfnShutdownStep` 에 넘기는 목록 이름
            ShutdownStepFunction _pfnShutdownStep{ nullptr };    ///< 종료 단계를 듣는 함수(`setShutdownStepListener`, 없으면 nullptr)

            /** @brief @p listOwned 는 자리를 풀 소유 목록이고 이 객체보다 오래 삽니다. */
            explicit RunList( const vector<OwnedSubsystem>& listOwned )
                : _listOwned{ listOwned }
            {
            }

            /** @brief 도는 자리입니다. */
            const vector<uint32>& getIndices() const { return _listInitialized; }
            /** @brief 초기화한 @p index 를 끝에 더합니다. */
            void add( uint32 index ) { _listInitialized.push_back( index ); }
            /** @brief 모두 내립니다. 내리는 단계마다 듣는 함수를 부른다. 두 번 불러도 됩니다. */
            void shutdownAll();
            /** @brief @p listDependent 가 표시한 자리만 내리고, 다시 세울 것으로 기억합니다(`takeStopped`). */
            void shutdownDependents( const vector<uint8>& listDependent );
            /** @brief `shutdownDependents` 가 내린 자리(초기화 순서)를 꺼냅니다. */
            [[nodiscard]] vector<uint32> takeStopped();
            /** @brief 도는 자리를 초기화 순서 @p listOrder 로 되돌립니다(다시 세운 것은 끝에 붙었다). */
            void sortBy( const vector<uint32>& listOrder );
            /** @brief 기록을 비우고 저장소를 놓습니다(내리지는 않는다). */
            void reset();

        private:
            const vector<OwnedSubsystem>& _listOwned;         ///< 자리를 푸는 소유 목록
            vector<uint32>                _listInitialized{}; ///< 초기화한 자리(종료가 역순으로 돈다)
            vector<uint32>                _listStopped{};     ///< `shutdownDependents` 가 내린 자리(초기화 순서)
        };

        /** @brief 매단 자식 컬렉션 하나입니다(이 컬렉션이 소유한다). */
        struct ScopedMount
        {
            string                          _name;  ///< 매단 이름(모듈 이름)
            unique_ptr<SubsystemCollection> _scope; ///< 자식 컬렉션
        };

        template <class TSubsystem>
        static void destroyAs( Subsystem* pSubsystem )
        {
            default_delete<TSubsystem>{}( static_cast<TSubsystem*>( pSubsystem ) );
        }

        /** @brief 형식이 상수로 적은 선언(할당 용도 · 도는 호스트 · 키 선언)을 인스턴스에 붙입니다. 목록은 형식을 지운 채 들어 여기서만 읽을 수 있다. */
        template <class TSubsystem>
        static void linkTypeDeclarations( TSubsystem& subsystem )
        {
            Subsystem& base = subsystem;
            base._memoryTag = TSubsystem::kSubsystemMemoryTag;
            base._host      = TSubsystem::kSubsystemHost;
            if constexpr ( kSubsystemSimulationStateDeclared<TSubsystem> )
            {
                static_assert( TSubsystem::kSimulationState.template matches<TSubsystem>(),
                               "kSimulationState is carried exactly when the subsystem has public writeSimulationState and restoreSimulationState" );
                base._simulationState = TSubsystem::kSimulationState.template linkTo<TSubsystem>();
            }
        }

        /** @brief @p index 의 서브시스템을 그 메모리 태그 아래에서 초기화합니다. */
        SubsystemInitResult initializeAt( uint32 index );
        /** @brief 매단 자식 컬렉션을 매단 역순으로 지웁니다(`shutdownAll` · `destroyAll` 의 첫 단계). */
        void destroyMountedScopes();
        /** @brief 공개한 칸을 이 컬렉션과 그 자식에서 찾습니다(매단 부모가 부른다). */
        void* findPublished( uint64 typeHash ) const;
        /** @brief 찾은 칸의 객체를 돌려줍니다. 소유한 서브시스템의 칸이면 초기화 중 의존 검사에 알린다(`recordInitializeLookup`). */
        static void* resolveEntry( const LookupTable::Entry& entry );
        /**
         * @brief 이 스레드에서 초기화 중인 서브시스템이 범위 조회 · 엔진 서브시스템 칸으로 @p target 을 얻었음을 알립니다(컬렉션의 조회가 소유한 칸을 돌려줄 때, `engine::EngineScopeUtil::getSubsystem` · `findSubsystem` 이 소유자가 있는 칸을 읽을 때 부른다).
         * @details @p target 이 지금 초기화 중인 목록(가장 안쪽)의 것인데 그 서브시스템 자신도, 선언한 의존(간접 포함, 역방향 의존 칸으로 생긴 것도)도 아니면 그 초기화는 진다:
         *          `initializeAt` 이 종료를 부르고 `Failed` 로 바꾸며 `getError` 에 두 이름을 적는다. 의존을 빼먹은 조회는 이름 순서가 우연히 맞으면 지나가다가
         *          서브시스템 하나를 더하는 순간 아직 서지 않은 객체를 읽는다. 그 모양을 기동에서 바로 멈춘다(언리얼 `InitializeDependency` 가 맡는 자리).
         *          다른 목록(상위 범위 · 매단 자식)의 객체는 범위 수명이 지키므로 보지 않는다. 초기화 밖 · 다른 스레드의 조회는 아무 일도 하지 않는다.
         */
        static void recordInitializeLookup( const Subsystem& target );
        /** @brief 의존으로 정렬합니다. 오류(같은 이름 · 모르는 의존 · 순환 · 호스트 어긋남)면 false 이고 `getError` 에 적습니다. */
        [[nodiscard]] bool sort();

    private:
        vector<OwnedSubsystem>   _listOwned;      ///< 추가한 순서(자리). 소유한다(`destroyAll` 이 `_pDestroy` 로 지운다)
        LookupTable              _lookup;         ///< 조회 칸
        SortedOrder              _order;          ///< 초기화 순서
        RunList                  _running;        ///< 초기화해 도는 것
        vector<SubsystemTiming>  _listInitTiming; ///< 마지막 `initializeAll` 이 초기화를 부른 서브시스템의 시간(위상 순서, 건너뛴 것은 없다). 개발 도구의 시동 요약이 읽는다
        string                   _error;          ///< 정렬 오류 · 초기화 실패
        vector<ScopedMount>      _listMounted;    ///< 매단 자식 컬렉션(매단 순서)
        const ISubsystemLocator* _pParent;        ///< 상위 범위(없으면 nullptr)
        uint8                    _bTimingEnabled; ///< 기동 시간을 재는가(`setTimingEnabled`)
    };

    /**
     * @class ScopedSubsystemCollection
     * @brief 이 객체가 사는 동안 @p collection 을 지금 컬렉션으로 겁니다. 앞 컬렉션 @p pPrevious 를 상위로 이어, 거기 없는 것은 앞 컬렉션에서 찾습니다.
     * @details 게임 인스턴스 · 에디터 범위 없이 도는 테스트가 서브시스템을 잠시 걸 때 쓴다(`game::ScopedGameScope` · `editor::ScopedEditorScope` 가 자기 수명의 걸기 함수를 넘긴다).
     *          소멸이 앞 컬렉션을 되돌린다. 중첩해도 된다.
     */
    class ScopedSubsystemCollection
    {
    public:
        using SetCurrentFunction = void ( * )( SubsystemCollection* pCollection );

        ScopedSubsystemCollection( SubsystemCollection& collection, SubsystemCollection* pPrevious, SetCurrentFunction pSetCurrent )
            : _pPrevious{ pPrevious }
            , _pSetCurrent{ pSetCurrent }
        {
            collection.setParentScope( _pPrevious );
            _pSetCurrent( &collection );
        }
        ~ScopedSubsystemCollection() { _pSetCurrent( _pPrevious ); }

        ScopedSubsystemCollection( const ScopedSubsystemCollection& )            = delete;
        ScopedSubsystemCollection& operator=( const ScopedSubsystemCollection& ) = delete;

    private:
        SubsystemCollection* _pPrevious;   ///< 걸기 전의 지금 컬렉션
        SetCurrentFunction   _pSetCurrent; ///< 그 수명의 지금 컬렉션을 거는 함수
    };
} // namespace sw
