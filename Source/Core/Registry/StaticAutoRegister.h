/**
 * @file StaticAutoRegister.h
 * @brief 정적 등록자(`StaticAutoRegister`)와 목록 형식의 앞선 선언입니다. 등록 결과 · 겹침 정책 · 거절 로그는 `RegistrationUtil.h` 다.
 * @details 등록자 형식을 정의하는 헤더(`SW_DEFINE_STATIC_AUTO_REGISTER` · `SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER`)가 목록 본문(`RegistrationList.h`, 천 줄 넘는 템플릿)을
 *          읽지 않게 떼어 둔 것이다. 목록을 만지는 곳(등록 · 찾기 TU, `getEntries()` 를 인라인으로 부르는 헤더)은 `RegistrationList.h` 를 직접 include 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/IntrusiveList.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Registry/ModuleObjectAutoRegister.h"
#include "Core/Registry/RegistrationUtil.h"

#include <type_traits>
#include <utility>

namespace sw
{
    // 목록 형식의 앞선 선언이다. 기본 인자는 여기 한 곳에만 둔다(정의는 `RegistrationList.h`).
    template <typename T, DuplicateNamePolicy kDuplicatePolicy = DuplicateNamePolicy::Reject>
    class RegistrationList;
    template <typename T, DuplicateNamePolicy kDuplicatePolicy = DuplicateNamePolicy::Reject>
    class LockedRegistrationList;

    /**
     * @class StaticAutoRegisterSite
     * @brief 정적 등록자(`StaticAutoRegister`)의 자리(파일 · 줄)와 살아 있는 등록자 사슬입니다 — 겹친 이름을 알릴 때 먼저 오른 등록과 지금 등록의 자리를 함께 찾는다.
     * @details 노드는 등록자 자신이라 할당이 없고, 사슬 머리 · 잠금은 상수 초기화다(다른 TU · DLL 의 정적 초기화 · 모듈 언로드 중에도 안전하다 — `RegistrationListBase` 와 같은 모양).
     *          "올리는 중" 자리는 스레드마다다 — 정적 초기화와 모듈 등록은 이미지를 올리는 스레드에서 돈다.
     *          모듈 이미지를 올리는 동안(`ScopedModuleLibraryLoad`) 만든 등록자는 모듈 객체 사슬에 달려 모듈 등록이 붙이고 뗀다(`AttachStage::BeforeTypes`).
     */
    class SW_API StaticAutoRegisterSite : public ModuleObjectAutoRegister // NOLINT(cppcoreguidelines-virtual-class-destructor): 기반과 같다 — 파생(`StaticAutoRegister`)이 public 소멸자로 다시 기반이 된다
    {
    public:
        StaticAutoRegisterSite( const StaticAutoRegisterSite& )            = delete;
        StaticAutoRegisterSite& operator=( const StaticAutoRegisterSite& ) = delete;

        /** @brief 이 스레드가 지금 올리는 중인 정적 등록자의 자리입니다. 올리는 중이 아니면(실행 중 손으로 부른 등록) 빈 값입니다. */
        [[nodiscard]] static optional<source_location> findActiveRegistrationSite();
        /** @brief 항목 @p pItem 을 올린 살아 있는 정적 등록자의 자리입니다(사본). 없으면 빈 값입니다. */
        [[nodiscard]] static optional<source_location> findSiteOf( const void* pItem );

        AttachStage getAttachStage() const override { return AttachStage::BeforeTypes; }

    protected:
        /**
         * @brief 살아 있는 정적 등록자 사슬에 오릅니다. 모듈 이미지를 올리는 중이면 모듈 객체 사슬에도 단다.
         * @details 정적 등록자 생성자 사슬(`StaticAutoRegister` · 등록 매크로가 만드는 형식)은 모두 `noexcept` 다. 정적 초기화 중에는 예외를 잡을 곳이 없고, 던질 수 있는 길은
         *          메모리 부족(`bad_alloc`)뿐이라 던지면 종료하는 것이 계약이다(`bugprone-throwing-static-initialization`). 파싱 · 파일 읽기는 이 사슬에 두지 않는다.
         */
        StaticAutoRegisterSite( const void* pItem, source_location site ) noexcept;
        ~StaticAutoRegisterSite() override;
        /**
         * @brief 이 스레드의 "올리는 중" 자리가 되고 앞 자리(없으면 nullptr)를 돌려줍니다. 파생이 등록 함수를 부르기 전에 부르고, 끝나면 `endRegistration` 으로 되돌린다.
         * @details 등록 함수 안에서 다른 정적 등록자가 오르면(중첩) 안쪽이 끝난 뒤에도 바깥 자리가 남아야 겹친 이름 보고가 바깥 등록의 자리를 적는다.
         */
        [[nodiscard]] const StaticAutoRegisterSite* beginRegistration() const;
        /** @brief "올리는 중" 자리를 @p pPrevious 로 되돌립니다. */
        static void endRegistration( const StaticAutoRegisterSite* pPrevious );
        /** @brief 모듈 등록이 붙일 등록자인가입니다. 아니면 파생이 만들 때 붙는다. */
        bool isDeferred() const { return _attachTiming == AttachTiming::Deferred; }

    private:
        StaticAutoRegisterSite( const void* pItem, source_location site, AttachTiming attachTiming ) noexcept;

    private:
        const void*                                         _pItem; ///< 올린 항목의 주소(함수 포인터 항목이면 nullptr — 찾지 않는다)
        source_location                                     _site;
        mutable IntrusiveList<StaticAutoRegisterSite>::Link _link{ this }; ///< 사슬 자리 — 정적 `const` 등록자도 이웃이 오르내릴 때 고친다
        AttachTiming                                        _attachTiming; ///< 만들 때 모듈 이미지를 올리는 중이었는가
    };

    /**
     * @class StaticAutoRegister
     * @brief 정적 등록자의 공통 틀입니다. 구독 함수로 올리고 받은 구독을 들며, 떼거나 사라질 때(모듈 등록 해제 · 모듈 언로드 · 프로세스 끝) 그 구독을 놓습니다.
     * @details 등록은 구독이 소유한다. 거절이면 빈 구독이라 "거절된 등록은 내리지 않는다(같은 이름의 앞 등록을 지운다)" 를 깃발로 따로 기억하지 않는다.
     *          올리기 · 내리기 함수 쌍은 받지 않는다. 그 꼴은 이미 오른 줄을 true 로 돌려, 둘째 등록자가 사라질 때 첫째의 줄을 뺐다. 기능은 `SW_DEFINE_STATIC_AUTO_REGISTER`
     *          한 줄로 등록자 형식을 만들고, 등록 매크로는 `SW_STATIC_REGISTRATION` 을 쓴다.
     *          올리는 때: 모듈 이미지의 등록자는 모듈 등록이 타입보다 먼저 붙이고 타입을 걷은 뒤 뗀다(핫 리로드는 옛 이미지를 뗀 뒤 새 이미지를 붙인다). 그 밖(실행 파일 ·
     *          링크로 함께 오른 이미지 · 실행 중 지역 등록자)은 만들 때 붙는다(`ScopedModuleLibraryLoad`).
     *          함수는 템플릿 인자가 아니라 생성자 인자로 받는다. 다른 DLL 이 내보낸 함수의 주소는 MSVC 에서 컴파일 때 상수가 아니다.
     *          언리얼의 콘솔 변수 자동 등록 객체(생성자 등록 · 소멸자 해제)와 compiled-in 지연 등록(`FCompiledInDefer`)을 한 형식에 둔 자리다.
     * @tparam TItem 구독 함수가 받는 항목입니다(대개 `const XRegistration*`, 함수 포인터도 된다).
     */
    template <typename TItem>
    class StaticAutoRegister : public StaticAutoRegisterSite
    {
    public:
        /** @brief 항목을 올리고 그 등록을 소유하는 구독을 돌려주는 함수입니다. 거절이면 빈 구독입니다(`NamedEntryRegistry::subscribeEntry`). */
        using SubscribeFunction = Subscription ( * )( TItem item );

        /** @param site 등록 줄이 선 자리입니다(겹친 이름을 두 자리와 함께 알린다). 기본값이 없어 빠뜨리면 컴파일되지 않고, 등록자 형식의 생성자가 기본 인자 `source_location::current()` 로 받아 넘긴다 */
        StaticAutoRegister( TItem item, SubscribeFunction pSubscribe, source_location site ) noexcept
            : StaticAutoRegisterSite{ toAddress( item ), site }
            , _item{ item }
            , _pSubscribe{ pSubscribe }
            , _subscription{}
        {
            if ( isDeferred() == false )
                attachNow();
        }

        ~StaticAutoRegister() override { detachNow(); }

        StaticAutoRegister( const StaticAutoRegister& )            = delete;
        StaticAutoRegister& operator=( const StaticAutoRegister& ) = delete;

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
            const StaticAutoRegisterSite* const pPreviousSite = beginRegistration();
            const ScopeExit                     restoreSite{ [pPreviousSite]
            { endRegistration( pPreviousSite ); } };
            _subscription.reset(); // 다시 붙일 때 앞 등록을 먼저 놓는다. 쥔 채 올리면 같은 항목이라 빈 구독을 받고, 대입이 앞 등록을 내린다
            _subscription = _pSubscribe( _item );
        }

        void detachNow() { _subscription.reset(); }

    private:
        TItem                _item;         ///< 올릴 항목
        SubscribeFunction    _pSubscribe;   ///< 올리기 함수(모듈 등록이 떼고 다시 붙일 때도 부른다)
        mutable Subscription _subscription; ///< 등록. 정적 `const` 등록자도 모듈 등록이 붙이고 뗄 때 고친다
    };
} // namespace sw

/**
 * @brief 기능의 정적 등록자 형식 @p AutoRegisterType 을 정의합니다(헤더, `namespace sw` 안이나 주인 클래스 안). @p TItem 을 받아 올리고, 떼거나 사라질 때 내린다(`StaticAutoRegister`).
 * @details @p pSubscribe 는 등록을 소유하는 구독을 돌려주는 함수(`StaticAutoRegister::SubscribeFunction`)다. 인자가 하나라 올리기 · 내리기 함수 쌍은 컴파일되지 않는다.
 *          등록자를 만든 줄이 기본 인자로 들어와, 손으로 둔 정적 등록자(`const X::AutoRegister s_autoRegister{ &s_item };`)도 겹치면 제 자리가 로그에 나온다.
 */
#define SW_DEFINE_STATIC_AUTO_REGISTER( AutoRegisterType, TItem, pSubscribe )                                           \
    struct AutoRegisterType final : ::sw::StaticAutoRegister<TItem>                                                     \
    {                                                                                                                   \
        explicit AutoRegisterType( TItem item, ::sw::source_location site = ::sw::source_location::current() ) noexcept \
            : ::sw::StaticAutoRegister<TItem>{ item, pSubscribe, site }                                                 \
        {                                                                                                               \
        }                                                                                                               \
    }

/**
 * @brief 등록 항목 하나와 그 정적 등록자(`StaticAutoRegister`)를 .cpp 의 파일 범위에 둡니다. 기능의 등록 매크로가 이것 한 줄로 끝난다.
 * @param tag 정적 이름의 앞머리입니다(기능마다 달라 한 TU 에 여러 기능을 등록해도 이름이 부딪히지 않는다). @param id 등록마다 다른 식별자입니다.
 * @param RegistrationType 항목 형식, @param AutoRegisterType 그 등록자 형식이고, 나머지 인자는 항목의 중괄호 초기화 값입니다.
 * @details 등록자는 항목 주소 하나로 만든다. 정적 등록자(`SW_DEFINE_STATIC_AUTO_REGISTER` · `SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER`)는 기본 인자로 이 줄의 자리를 받고,
 *          모듈 범위 등록자(`ModuleEntryAutoRegister` — 개발 명령 · HUD 섹션 · 기능)는 자리를 받지 않는다. 등록자는 `const` 라 붙이고 뗄 때 고치는 칸은 `mutable` 이다.
 */
#define SW_STATIC_REGISTRATION( tag, RegistrationType, AutoRegisterType, id, ... ) \
    static const RegistrationType sw_##tag##_##id{ __VA_ARGS__ };                  \
    static const AutoRegisterType sw_##tag##AutoRegister_##id                      \
    {                                                                              \
        &sw_##tag##_##id                                                           \
    }
