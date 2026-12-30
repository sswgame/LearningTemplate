/**
 * @file RegistrationUtil.h
 * @brief 등록 표 · 하나만 받는 대상 · 등록 사슬이 함께 쓰는 등록 결과 · 겹침 정책 · 항목 검사 · 거절 보고입니다. 거절 문구는 레지스트리가 따로 쓰지 않는다.
 * @details 목록 본문(`RegistrationList.h`)도 등록자(`StaticAutoRegister.h`)도 읽지 않는다. 할당 없는 사슬(`RegistrationChain.h`)이 이 헤더를 쓴다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"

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
        EmptyName,      ///< 이름을 요구하는 목록(순서를 고른 `RegistrationList`)에 이름이 비었습니다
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

    /** @brief 등록 표들이 함께 쓰는 항목 검사와 거절 보고입니다. */
    struct SW_API RegistrationUtil
    {
        /**
         * @brief 거절된 등록(`DuplicateName` · `EmptyName` · `NullItem`)을 오류 로그로 남깁니다. `Added` · `AlreadyPresent` 는 아무것도 하지 않습니다.
         * @param pWhat 등록 대상의 영문 이름입니다("Debug HUD section"). 문자열 리터럴이어야 합니다.
         * @param name 거절된 항목의 이름입니다.
         * @param pExistingItem 겹친 이름이면 먼저 오른 항목입니다. 그 정적 등록 자리와 지금 등록하는 정적 등록자의 자리를 함께 찍습니다.
         * @param policy 겹친 이름일 때 할 일입니다(`Fatal` 이면 오류 줄 뒤에 멈춘다). 손으로 짠 표(번호 키 · 소유 값)도 겹침은 이것으로 알린다.
         * @details 로그 id 는 `Registration.DuplicateName` · `Registration.EmptyName` · `Registration.NullItem` 입니다. 레지스트리가 손으로 문구를 쓰지 않도록 `addOrLogError` 가 부릅니다.
         *          정적 등록자(`StaticAutoRegister`)가 올리는 중에 거절되면 정적 등록 거절로 센다(`RegistrationListBase::collectRejectedStaticRegistrations`) — 시작 단계(`App --test` · `-scenario`)가 0 이 아니면
         *          로드 오류로 멈춘다. 오류 줄 하나만 남기면 뒤의 등록이 조용히 빠져, 두 갈래가 같은 감시 값 · 단계를 더한 것이 전체 검증 중간에야 드러난다.
         */
        static void reportRejected( RegistrationResult result, const utf8* pWhat, string_view name, const void* pExistingItem = nullptr,
                                    DuplicateNamePolicy policy = DuplicateNamePolicy::Reject );

        /**
         * @brief 하나만 받는 대상에 항목을 걸고 그 걸기를 소유하는 구독을 돌려줍니다. 거절(이미 다른 항목 · null)이면 공용 오류 로그를 남기고 빈 구독입니다.
         * @details 다른 이미지(개발 도구 · 오디오 · 클라이언트)가 정적 등록자로 창구 하나를 거는 자리다. 같은 항목을 다시 걸면(`AlreadyPresent`) 로그 없이 빈 구독이다 — 먼저 받은
         *          구독이 쥔다. 겹침 줄의 이름은 대상 이름(`Subscription::Target::getName`)이다. 핫 리로드는 옛 이미지를 뗀 뒤 새 이미지를 붙이므로 겹치지 않는다.
         * @param pWhat 등록 대상의 영문 이름(문자열 리터럴)입니다.
         */
        template <typename T>
        [[nodiscard]] static Subscription bindOrLogError( Subscription::Target<T, Subscription::Capacity::Single>& target, std::add_pointer_t<T> pItem, const utf8* pWhat )
        {
            Subscription subscription = target.tryBind( pItem );
            if ( subscription.isActive() )
                return subscription;
            T* const           pExisting = target.get();
            RegistrationResult result    = RegistrationResult::DuplicateName;
            if ( pItem == nullptr )
                result = RegistrationResult::NullItem;
            else if ( pItem == pExisting )
                result = RegistrationResult::AlreadyPresent;
            const void* pExistingItem = nullptr; // 함수 항목은 정적 등록자도 주소를 적지 않는다(`StaticAutoRegister::toAddress`)
            if constexpr ( std::is_function_v<T> == false )
                pExistingItem = pExisting;
            reportRejected( result, pWhat, target.getName(), pExistingItem );
            return subscription;
        }

        /** @brief 배포에 없는 대상에 거는 `RegistrationUtil::bindOrLogError` 입니다. 늘 빈 구독이다. */
        template <typename T>
        [[nodiscard]] static Subscription bindOrLogError( Subscription::Target<build::AbsentInShipping<T>, Subscription::Capacity::Single>& /*target*/, std::add_pointer_t<T> /*pItem*/,
                                                          const utf8* /*pWhat*/ )
        {
            return {};
        }

        /**
         * @brief 개발 구성이면 반드시 걸려 있어야 하는 창구(`build::PresentInDev`)의 항목입니다. 배포 구성은 그 개발 모듈을 짓지 않아 nullptr 이다.
         * @details 개발 구성에서 비었으면 멈춘다. 개발 모듈(EngineDev 등)을 링크하지 않은 호스트가 검사를 조용히 건너뛰지 않게 한다.
         */
        template <typename T>
        [[nodiscard]] static T* getDevRequired( const Subscription::Target<T, Subscription::Capacity::Single>& target )
        {
            static_assert( std::is_same_v<build::PresentInDev<T>, T>, "declare the target with build::PresentInDev - shipping builds do not link the module that binds it" );
            T* const pItem = target.get();
            if ( pItem == nullptr )
                reportDevRegistrationMissing( target.getName() );
            return pItem;
        }
        template <typename T>
        [[nodiscard]] static constexpr T* getDevRequired( const Subscription::Target<build::AbsentInShipping<T>, Subscription::Capacity::Single>& /*target*/ )
        {
            return nullptr;
        }

        /** @brief 개발 구성에서 반드시 걸려야 하는 창구(@p pTargetName)가 비었다고 적고 멈춥니다(`RegistrationUtil::getDevRequired`). */
        [[noreturn]] static void reportDevRegistrationMissing( const utf8* pTargetName );
        /** @brief 한 빌드에 하나만 올라야 하는 등록자(@p pTypes 는 복수형 이름, 예: "audio device backends")가 둘 올랐다고 두 이름과 함께 적고 멈춥니다(`RegistrationChain::findSingle`). */
        [[noreturn]] static void reportSecondSingle( const utf8* pTypes, const utf8* pFirstName, const utf8* pSecondName );

        /**
         * @brief 목록에 올리기 전에 등록 줄 하나를 봅니다. null 이면 `NullItem`, 이름이 비면 `EmptyName`, 필수 칸이 비면 `NullItem` 으로 거절하고 사유마다 공용 로그를 남깁니다.
         * @param getName 줄의 이름을 내는 함수입니다(`const utf8*` · `string_view` · `string`).
         * @param isComplete 줄의 필수 칸(본문 함수 등)이 다 찼으면 true 를 내는 함수입니다.
         * @details 레지스트리마다 사유를 손으로 고르면 순서와 사유가 갈라지고, 로그 없이 false 만 내면 등록자가 그 줄 없이 조용히 기동한다.
         */
        template <typename T, typename TGetName, typename TIsComplete>
        [[nodiscard]] static bool validate( const T* pItem, const utf8* pWhat, TGetName&& getName, TIsComplete&& isComplete )
        {
            if ( pItem == nullptr )
            {
                reportRejected( RegistrationResult::NullItem, pWhat, string_view{} );
                return false;
            }
            const auto&       itemName = getName( *pItem ); // 값으로 짓는 이름도 이 함수 끝까지 산다
            const string_view name     = RegistrationUtil::toName( itemName );
            if ( name.empty() )
            {
                reportRejected( RegistrationResult::EmptyName, pWhat, name );
                return false;
            }
            if ( isComplete( *pItem ) == false )
            {
                reportRejected( RegistrationResult::NullItem, pWhat, name );
                return false;
            }
            return true;
        }

        /** @brief 필수 칸이 없는 표의 `RegistrationUtil::validate` 입니다(null · 빈 이름만 거절). */
        template <typename T, typename TGetName>
        [[nodiscard]] static bool validate( const T* pItem, const utf8* pWhat, TGetName&& getName )
        {
            return validate( pItem, pWhat, std::forward<TGetName>( getName ), []( const T& )
            { return true; } );
        }

        /** @brief 이름으로 찾지 않는 표의 `RegistrationUtil::validate` 입니다. null 이거나 필수 칸이 빈 줄을 `NullItem` 으로 거절합니다. */
        template <typename T, typename TIsComplete>
        [[nodiscard]] static bool validateUnnamed( const T* pItem, const utf8* pWhat, TIsComplete&& isComplete )
        {
            if ( pItem != nullptr && isComplete( *pItem ) )
                return true;
            reportRejected( RegistrationResult::NullItem, pWhat, string_view{} );
            return false;
        }

        /** @brief 필수 칸이 없는 표의 `RegistrationUtil::validateUnnamed` 입니다(null 만 거절). */
        template <typename T>
        [[nodiscard]] static bool validateUnnamed( const T* pItem, const utf8* pWhat )
        {
            return validateUnnamed( pItem, pWhat, []( const T& )
            { return true; } );
        }

        /** @brief 등록 줄이 내는 이름(`const utf8*` · `string_view` · `string`)을 거절 판정 · 로그에 쓰는 글로 바꿉니다. null 글은 빈 이름입니다. */
        static string_view toName( const utf8* pName )
        {
            return pName != nullptr ? string_view{ pName } : string_view{};
        }

        static string_view toName( string_view name )
        {
            return name;
        }
    };
} // namespace sw

/**
 * @brief 정적 등록 저장소 하나(@p TRegistry)를 함수 지역 정적으로 돌려주는 함수 @p getName 을 정의합니다(.cpp 에서 — 이미지마다 하나라 헤더에 두지 않는다).
 * @details 함수 정적이라 다른 TU · DLL 의 정적 등록자가 먼저 와도 비어 있는 채로 서고, 등록자보다 늦게 사라진다. 함수 정적 가변 변수는 이 매크로와
 *          `SW_DEFINE_SUBSCRIPTION_TARGET`(하나만 받는 대상) 으로만 둔다(린트 `code-patterns` 의 mutableStatics) — 나머지 런타임 상태 · 정책 · 신호는 엔진 · 에디터 서브시스템이 든다.
 *          클래스 안에서는 앞에 `static` 을 붙이고(`static SW_DEFINE_REGISTRY( getList, … )`), 클래스 정적 멤버의 바깥 정의로도 쓴다(`SW_DEFINE_REGISTRY( X::getEntries, … )`).
 * @param TRegistry 저장소 형식입니다: 목록 `RegistrationList<const X>`, 모듈 로더 스레드의 등록자와 런타임 조회가 겹치는 표는 `LockedRegistrationList<const X>`, 할당 없는 사슬은 `RegistrationChain<X>`.
 *                  매크로 인자에는 쉼표를 둘 수 없어, 겹침 정책을 고른 목록은 별칭으로 받는다(`using FatalList = RegistrationList<const X, DuplicateNamePolicy::Fatal>;`).
 *                  나머지 인자는 그 형식의 생성자 인자(순서 · 대소문자 · 해제 함수)입니다.
 */
#define SW_DEFINE_REGISTRY( getName, TRegistry, ... ) \
    TRegistry& getName()                              \
    {                                                 \
        static TRegistry s_registry{ __VA_ARGS__ };   \
        return s_registry;                            \
    }
