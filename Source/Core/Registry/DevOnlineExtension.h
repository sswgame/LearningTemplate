/**
 * @file DevOnlineExtension.h
 * @brief 네트워크 · 온라인 기반과 키트의 개발 대체물(평문 공개 게임 포트 허용 · 개발 인증서 · 개발 티켓 키 · 가벼운 해시 · 테스트 계정 · 가짜 제공자)을 꽂는 확장점입니다.
 * @details - 확장점은 기능이 자기 `.cpp` 에 정의하고(`SW_DEFINE_DEV_ONLINE_EXTENSION`), 값은 정적 등록자로 올린다(`SW_REGISTER_DEV_ONLINE_EXTENSION`).
 *            배포 구성은 등록하지 않고 값을 `[[maybe_unused]]` 로만 붙잡는다. 값이 상수 · 정책(허용 값 · 개발 키)뿐이면 그 `.cpp` 에서 등록한다.
 *            가짜 · 테스트 구현 클래스를 만드는 공장은 배포가 짓는 `.cpp` 에 두지 않는다 — 개발 기능 DLL(`Source/Dev/Features/<영역>/Server`)이 그 클래스와 함께 `SW_REGISTER_DEV_ONLINE_EXTENSION` 으로 걸어
 *            배포 오브젝트에 가짜 심볼이 없다(경제 · 라이브 운영 키트). 확장점이 비면 키트가 기동을 거절한다.
 *            개발 키 · 가벼운 해시 값도 개발 기능 DLL(`DevFeature_Server_Account`)이 걸어 배포 바이너리에 개발 키 바이트가 없다.
 *          - 쓰는 쪽은 `getOrError` 로 값을 받는다. 비었으면(배포 · DevOnline 단위가 없는 구성) 까닭을 적고 nullptr — 폴백 없이 기동 오류로 멈춘다.
 *            제공자 종류처럼 설정이 고른 값으로 갈리는 쪽은 `find` 로 받는다(비면 그 종류는 없는 종류라 기존 "모르는 종류" 오류가 막는다).
 *          - 확장점과 등록자는 같은 모듈(DLL)에 있다 — 모듈을 내리면 둘이 함께 사라지고, 등록자 소멸이 칸을 비운다(핫 리로드 · 언로드).
 *          - 칸은 상수 초기화(constexpr 생성자)라 정적 초기화 순서와 무관하고, 정적 초기화(등록자) 뒤에는 읽기만 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/StaticAutoRegister.h"

namespace sw
{
    /**
     * @struct DevOnlineExtension
     * @brief 개발 대체물 하나의 칸(`TValue::getDevOnline()` — 하나만 받는 `Subscription::Target`)을 읽고 거는 창구입니다. 파일 머리말 참고.
     * @details 칸은 공통 틀(`SW_DEFINE_SUBSCRIPTION_TARGET`)이라 다른 TU 의 등록자가 먼저 와도 서 있고, 등록자가 내려가며 뗀다. 예전에는 값 타입마다 클래스 정적 칸을 두었다.
     * @tparam TValue `SW_DECLARE_DEV_ONLINE_EXTENSION( TValue );` 로 칸을 선언한 값 타입입니다.
     */
    template <typename TValue>
    struct DevOnlineExtension
    {
        /**
         * @struct FakeProviderType
         * @brief 제공자 파일(`type`)에서 고르는 가짜 제공자 하나의 종류 이름과 공장입니다(경제 영수증 검증기 · 라이브 운영 푸시 제공자). 개발 기능 DLL 이 확장점 값의 `_fake` 로 올립니다.
         * @tparam TProduct 공장이 만드는 제공자 인터페이스입니다.
         */
        template <typename TProduct>
        struct FakeProviderType
        {
            using CreateFunction = unique_ptr<TProduct> ( * )();

            const utf8*    _pType{ nullptr };   ///< 제공자 파일 항목의 `type` 로 쓰는 가짜 제공자 이름("fake")
            CreateFunction _pCreate{ nullptr }; ///< 그 종류 항목마다 올리는 가짜 제공자를 만든다
        };

        /** @brief 등록된 값입니다. 없으면(배포 · DevOnline 단위가 없는 구성) 대상이 개발 옵션 이름인 오류입니다. */
        [[nodiscard]] static expected<const TValue*> getOrError()
        {
            const auto&         target = TValue::getDevOnline(); // 배포는 이름만 든 빈 대상이다
            const TValue* const pValue = target.get();
            if ( pValue != nullptr )
                return pValue;
            return unexpected( Error{ Error::Type::Unsupported, "a development option - this build registers no development substitutes (Shipping)", target.getName() } );
        }
        /** @brief 등록된 값입니다. 없으면(배포 · 개발 기능 DLL 이 없는 구성) nullptr 입니다. */
        [[nodiscard]] static const TValue* find() { return TValue::getDevOnline().get(); }
        /** @brief 값이 등록되었는가 — 개발 전용 값이 들어와도 되는 구성인지 묻는 쪽(배포가 거절할 개발 제공자 검사)이 씁니다. */
        static bool isRegistered() { return find() != nullptr; }
        /**
         * @brief @p type 가 개발 기능 DLL 이 올린 가짜 종류(`TValue::_fake`, `FakeProviderType`)이면 그 종류이고, 아니면 nullptr 입니다.
         * @details 배포는 DLL 이 없어 늘 nullptr 이라 그 종류는 호출자의 "모르는 종류" 오류가 된다. `_fake` 가 없는 값 타입은 부르지 않는다(반환형 추론이라 부를 때만 맞춰 본다).
         */
        [[nodiscard]] static const auto* findFakeType( string_view type )
        {
            const TValue* const pValue    = find();
            const bool          bFakeType = pValue != nullptr && pValue->_fake._pType != nullptr && type == pValue->_fake._pType;
            return bFakeType ? &pValue->_fake : nullptr;
        }
        /** @brief 값을 걸고 그 걸기를 소유하는 구독을 돌려줍니다(정적 등록자가 든다). 이미 다른 값이 걸려 있으면 공용 거절 로그를 남기고 빈 구독입니다. */
        [[nodiscard]] static Subscription subscribe( const TValue* pValue ) { return RegistrationUtil::bindOrLogError( TValue::getDevOnline(), pValue, "Dev online option" ); }
    };
} // namespace sw

/** @brief 값 타입 @p Type 의 클래스 본문에서 확장점 칸 `getDevOnline()` 을 선언합니다. 배포는 이름만 든 빈 대상입니다. */
#define SW_DECLARE_DEV_ONLINE_EXTENSION( Type ) static ::sw::Subscription::Target<::sw::build::PresentInDev<const Type>, ::sw::Subscription::Capacity::Single>& getDevOnline() noexcept

/**
 * @brief 값 타입 @p Type 의 확장점 칸 `Type::getDevOnline()` 을 정의합니다. 그 타입을 쓰는 기능의 `.cpp`(배포도 짓는 파일)의 `namespace sw` 안에서 한 번 씁니다.
 * @details @p Type 은 `SW_DECLARE_DEV_ONLINE_EXTENSION( Type );` 로 선언한다.
 * @param OptionName 오류 글 · 칸 이름에 나오는 개발 옵션 이름(문자열 리터럴)
 */
#define SW_DEFINE_DEV_ONLINE_EXTENSION( Type, OptionName ) SW_DEFINE_SUBSCRIPTION_TARGET( Type::getDevOnline, ::sw::build::PresentInDev<const Type>, OptionName )

/**
 * @brief 값 @p Value(정적 객체)를 `Type::getDevOnline()` 에 겁니다. `namespace sw` 안, 익명 네임스페이스 밖에서 한 번 씁니다. 배포 구성은 걸지 않는다(머리말).
 *        값이 개발 전용 클래스를 만드는 공장이면 배포가 짓지 않는 개발 기능 DLL 에서만 쓴다.
 */
#if defined( SW_SHIPPING )
    #define SW_REGISTER_DEV_ONLINE_EXTENSION( Type, Value ) [[maybe_unused]] static constexpr const Type* s_devOnlineShippingUnused##Type = &( Value )
#else
    #define SW_REGISTER_DEV_ONLINE_EXTENSION( Type, Value )                                                          \
        const ::sw::SubscribeAutoRegister<::sw::DevOnlineExtension<Type>, const Type*> s_devOnlineAutoRegister##Type \
        {                                                                                                            \
            &( Value )                                                                                               \
        }
#endif
