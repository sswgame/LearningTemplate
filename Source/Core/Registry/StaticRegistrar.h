/**
 * @file StaticRegistrar.h
 * @brief 정적 등록자(`StaticRegistrar`)와 등록 결과 · 겹침 정책 · 거절 로그 · 목록 형식의 앞선 선언입니다.
 * @details 등록자 형식을 정의하는 헤더(`SW_DEFINE_STATIC_REGISTRAR` · `SW_DEFINE_NAMED_ENTRY_REGISTRAR`)가 목록 본문(`RegistrationList.h`, 천 줄 넘는 템플릿)을
 *          읽지 않게 떼어 둔 것이다. 목록을 만지는 곳(등록 · 찾기 TU, `getEntries()` 를 인라인으로 부르는 헤더)은 `RegistrationList.h` 를 직접 include 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/SourceLocation.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Registry/ModuleObjectRegistrar.h"

#include <type_traits>
#include <utility>

namespace sw
{
    /** @brief `RegistrationList::add` 의 결과입니다. */
    enum class RegistrationResult : uint8
    {
        Added,          ///< 새로 올렸습니다
        AlreadyPresent, ///< 같은 객체가 이미 올라 있습니다(멱등 — 할 일이 없습니다)
        NullItem,       ///< nullptr 은 올리지 않습니다
        EmptyName,      ///< 이름을 요구하는 목록(`bRequireName`)에 이름이 비었습니다
        DuplicateName,  ///< 같은 이름의 다른 객체가 이미 올라 있습니다 — 먼저 것을 둡니다
    };

    /**
     * @brief 같은 이름(또는 번호)의 다른 등록이 이미 있을 때 레지스트리가 하는 일입니다. 레지스트리는 겹침 문구와 심각도를 따로 정하지 않고 이 값만 고릅니다.
     * @details 두 정책 모두 `Registration.DuplicateName` 오류 줄 하나(두 자리 포함)를 남깁니다. 정적 등록자가 올리는 중의 겹침은 정적 등록 거절로 세어 시작 단계가 로드 오류로 멈춥니다.
     *          기본이 `Reject` 인 까닭: 부른 쪽이 거절을 돌려받아 되돌리거나(서비스 범위 · 요청 번호) 테스트가 겹침을 되묻는다. 언리얼 · Godot 의 클래스 · 콘솔 변수 등록도 오류를 남기고 먼저 것을 둔다.
     */
    enum class DuplicateNamePolicy : uint8
    {
        Reject, ///< 먼저 것을 두고 거절을 돌려준다(`DuplicateName` · false)
        Fatal,  ///< 오류 줄을 남기고 프로세스를 멈춘다. 겹치면 다른 프로세스와의 약속(알림 중계 · 메시지 종류)이 조용히 깨지는 표가 고른다
    };

    // 목록 형식의 앞선 선언이다. 기본 인자는 여기 한 곳에만 둔다(정의는 `RegistrationList.h`).
    template <typename T, DuplicateNamePolicy kDuplicatePolicy = DuplicateNamePolicy::Reject>
    class RegistrationList;
    template <typename T, DuplicateNamePolicy kDuplicatePolicy = DuplicateNamePolicy::Reject>
    class LockedRegistrationList;
    template <typename T>
    class LockedRegistrationListWithRejected;

    /**
     * @brief 거절된 등록(`DuplicateName` · `EmptyName` · `NullItem`)을 오류 로그로 남깁니다. `Added` · `AlreadyPresent` 는 아무것도 하지 않습니다.
     * @param pWhat 등록 대상의 영문 이름입니다("Debug HUD section"). 문자열 리터럴이어야 합니다.
     * @param name 거절된 항목의 이름입니다.
     * @details 로그 id 는 `Registration.DuplicateName` · `Registration.EmptyName` · `Registration.NullItem` 입니다. 레지스트리가 손으로 문구를 쓰지 않도록 `addLogged` 가 부릅니다.
     */
    SW_API void reportRegistrationRejected( RegistrationResult result, const utf8* pWhat, string_view name );
    /**
     * @brief 위와 같고, 겹친 이름이면 먼저 오른 항목 @p pExistingItem 의 정적 등록 자리와 지금 등록하는 정적 등록자의 자리를 함께 찍습니다.
     * @details 정적 등록자(`StaticRegistrar`)가 올리는 중에 거절되면 정적 등록 거절로 센다(`collectRejectedStaticRegistrations`) — 시작 단계(`App --test` · `-scenario`)가 0 이 아니면
     *          로드 오류로 멈춘다. 예전에는 오류 줄 하나만 남고 뒤의 등록이 조용히 빠져, 두 갈래가 같은 감시 값 · 단계를 더한 것이 전체 검증 중간에야 드러났다.
     */
    SW_API void reportRegistrationRejected( RegistrationResult result, const utf8* pWhat, string_view name, const void* pExistingItem );
    /** @brief 위와 같고, 겹친 이름이면 @p policy 를 따릅니다(`Fatal` 이면 오류 줄 뒤에 멈춘다). 손으로 짠 표(번호 키 · 소유 값)도 겹침은 이것으로 알린다. */
    SW_API void reportRegistrationRejected( RegistrationResult result, const utf8* pWhat, string_view name, const void* pExistingItem, DuplicateNamePolicy policy );

    namespace internal
    {
        /** @brief 등록 줄이 내는 이름(`const utf8*` · `string_view` · `string`)을 거절 판정 · 로그에 쓰는 글로 바꿉니다. null 글은 빈 이름입니다. */
        inline string_view toRegistrationName( const utf8* pName )
        {
            return pName != nullptr ? string_view{ pName } : string_view{};
        }
        inline string_view toRegistrationName( string_view name )
        {
            return name;
        }
        inline string_view toRegistrationName( const string& name )
        {
            return string_view{ name };
        }
    } // namespace internal

    /**
     * @brief 목록에 올리기 전에 등록 줄 하나를 봅니다. null 이면 `NullItem`, 이름이 비면 `EmptyName`, 필수 칸이 비면 `NullItem` 으로 거절하고 사유마다 공용 로그를 남깁니다.
     * @param getName 줄의 이름을 내는 함수입니다(`const utf8*` · `string_view` · `string`).
     * @param isComplete 줄의 필수 칸(본문 함수 등)이 다 찼으면 true 를 내는 함수입니다.
     * @details 레지스트리마다 사유를 손으로 고르면 순서와 사유가 갈라지고, 로그 없이 false 만 내면 등록자가 그 줄 없이 조용히 기동한다.
     */
    template <typename T, typename TGetName, typename TIsComplete>
    [[nodiscard]] bool validateRegistration( const T* pItem, const utf8* pWhat, TGetName&& getName, TIsComplete&& isComplete )
    {
        if ( pItem == nullptr )
        {
            reportRegistrationRejected( RegistrationResult::NullItem, pWhat, string_view{} );
            return false;
        }
        const auto&       itemName = getName( *pItem ); // 값으로 짓는 이름도 이 함수 끝까지 산다
        const string_view name     = internal::toRegistrationName( itemName );
        if ( name.empty() )
        {
            reportRegistrationRejected( RegistrationResult::EmptyName, pWhat, name );
            return false;
        }
        if ( isComplete( *pItem ) == false )
        {
            reportRegistrationRejected( RegistrationResult::NullItem, pWhat, name );
            return false;
        }
        return true;
    }

    /** @brief 필수 칸이 없는 표의 `validateRegistration` 입니다(null · 빈 이름만 거절). */
    template <typename T, typename TGetName>
    [[nodiscard]] bool validateRegistration( const T* pItem, const utf8* pWhat, TGetName&& getName )
    {
        return validateRegistration( pItem, pWhat, std::forward<TGetName>( getName ), []( const T& )
        { return true; } );
    }

    /** @brief 이름으로 찾지 않는 표의 `validateRegistration` 입니다. null 이거나 필수 칸이 빈 줄을 `NullItem` 으로 거절합니다. */
    template <typename T, typename TIsComplete>
    [[nodiscard]] bool validateUnnamedRegistration( const T* pItem, const utf8* pWhat, TIsComplete&& isComplete )
    {
        if ( pItem != nullptr && isComplete( *pItem ) )
            return true;
        reportRegistrationRejected( RegistrationResult::NullItem, pWhat, string_view{} );
        return false;
    }

    /** @brief 필수 칸이 없는 표의 `validateUnnamedRegistration` 입니다(null 만 거절). */
    template <typename T>
    [[nodiscard]] bool validateUnnamedRegistration( const T* pItem, const utf8* pWhat )
    {
        return validateUnnamedRegistration( pItem, pWhat, []( const T& )
        { return true; } );
    }

    /**
     * @class StaticRegistrarSite
     * @brief 정적 등록자(`StaticRegistrar`)의 자리(파일 · 줄)와 살아 있는 등록자 사슬입니다 — 겹친 이름을 알릴 때 먼저 오른 등록과 지금 등록의 자리를 함께 찾는다.
     * @details 노드는 등록자 자신이라 할당이 없고, 사슬 머리 · 잠금은 상수 초기화다(다른 TU · DLL 의 정적 초기화 · 모듈 언로드 중에도 안전하다 — `RegistrationListBase` 와 같은 모양).
     *          "올리는 중" 자리는 스레드마다다 — 정적 초기화와 모듈 등록은 이미지를 올리는 스레드에서 돈다.
     *          모듈 이미지를 올리는 동안(`ModuleImageLoadScope`) 만든 등록자는 모듈 객체 사슬에 달려 모듈 등록이 붙이고 뗀다(`ModuleObjectAttachStage::BeforeTypes`).
     */
    class SW_API StaticRegistrarSite : public ModuleObjectRegistrar
    {
    public:
        StaticRegistrarSite( const StaticRegistrarSite& )            = delete;
        StaticRegistrarSite& operator=( const StaticRegistrarSite& ) = delete;

        /** @brief 이 스레드가 지금 올리는 중인 정적 등록자의 자리입니다. 올리는 중이 아니면(실행 중 손으로 부른 등록) 빈 값입니다. */
        [[nodiscard]] static optional<SourceLocation> findActiveRegistrationSite();
        /** @brief 항목 @p pItem 을 올린 살아 있는 정적 등록자의 자리입니다(사본). 없으면 빈 값입니다. */
        [[nodiscard]] static optional<SourceLocation> findSiteOf( const void* pItem );

        ModuleObjectAttachStage getAttachStage() const override { return ModuleObjectAttachStage::BeforeTypes; }

    protected:
        /** @brief 살아 있는 정적 등록자 사슬에 오릅니다. 모듈 이미지를 올리는 중이면 모듈 객체 사슬에도 단다. */
        StaticRegistrarSite( const void* pItem, SourceLocation site );
        ~StaticRegistrarSite();
        /**
         * @brief 범위 동안 이 스레드의 "올리는 중" 자리를 이 등록자로 두고, 끝나면 앞 자리로 되돌립니다. 파생이 등록 함수를 부르는 동안 둔다.
         * @details 등록 함수 안에서 다른 정적 등록자가 오르면(중첩) 안쪽이 끝난 뒤에도 바깥 자리가 남아야 겹친 이름 보고가 바깥 등록의 자리를 적는다.
         */
        class ActiveRegistrationScope
        {
        public:
            explicit ActiveRegistrationScope( const StaticRegistrarSite& site )
                : _pPrevious{ site.beginRegistration() }
            {
            }
            ~ActiveRegistrationScope() { endRegistration( _pPrevious ); }

            ActiveRegistrationScope( const ActiveRegistrationScope& )            = delete;
            ActiveRegistrationScope& operator=( const ActiveRegistrationScope& ) = delete;

        private:
            const StaticRegistrarSite* _pPrevious; ///< 이 범위 앞의 "올리는 중" 자리(없으면 nullptr)
        };

        /** @brief 모듈 등록이 붙일 등록자인가입니다. 아니면 파생이 만들 때 붙는다. */
        bool isDeferred() const { return _attachTiming == ModuleObjectAttachTiming::Deferred; }

    private:
        StaticRegistrarSite( const void* pItem, SourceLocation site, ModuleObjectAttachTiming attachTiming );
        /** @brief 이 스레드의 "올리는 중" 자리가 됩니다. 앞 자리를 돌려준다(`ActiveRegistrationScope` 만 부른다). */
        const StaticRegistrarSite* beginRegistration() const;
        /** @brief "올리는 중" 자리를 @p pPrevious 로 되돌립니다. */
        static void endRegistration( const StaticRegistrarSite* pPrevious );

    private:
        const void*                  _pItem; ///< 올린 항목의 주소(함수 포인터 항목이면 nullptr — 찾지 않는다)
        SourceLocation               _site;
        mutable StaticRegistrarSite* _pPrevious; ///< 사슬 이웃 — 정적 `const` 등록자도 이웃이 오르내릴 때 고친다
        mutable StaticRegistrarSite* _pNext;
        ModuleObjectAttachTiming     _attachTiming; ///< 만들 때 모듈 이미지를 올리는 중이었는가
    };

    /**
     * @class StaticRegistrar
     * @brief 정적 등록자의 공통 틀입니다. 등록 함수로 올리고, 떼거나 사라질 때(모듈 등록 해제 · 모듈 언로드 · 프로세스 끝) 올렸던 것만 내리기 함수로 내립니다.
     * @details 기능마다 손으로 쓰던 "등록자 구조체 + 생성자에서 올리기 + 소멸자에서 거절되지 않았으면 내리기" 를 한 벌로 둔다 — 거절된 등록을 내리면 같은 이름의
     *          앞 등록을 지우므로 그 규칙을 한곳에서 지킨다. 기능은 `SW_DEFINE_STATIC_REGISTRAR` 한 줄로 등록자 형식을 만들고, 등록 매크로는 `SW_STATIC_REGISTRATION` 을 쓴다.
     *          올리는 때: 모듈 이미지의 등록자는 모듈 등록이 타입보다 먼저 붙이고 타입을 걷은 뒤 뗀다(핫 리로드는 옛 이미지를 뗀 뒤 새 이미지를 붙인다). 그 밖(실행 파일 ·
     *          링크로 함께 오른 이미지 · 실행 중 지역 등록자)은 만들 때 붙는다(`ModuleImageLoadScope`).
     *          함수는 템플릿 인자가 아니라 생성자 인자로 받는다 — 다른 DLL 이 내보낸 함수의 주소는 MSVC 에서 컴파일 때 상수가 아니다.
     *          언리얼의 콘솔 변수 자동 등록 객체(생성자 등록 · 소멸자 해제)와 compiled-in 지연 등록(`FCompiledInDefer`)을 한 형식에 둔 자리다.
     *          올리는 꼴은 둘이다. 올리기 · 내리기 함수 쌍(옛 꼴)이나, 등록을 소유하는 구독을 돌려주는 함수 하나(`SubscribeFunction`)다. 구독 꼴은 받은 구독을 들고
     *          떼거나 사라질 때 놓는다. 거절이면 빈 구독이라 "거절된 등록은 내리지 않는다" 를 따로 기억하지 않는다. 사용처가 모두 구독 꼴로 옮겨지면 옛 꼴을 지운다.
     * @tparam TItem 등록 함수가 받는 항목입니다(대개 `const XRegistration*`, 함수 포인터도 된다).
     */
    template <typename TItem>
    class StaticRegistrar : public StaticRegistrarSite
    {
    public:
        using RegisterFunction   = bool ( * )( TItem item );
        using UnregisterFunction = void ( * )( TItem item );
        /** @brief 항목을 올리고 그 등록을 소유하는 구독을 돌려주는 함수입니다. 거절이면 빈 구독입니다(`NamedEntryRegistry::subscribeEntry`). */
        using SubscribeFunction = Subscription ( * )( TItem item );

        /** @param site 등록 줄이 선 자리입니다(겹친 이름을 두 자리와 함께 알린다). 기본값이 없어 빠뜨리면 컴파일되지 않고, 등록자 형식의 생성자가 기본 인자 `SourceLocation::current()` 로 받아 넘긴다 */
        StaticRegistrar( TItem item, RegisterFunction pRegister, UnregisterFunction pUnregister, SourceLocation site )
            : StaticRegistrarSite{ toAddress( item ), site }
            , _item{ item }
            , _pRegister{ pRegister }
            , _pUnregister{ pUnregister }
            , _pSubscribe{ nullptr }
            , _subscription{}
            , _bAttached{ SW_FALSE }
        {
            if ( isDeferred() == false )
                attachNow();
        }

        /** @brief 구독 꼴입니다. @p pSubscribe 가 돌려준 구독을 들고, 떼거나 사라질 때 놓는다. @param site 위 생성자와 같다 */
        StaticRegistrar( TItem item, SubscribeFunction pSubscribe, SourceLocation site )
            : StaticRegistrarSite{ toAddress( item ), site }
            , _item{ item }
            , _pRegister{ nullptr }
            , _pUnregister{ nullptr }
            , _pSubscribe{ pSubscribe }
            , _subscription{}
            , _bAttached{ SW_FALSE }
        {
            if ( isDeferred() == false )
                attachNow();
        }

        ~StaticRegistrar() { detachNow(); }

        StaticRegistrar( const StaticRegistrar& )            = delete;
        StaticRegistrar& operator=( const StaticRegistrar& ) = delete;

        void attach( const ISubsystemLocator& /*scope*/ ) override { attachNow(); }
        void detach( const ISubsystemLocator& /*scope*/ ) override { detachNow(); }

    private:
        /** @brief 항목의 주소입니다 — 객체 포인터만(함수 포인터 항목은 찾지 않는다). */
        static const void* toAddress( TItem item )
        {
            if constexpr ( std::is_pointer_v<TItem> && std::is_object_v<std::remove_pointer_t<TItem>> )
                return static_cast<const void*>( item );
            else
                return nullptr;
        }

        void attachNow()
        {
            const ActiveRegistrationScope registrationScope{ *this };
            if ( _pSubscribe != nullptr )
            {
                _subscription.reset(); // 다시 붙일 때 앞 등록을 먼저 놓는다. 쥔 채 올리면 같은 항목이라 빈 구독을 받고, 대입이 앞 등록을 내린다
                _subscription = _pSubscribe( _item );
            }
            else
            {
                _bAttached = _pRegister( _item ) ? SW_TRUE : SW_FALSE;
            }
        }

        void detachNow()
        {
            _subscription.reset();
            if ( _bAttached == SW_FALSE )
                return;
            _bAttached = SW_FALSE;
            _pUnregister( _item );
        }

    private:
        TItem                _item;         ///< 올릴 항목
        RegisterFunction     _pRegister;    ///< 올리기 함수(모듈 등록이 떼고 다시 붙일 때도 부른다). 구독 꼴이면 nullptr
        UnregisterFunction   _pUnregister;  ///< 내리기 함수. 구독 꼴이면 nullptr
        SubscribeFunction    _pSubscribe;   ///< 구독 꼴의 올리기 함수. 옛 꼴이면 nullptr
        mutable Subscription _subscription; ///< 구독 꼴의 등록. 정적 `const` 등록자도 모듈 등록이 붙이고 뗄 때 고친다
        mutable uint8        _bAttached;    ///< 옛 꼴: 올라 있는가 — 거절됐거나 뗐으면 내리지 않는다. 정적 `const` 등록자도 모듈 등록이 붙이고 뗄 때 고친다
    };
} // namespace sw

/**
 * @brief 기능의 정적 등록자 형식 @p RegistrarType 을 정의합니다(헤더, `namespace sw` 안이나 주인 클래스 안). @p TItem 을 받아 올리고, 떼거나 사라질 때 내린다(`StaticRegistrar`).
 * @details 뒤 인자는 등록을 소유하는 구독을 돌려주는 함수 하나(`SubscribeFunction`)다. 옛 꼴인 올리기 · 내리기 함수 쌍도 받는다(사용처가 모두 옮겨지면 지운다).
 *          등록자를 만든 줄이 기본 인자로 들어와, 손으로 둔 정적 등록자(`const X::Registrar s_registrar{ &s_item };`)도 겹치면 제 자리가 로그에 나온다.
 */
#define SW_DEFINE_STATIC_REGISTRAR( RegistrarType, TItem, ... )                                           \
    struct RegistrarType final : ::sw::StaticRegistrar<TItem>                                             \
    {                                                                                                     \
        explicit RegistrarType( TItem item, ::sw::SourceLocation site = ::sw::SourceLocation::current() ) \
            : ::sw::StaticRegistrar<TItem>{ item, __VA_ARGS__, site }                                     \
        {                                                                                                 \
        }                                                                                                 \
    }

/**
 * @brief 등록 항목 하나와 그 정적 등록자(`StaticRegistrar`)를 .cpp 의 파일 범위에 둡니다. 기능의 등록 매크로가 이것 한 줄로 끝난다.
 * @param tag 정적 이름의 앞머리입니다(기능마다 달라 한 TU 에 여러 기능을 등록해도 이름이 부딪히지 않는다). @param id 등록마다 다른 식별자입니다.
 * @param RegistrationType 항목 형식, @param RegistrarType 그 등록자 형식이고, 나머지 인자는 항목의 중괄호 초기화 값입니다.
 */
#define SW_STATIC_REGISTRATION( tag, RegistrationType, RegistrarType, id, ... ) \
    static const RegistrationType sw_##tag##_##id{ __VA_ARGS__ };               \
    static const RegistrarType    sw_##tag##Registrar_##id                      \
    {                                                                           \
        &sw_##tag##_##id, ::sw::SourceLocation::current()                       \
    }
