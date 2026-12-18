/**
 * @file ReflectAnnotationDesc.h
 * @brief ReflectionParser 가 소스에서 읽는 애노테이션 계약입니다 — `ReflectionMacros.h` · 생성 코드와 맞춰야 하는 매크로 철자 · 표식 · 정체 FQN 표.
 * @details clang 인자 · SDK 경로 · 컴포넌트 기반 타입은 Config/Environment/parser_config.defaults.json 에서, 설정 키 · CLI 플래그는 `ParserConfig.h` 에 있습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/ReflectionSchema/ReflectAnnotationMacros.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // parse — clang annotate 매크로
    // ------------------------------------------------------------------------------
    /** @brief clang annotate 매크로 하나입니다. annotate 머리 글은 매크로와 같은 `ReflectAnnotationMacros.h` 에서 온다. */
    struct ReflectAnnotationDesc
    {
        const utf8* _pMacroName; ///< 소스 매크로 철자(REFLECT)
        const utf8* _pPrefix;    ///< annotate("...") 머리 글(`SW_REFLECT_ANNOTATION_REFLECT`)
        const utf8* _pScope;     ///< 스코프 이름(오류 글 · `PredefinedAnnotationField.xxx` 의 Scope)
    };
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // parse — REFLECT/PROPERTY/FUNCTION 접두사·마커 (매크로 계약)
    // ------------------------------------------------------------------------------
    namespace annotation
    {
        /** @brief `k<ID>` 는 그 애노테이션의 설명자 한 벌입니다. 접두사와 매크로 철자를 따로 들고 다니지 않게 합니다. */
        inline constexpr ReflectAnnotationDesc kReflect{ "REFLECT", SW_REFLECT_ANNOTATION_REFLECT, "REFLECT" };
        inline constexpr ReflectAnnotationDesc kEnum{ "ENUM", SW_REFLECT_ANNOTATION_ENUM, "ENUM" };
        inline constexpr ReflectAnnotationDesc kEnumerator{ "ENUMERATOR", SW_REFLECT_ANNOTATION_ENUMERATOR, "ENUMERATOR" };
        inline constexpr ReflectAnnotationDesc kProperty{ "PROPERTY", SW_REFLECT_ANNOTATION_PROPERTY, "PROPERTY" };
        inline constexpr ReflectAnnotationDesc kFunction{ "FUNCTION", SW_REFLECT_ANNOTATION_FUNCTION, "FUNCTION" };
        inline constexpr ReflectAnnotationDesc kReflectContainer{ "REFLECT_CONTAINER", SW_REFLECT_ANNOTATION_REFLECT_CONTAINER, "REFLECT_CONTAINER" };

        // 설명자 칸을 가리키는 별칭이라 철자는 위 한 곳에만 있다.
        inline constexpr const utf8* kReflectMacro           = kReflect._pMacroName;
        inline constexpr const utf8* kEnumMacro              = kEnum._pMacroName;
        inline constexpr const utf8* kPropertyMacro          = kProperty._pMacroName;
        inline constexpr const utf8* kFunctionMacro          = kFunction._pMacroName;
        inline constexpr const utf8* kReflectContainerMacro  = kReflectContainer._pMacroName;
        inline constexpr const utf8* kEnumeratorPrefix       = kEnumerator._pPrefix;
        inline constexpr const utf8* kPropertyPrefix         = kProperty._pPrefix;
        inline constexpr const utf8* kFunctionPrefix         = kFunction._pPrefix;
        inline constexpr const utf8* kReflectContainerPrefix = kReflectContainer._pPrefix;

        /**
         * @brief 넷 역할 필드의 정규 이름입니다.
         * @details `FUNCTION( Server )` 는 키가 아니라 역할 이름을 적습니다(토큰 자체가 값).
         *          그래서 적용할 때는 이 이름의 필드에 역할 이름을 값으로 넘깁니다.
         */
        inline constexpr const utf8* kNetRoleField = "NetRole";

        inline constexpr const utf8* kReflectBodyMacro = "REFLECT_BODY";
        /** @brief `REFLECT_BODY()` 표식 함수의 annotate 글 전체입니다. 머리 글로 견주지 않고 같은지로 본다. */
        inline constexpr const utf8* kReflectBodyAnnotation = SW_REFLECT_ANNOTATION_REFLECT_BODY;
        inline constexpr const utf8* kReflectBodyMarkerFn   = "__sw_reflect_body";
        /** @brief `REFLECT_INTERFACE( I, _port )` 의 애노테이션 머리와 표식 함수 이름 머리입니다(`ReflectionMacros.h`). */
        inline constexpr const utf8* kReflectInterfacePrefix   = SW_REFLECT_ANNOTATION_REFLECT_INTERFACE;
        inline constexpr const utf8* kReflectInterfaceMarkerFn = "__sw_reflect_interface_";
        inline constexpr const utf8* kCtorLookupName           = "$ctor";
        inline constexpr const utf8* kVoidTypeName             = "void";
        inline constexpr const utf8* kDefaultMethodCategory    = "General";
        inline constexpr const utf8* kConstructorCategory      = "Constructor";
        /** @brief 끝에 오면 개수 표식으로 보는 열거자 이름입니다(`ENUM( Count = … )` 을 적지 않아도 된다). */
        inline constexpr const utf8* kCountEnumerator = "Count";

        /**
         * @brief 서버 버스 본문 타입의 표식 멤버(`static constexpr uint32 kBusVersion`)입니다(`ServerBusTopic.h` 의 `HasServerBusVersion`).
         * @details 이 멤버가 있는 `REFLECT` 타입은 다른 모듈의 `ServerBusTopic<T>` 가 `T::StaticType()` 을 부르므로 모듈 내보내기 매크로가 있어야 합니다.
         */
        inline constexpr const utf8* kBusVersionMember = "kBusVersion";

        /**
         * @brief 리플렉션 이벤트가 되는 필드 타입입니다 — `PROPERTY()` 가 붙은 멀티캐스트 델리게이트는 값이 아니라 이벤트로 수집합니다.
         * @details 판정은 형식의 정체(`typeidentity::kMulticastDelegate`)로, 인자 이름은 소스 토큰의 템플릿 이름(`kEventTemplateLeaf`)부터 읽습니다.
         */
        inline constexpr const utf8* kEventTemplateLeaf = "MulticastDelegate";

        /** @brief 읽기 검사 함수(`ReadValidate = fn`)의 인자 타입 — 정규 이름(`sw::` 와 참조를 벗긴 것)입니다. */
        inline constexpr const utf8* kValidationContextTypeName = "ValidationContext";

        /**
         * @brief 지운 키 `Validate`(REFLECT · PROPERTY)의 철자입니다. 에디터 데이터 검증은 개발 모듈의 `DataValidator` 등록이 맡는다.
         * @details 적으면 모르는 토큰 오류에 등록 길을 함께 적는다(`AnnotationLookup::reportUnknownTokens`). FUNCTION 의 `Validate`(원격 호출 검사)는 그대로 키다.
         */
        inline constexpr const utf8* kRemovedValidateKey = "Validate";

        /** @brief C 고정 배열(`T _arr[N]`)이 타는 `ReflectBuiltins.xxx` CONTAINER 줄의 이름입니다 — 래퍼 줄기 · 종류 · 역할은 그 줄이 정한다(`std::array` 와 같다). */
        inline constexpr const utf8* kFixedArrayTypeName = "array";

        /**
         * @brief 인자가 이 키 하나뿐인 `PROPERTY` 는 상태 선언이고 리플렉션 칸을 만들지 않습니다(`MemberCollector::recordField`).
         * @details 선언이 필요한 값 멤버에는 반사 표에 없는 형식(리소스 · atomic · 여러 비트 필드)도 있어 칸으로 만들 수 없다. 칸으로 읽히는 `Transient` 값은 쓰임을 적은 키
         *          (`ReadOnly` · `Watch` · `Interp` …)를 함께 적는다.
         */
        inline constexpr const utf8* kTransientKey   = "Transient";
        inline constexpr const utf8* kCustomStateKey = "CustomState";
        /** @brief `PROPERTY( CustomState )` 멤버를 싣는 손 직렬화 메서드 이름입니다(컴포넌트 · 값 형식의 `serializeState`, 게임 모드 디렉터의 `serializeGameState`). */
        inline constexpr const utf8* kSerializeStateMethod     = "serializeState";
        inline constexpr const utf8* kSerializeGameStateMethod = "serializeGameState";
        /**
         * @brief 남는 비트를 뜻하는 속성 철자입니다(`[[maybe_unused]]` · `__attribute__( ( unused ) )`). 이 속성이 붙은 비트 필드는 값이 없어 상태 선언을 묻지 않는다.
         * @details libclang 은 이 속성을 종류로 드러내지 않고(`CXCursor_UnexposedAttr`) 속성 범위의 토큰으로만 보인다. 멤버 이름(`_reserved`)으로 가르면 그 이름의 값 멤버가 조용히 빠진다.
         */
        inline constexpr const utf8* kArrUnusedAttribute[] = { "maybe_unused", "unused" };
    } // namespace annotation

    /**
     * @brief 생성기가 정체로 가르는 형식의 FQN 표입니다 — 형식 철자(`find( "AssetRef<" )`)가 아니라 clang 이 준 선언의 FQN(템플릿이면 기본 템플릿)과 견준다(`CursorReader::getTypeIdentity`).
     * @details 철자로 가르면 별칭 · 이름공간 생략 · 템플릿 인자 안의 같은 낱말에 속는다. 인라인 이름공간(`std::__1` · `std::__cxx11`)은 FQN 에 넣지 않는다.
     */
    namespace typeidentity
    {
        inline constexpr const utf8* kAssetRef             = "sw::AssetRef";
        inline constexpr const utf8* kDataPath             = "sw::DataPath";
        inline constexpr const utf8* kCatalogKey           = "sw::CatalogKey";
        inline constexpr const utf8* kTypedComponentHandle = "sw::TComponentHandle";
        inline constexpr const utf8* kComponentHandle      = "sw::ComponentHandle";
        inline constexpr const utf8* kDynamicBitset        = "sw::DynamicBitset";
        inline constexpr const utf8* kEnumArray            = "sw::EnumArray";
        /** @brief 시각 템플릿입니다 — 컨테이너 원소는 clang 이 별칭(`UnixMilliseconds`)을 벗긴 철자로 주므로 이름이 아니라 정체로 가른다. */
        inline constexpr const utf8* kTimePoint = "sw::TimePoint";
        /** @brief 남은 시간 템플릿입니다. `Countdown` 은 별칭이라 원소 자리에서는 철자가 벗겨져 정체로 가른다. */
        inline constexpr const utf8* kCountdown = "sw::CountdownT";
        /** @brief 시간 길이입니다(int64 나노초 하나). 칸은 `PROPERTY( Units = … )` 를 반드시 적는다. */
        inline constexpr const utf8* kDuration          = "sw::Duration";
        inline constexpr const utf8* kMulticastDelegate = "sw::MulticastDelegateImpl";
        /** @brief 구독 출처의 닫기 래퍼입니다 — 정체는 그 템플릿 인자(구현)로 읽는다(`CursorReader::getTypeIdentity`). */
        inline constexpr const utf8* kSubscriptionSourceWrapper = "sw::SubscriptionSourceOf";
        /** @brief 글(문자 원소가 `char`)로 싣는 문자열 템플릿입니다(`sw::string` 은 자체 클래스). */
        inline constexpr const utf8* kArrStringTemplate[] = { "sw::basic_string", "std::basic_string" };
        /** @brief 글 뷰 템플릿입니다. 인자로는 글로 담아 가리키고(`ReflectTypeOpsOf<string_view>`), 반환으로는 막는다. */
        inline constexpr const utf8* kStringView = "std::basic_string_view";
        /** @brief 결과 템플릿입니다. 오류 형식이 `kAbsent` 면 `optional<T>` 이다(`Core/Base/expected.h` 의 별칭) — 반환 자리에서 별칭이 벗겨져 정체로 가른다. */
        inline constexpr const utf8* kExpected = "sw::expected";
        inline constexpr const utf8* kAbsent   = "sw::Absent";
        /**
         * @brief 반사 인자로 만들 수 없는 형식입니다(글 · 네트워크 값으로 지을 수 없는 호출 대상). 기본값이 있으면 반사 인자 목록에서 빠지고
         *        호출기가 C++ 기본값을 쓴다(`MemberCollectorInternal::fillParameters`). 없으면 생성 오류다.
         */
        inline constexpr const utf8* kArrNonArgumentType[] = { "sw::Delegate", "sw::MulticastDelegateImpl" };
        /** @brief 가변 길이 시퀀스로 싣는 템플릿입니다. */
        inline constexpr const utf8* kArrVectorTemplate[] = { "sw::vector", "std::vector" };
        /** @brief 고정 길이 시퀀스로 싣는 템플릿입니다. */
        inline constexpr const utf8* kArrArrayTemplate[] = { "sw::array", "std::array" };
        /**
         * @brief 이름 · 경로 칸 형식입니다(글 형식 `kArrStringTemplate` 과 함께) — 다른 데이터를 가리키는 칸이라 C++ 문자열 기본값이 엔진이 정한 기본값인지 묻는다
         *        (`PROPERTY( DefaultName )` · `Required`). 이것들의 `vector` 도 같다.
         */
        inline constexpr const utf8* kArrNameFieldType[] = { "sw::basic_hashed_string", "sw::DataPath", "sw::AssetID", "sw::TagID", "sw::FlagName", "sw::AssetRef" };
        /**
         * @brief 값이 아니라 구독 · 연결 · 공유 에셋 · 잠금인 형식입니다 — 싣고 되살릴 값이 없어 상태 선언(`PROPERTY( Transient )` · `PROPERTY( CustomState )`)을 묻지 않는다
         *        (포인터 · 참조 · const 값 · `shared_ptr<const T>` 도 같다, `MemberCollectorValidationInternal::hasStateValue`).
         */
        inline constexpr const utf8* kArrNonStateType[] = { "sw::Subscription", "sw::SubscriptionListImpl", "sw::Delegate", "sw::MulticastDelegateImpl",
                                                            "sw::DelegateSlotImpl", "sw::SharedAssetRef", "sw::SharedAssetBinding", "sw::AssetHandle", "sw::BoundAssetRef", "sw::AssetReloadWatch",
                                                            "sw::ConsumerLease", "sw::DevCounter", "sw::IdentityToken", "sw::ThreadRole", "sw::mutex", "std::weak_ptr" };
        /** @brief 나눠 쥐는 포인터 템플릿입니다(인자가 const 면 바꿀 수 없는 공유 데이터라 상태가 아니다). */
        inline constexpr const utf8* kArrSharedPointerTemplate[] = { "std::shared_ptr" };
    } // namespace typeidentity

    // ------------------------------------------------------------------------------
    // parse — 소스 키워드 스캔
    // ------------------------------------------------------------------------------
    inline static constexpr const utf8* kSourceKeywordScan[] = {
        annotation::kReflectMacro,
        annotation::kPropertyMacro,
        annotation::kFunctionMacro,
        annotation::kEnumMacro,
    };

} // namespace sw
