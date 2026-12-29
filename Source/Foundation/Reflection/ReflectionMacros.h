/**
 * @file ReflectionMacros.h
 * @brief 도메인에 의존하지 않는 리플렉션 어노테이션입니다(Component / GameObject 를 모릅니다).
 * @details
 * 사용 패턴 요약:
 *   - 일반 타입: REFLECT() + PROPERTY() / FUNCTION()
 *   - 이름 변경 창구: REFLECT(Alias=…) · ENUM(Alias=…) / ENUM(ValueAlias="Old:New, …") / ENUM(Removed="Old:Replacement") / PROPERTY(Alias="hp, HitPoints")
 *     실제 게임 데이터가 생긴 뒤 이름을 바꾸거나 지울 때만 씁니다. 그 전에는 이름을 바꾸고 데이터를 새 이름으로 다시 씁니다(엔진 · 게임 코드에 별칭이 없습니다).
 *     옛 이름은 읽기 호환용이라 스키마 결합형 스키마 해시에 들어가지 않고, 선언 없이 지우거나 바꾼 이름은 읽기가 실패합니다.
 *   - 열거자 표시 메타: `Red ENUMERATOR( DisplayName = "빨강", Tooltip = "…", Hidden ),` (언리얼 UMETA)
 *   - ENUM(Flags): 비트 연산자를 켭니다. ENUM(Invalid=…, Count=…): getEnumName 의 센티널. 끝 열거자 `Count` 는 적지 않아도 Count 센티널이다
 *   - 직접 만든 컨테이너: 타입에 REFLECT_CONTAINER(...) 한 번 → 필드는 PROPERTY() 만
 *   - StaticType 필요: REFLECT_BODY()
 *   - 기반이 virtual getTypeInfo() 를 둔 파생(위젯 · 화면 · 뷰모델 · 어빌리티): REFLECT_BODY( Override )
 *   - `REFLECT( DevReflect )` 형식의 몸통: REFLECT_BODY( DevReflect ). 옵션은 새 매크로가 아니라 괄호 안 지정자다
 *   - 인터페이스 내보내기: `PROPERTY( Interface = I ) XxxPort<주인> _port{ *this };`
 *   - std:: / int32 등: ReflectBuiltins.xxx (TypeInfo 는 ReflectBuiltins.gen.cpp)
 *   - 엔진 컴포넌트: REFLECT_BODY() (Component 를 상속하면 팩토리가 자동 등록됩니다)
 *   - 상태 선언: 컴포넌트와 상태 칸(RuntimeState · SaveGame)을 가진 형식의 값 멤버는 모두 PROPERTY 를 적습니다. 리플렉션 칸이 아닌 멤버는
 *     PROPERTY( NoSave )(싣지 않는다) · PROPERTY( CustomSave )(주인의 손 직렬화가 싣는다)이고, 새 표지 매크로를 더하지 않습니다(새 뜻은 PROPERTY 의 키로).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/ReflectionSchema/ReflectAnnotationMacros.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/TypeLookupCache.h"

namespace sw
{
    struct TypeInfo;
    /**
     * @brief 리플렉트 형식의 숨은 멤버에 닿는 엔진 쪽 통로입니다. `REFLECT_BODY()` 가 이 템플릿을 통째로 친구로 연다.
     * @details 쓰는 쪽이 태그마다 특수화한다 — 일괄 틱(`TickAccessTag`, `TickBatchRegistrySubsystem.h`).
     *          서브시스템이 늘어도 REFLECT_BODY 의 친구 줄이 늘지 않는다(boost.serialization · cereal 의 `access` 와 같은 꼴). 특수화는 한정 이름 호출
     *          (`comp.T::onTick( … )`)로 비가상 호출을 그대로 둔다 — 멤버 포인터로 넘기면 가상 디스패치가 된다.
     */
    template <typename TTag>
    struct ReflectAccess;

    /**
     * @brief 인터페이스 포트가 드는 주인 포인터입니다. 복사할 수 없어 포트와 주인도 복사 · 이동되지 않는다 — 사본의 포트가 옛 객체를 가리키는 꼴을 쓸 수 없다.
     * @details 포트 템플릿(`HealthSourcePort<TOwner>` …)은 인터페이스를 기반으로, 이것을 멤버로 든다. const 함수 안에서는 주인도 const 다.
     */
    template <typename TOwner>
    class InterfacePortOwner
    {
    public:
        explicit InterfacePortOwner( TOwner& owner ) noexcept
            : _pOwner{ &owner }
        {
        }
        InterfacePortOwner( const InterfacePortOwner& )            = delete;
        InterfacePortOwner& operator=( const InterfacePortOwner& ) = delete;

        TOwner*       operator->() noexcept { return _pOwner; }
        const TOwner* operator->() const noexcept { return _pOwner; }

    private:
        TOwner* _pOwner;
    };

    /**
     * @brief 코드가 속성을 가리키는 이름입니다(언리얼 `GET_MEMBER_NAME_CHECKED` 와 `FName`). 글(`hashed_string` · 리터럴)과는 견줄 수 없습니다.
     * @details 속성 이름은 `PROPERTY` 멤버 이름입니다. `onPropertyChanged` 는 이 형식을 받아 글자 비교를 컴파일할 수 없게 합니다.
     *          코드는 `SW_PROPERTY_NAME( 형식, 멤버 )` 로 만들고, 편집기 · 애니메이션처럼 데이터에서 온 이름만 `fromData` 를 씁니다.
     *          함수로 선언한 속성(`PROPERTY( Name = … )`)은 멤버가 없으니 `TypeInfo::requireCodeProperty( … ).getPropertyName()` 으로 얻습니다.
     */
    class PropertyName
    {
    public:
        /** @brief 데이터(편집 경로 · 애니메이션 트랙 · 반사 목록)에서 온 이름으로 만듭니다. 코드가 이름을 적을 때는 `SW_PROPERTY_NAME` 입니다. */
        static PropertyName fromData( const hashed_string& name ) { return PropertyName( name ); }

        /** @brief `SW_PROPERTY_NAME_TEXT` 가 멤버 형식을 템플릿 인자로 넘겨 멤버가 있는지 컴파일러에게 묻는 자리입니다. 받은 이름을 그대로 돌려줍니다. */
        template <typename MemberType>
        static constexpr const utf8* getMemberName( const utf8* pName )
        {
            return pName;
        }

        /** @brief 이름 글입니다. 리플렉션 조회 · 데이터 경로에 넘길 때만 씁니다. */
        const hashed_string& get() const { return _name; }

        friend bool operator==( const PropertyName& lhs, const PropertyName& rhs ) { return lhs._name == rhs._name; }
        friend bool operator!=( const PropertyName& lhs, const PropertyName& rhs ) { return lhs._name != rhs._name; }

    private:
        explicit PropertyName( const hashed_string& name )
            : _name{ name }
        {
        }

    private:
        hashed_string _name;
    };
} // namespace sw

/** @brief 멤버 @p member 의 이름 글(상수식)입니다. @p Type 에 그 멤버가 없거나 여기서 접근할 수 없으면 컴파일 오류입니다. 비트 필드도 됩니다. */
#define SW_PROPERTY_NAME_TEXT( Type, member ) ::sw::PropertyName::getMemberName<decltype( Type::member )>( #member )

/** @brief 멤버 함수 @p function 의 이름 글(상수식)입니다. @p Type 에 그 함수가 없거나 여기서 접근할 수 없으면 컴파일 오류입니다(언리얼 `GET_FUNCTION_NAME_CHECKED`). 오버로드한 함수에는 쓸 수 없다. */
#define SW_FUNCTION_NAME_TEXT( Type, function ) ::sw::PropertyName::getMemberName<decltype( &Type::function )>( #function )

/** @brief 지금 멤버 함수의 리플렉션 이름(상수 글)입니다. 명령 함수가 제 이름을 명령 바이트에 적을 때 씁니다 — 이름을 따로 적지 않아 이름을 바꿔도 어긋나지 않습니다.
 *  `source_location::function_name()` 은 std 구성에서 서명 전체라 이름으로 쓸 수 없습니다. 람다 안에서는 `operator()` 가 됩니다. */
#define SW_CURRENT_FUNCTION_NAME __func__

/** @brief 멤버 @p member 의 `PropertyName` 입니다. 검사는 `SW_PROPERTY_NAME_TEXT` 와 같고 이름은 처음 한 번만 intern 합니다. */
#define SW_PROPERTY_NAME( Type, member )                                                                                                       \
    ( []() -> const ::sw::PropertyName&                                                                                                        \
    {                                                                                                                                          \
        static const ::sw::PropertyName s_name = ::sw::PropertyName::fromData( ::sw::hashed_string( SW_PROPERTY_NAME_TEXT( Type, member ) ) ); \
        return s_name;                                                                                                                         \
    }() )

namespace sw::generated
{
    /**
     * @brief 생성 코드가 타입마다 특수화하는 서술자 공급자입니다(`getDesc` 가 상수 서술자를 돌려준다). 선언만 여기 있고 정의는 .gen.cpp 가 냅니다.
     * @details 공급자는 `offsetof( Foo, <private 멤버> )` 로 private 멤버를 만지므로 friend 여야 합니다.
     *          공급자를 타입으로 특수화되는 템플릿으로 두면 타입마다 이름을 만들 필요가 없어
     *          `template <typename> friend struct` 한 줄로 REFLECT_BODY() 안에 접힙니다(전방 선언도 필요 없습니다).
     */
    template <typename T>
    struct DescProvider;

    /** @brief 생성 코드의 `revealHiddenEnum` 이 돌려주는 값입니다. 형식 이름만 나릅니다. */
    template <typename T>
    struct HiddenEnumType
    {
        using Type = T;
    };

    /**
     * @brief private · protected 중첩 열거형을 friend 없이 생성 코드에 건넵니다. 명시적 인스턴스화 선언의 이름에는 접근 검사가 없어(C++ [temp.spec])
     *        `template struct HiddenEnumReveal<열쇠, 바깥::Type>;` 가 열쇠에 선언된 friend `revealHiddenEnum( 열쇠 )` 를 정의합니다
     *        (ADL 이 찾도록 선언은 열쇠 안에 둔다).
     */
    template <typename TKey, typename T>
    struct HiddenEnumReveal
    {
        friend constexpr auto revealHiddenEnum( TKey ) { return HiddenEnumType<T>{}; }
    };
} // namespace sw::generated

#if defined( __REFLECT_PARSER__ )
    /**
     * @brief 리플렉션 대상 타입을 표시합니다. 선택 플래그: Abstract, Static
     * @details 형식 앞 매크로(REFLECT · ENUM · REFLECT_CONTAINER)는 파서 모드에서 표식 선언입니다. 형식 키워드 앞의 GNU 속성은 clang 이 형식
     *          선언에서 버린다(`-Wignored-attributes`) — 파서는 표식을 바로 다음 형제 선언과 짝짓는다(`CursorReader::readMarker`). `static_assert` 는
     *          이름공간 · 클래스 범위 어디서나 이름 없이 놓이고, `template` 앞이면 짝이 클래스 템플릿이라 그 자리에서 오류로 알린다.
     *          멤버 · 열거자 매크로(PROPERTY · FUNCTION · ENUMERATOR)는 선언에 붙는 속성 그대로다.
     *
     *          PROPERTY 는 값 멤버의 표지 하나다. 컴포넌트와 상태 칸(`RuntimeState` · `SaveGame`)을 가진 형식에서 PROPERTY 가 없는 값 멤버는 생성 오류다 — 새 상태가 조용히 빠지지 않는다.
     *          인자가 아래 키 하나뿐이면 리플렉션 칸을 만들지 않는 상태 선언이다(반사 표에 없는 형식 · 여러 비트 필드에도 적는다. 컴파일에서 빈 글이라 크기 · 접근 비용이 같다).
     *          - `PROPERTY( NoSave )`: 되살리지 않는 값(캐시 · 이번 프레임 값 · 다시 세우는 리소스 · 바깥이 다시 넣는 값). 저장 · 스트리밍 · 핫 리로드가 싣지 않아도 같은 게임이
     *            이어지는 것만 적는다(언리얼 `UPROPERTY( Transient )` · 유니티 `[NonSerialized]`). 칸으로 읽히는 NoSave 값은 쓰임을 적은 키(`ReadOnly` · `Watch` …)를 함께 적는다.
     *          - `PROPERTY( CustomSave )`: 이 형식(이나 기반)의 손 직렬화 `serializeState` · `serializeGameState` 가 싣는 값(언리얼의 커스텀 `Serialize` 자리). 그 함수가 없는 형식에 적으면 생성 오류다.
     *            반사가 실을 수 있는 값은 `PROPERTY( RuntimeState )` 로 싣고, 이 키는 반사가 못 싣는 값(정의 포인터 ↔ id, 주인이 다시 초기화한 뒤 읽는 칸, 격자 크기 맞춤, 월드 원점 옮기기)에만 쓴다.
     */
    #define REFLECT( ... )  static_assert( true, SW_REFLECT_ANNOTATION_REFLECT #__VA_ARGS__ );
    #define PROPERTY( ... ) __attribute__( ( annotate( SW_REFLECT_ANNOTATION_PROPERTY #__VA_ARGS__ ) ) )
    #define FUNCTION( ... ) __attribute__( ( annotate( SW_REFLECT_ANNOTATION_FUNCTION #__VA_ARGS__ ) ) )

    /**
     * @brief 컨테이너 타입을 선언할 때 씁니다. 파서가 타입 선언에서 읽어 Sequence/Map 으로 인식합니다.
     * @details 쓰는 쪽(필드)은 PROPERTY() 만 쓰면 됩니다(UPROPERTY + TArray 와 같은 감각).
     *   REFLECT_CONTAINER(Sequence)        → VectorWrapper
     *   REFLECT_CONTAINER(Sequence, Deque) → DequeWrapper
     *   REFLECT_CONTAINER(Map)             → MapWrapper
     * std:: 등 수정할 수 없는 타입은 ReflectBuiltins.xxx 에 등록합니다.
     */
    #define REFLECT_CONTAINER( ... ) static_assert( true, SW_REFLECT_ANNOTATION_REFLECT_CONTAINER #__VA_ARGS__ );

    /**
     * @brief GENERATED_BODY 와 같은 역할입니다. .gen.cpp 에 StaticType() 정의를 요청합니다(파서용 마커).
     * @details 지정자는 표식 애노테이션 뒤에 실려 생성기가 `REFLECT( … )` 와 대조한다. 지정자 이름을 토큰 붙이기로 고르므로 오타는 컴파일 오류다.
     * @note 본문에 주석을 넣지 마십시오. 주석 줄에 줄 이음(\)이 빠지면 매크로가 거기서 끊기고
     *       나머지 줄이 네임스페이스 스코프로 새어 나갑니다.
     */
    #define SW_REFLECT_BODY_MARK( Specifier )                                                                                           \
        template <typename>                                                                                                             \
        friend struct ::sw::generated::DescProvider;                                                                                    \
        template <typename>                                                                                                             \
        friend struct ::sw::ReflectAccess;                                                                                              \
        void                         __sw_reflect_body() __attribute__( ( annotate( SW_REFLECT_ANNOTATION_REFLECT_BODY Specifier ) ) ); \
        static const ::sw::TypeInfo* StaticType();                                                                                      \
        const void*                  swReflectSelf() const

    #define SW_REFLECT_BODY_()           SW_REFLECT_BODY_MARK( "" )
    #define SW_REFLECT_BODY_DevReflect() SW_REFLECT_BODY_MARK( "DevReflect" )
    /** @brief 파서 모드의 `StaticType()` · `getTypeInfo` 는 선언만 둡니다(`.cpp` 입력이 `T::StaticType` 을 부른다). */
    #define SW_REFLECT_BODY_Override()                      \
        const ::sw::TypeInfo* getTypeInfo() const override; \
        SW_REFLECT_BODY_MARK( "" )
#else

    #define REFLECT( ... )
    #define PROPERTY( ... )
    #define FUNCTION( ... )
    #define REFLECT_CONTAINER( ... )
    /**
     * @brief StaticType() 을 인라인으로 정의합니다. 적중 경로는 클래스의 캐시 칸(`swStaticTypeCache`)을 세대 비교 하나로 읽고, 놓치면 `swFindStaticType` 이
     *        형식 이름(`swStaticTypeName`)으로 레지스트리를 찾습니다.
     * @details 언리얼 `StaticClass()` 자리다. 핫 리로드 · 등록 · 해제는 세대를 올려 다음 한 번만 다시 찾는다(`TypeLookupCache`). 모듈마다 칸의 사본이 생겨도
     *          저마다 같은 답을 찾는다. 세 함수 모두 헤더 인라인이라 형식에 모듈 API 매크로가 없어도 다른 모듈이 링크된다(바깥으로 나가는 호출은 Engine 의
     *          `TypeLookupCache::findSlow` 하나).
     * @note 본문에 주석을 넣지 마십시오. 주석 줄에 줄 이음(\)이 빠지면 매크로가 거기서 끊기고
     *       나머지 줄이 네임스페이스 스코프로 새어 나갑니다.
     */
    #define SW_REFLECT_BODY_()                                                                       \
        template <typename>                                                                          \
        friend struct ::sw::generated::DescProvider;                                                 \
        template <typename>                                                                          \
        friend struct ::sw::ReflectAccess;                                                           \
        static const ::sw::TypeInfo* StaticType()                                                    \
        {                                                                                            \
            const ::sw::TypeInfo* pCachedType = nullptr;                                             \
            return swStaticTypeCache.tryGetCached( pCachedType ) ? pCachedType : swFindStaticType(); \
        }                                                                                            \
        static constexpr ::sw::ReflectTypeName swStaticTypeName()                                    \
        {                                                                                            \
            return ::sw::ReflectTypeName{ __PRETTY_FUNCTION__ };                                     \
        }                                                                                            \
        static const ::sw::TypeInfo* swFindStaticType()                                              \
        {                                                                                            \
            return swStaticTypeCache.findSlow( swStaticTypeName().c_str() );                         \
        }                                                                                            \
        static inline const ::sw::TypeLookupCache swStaticTypeCache{};                               \
        auto                                      swReflectSelf() const -> decltype( this )

    /**
     * @brief `REFLECT( DevReflect )` 형식의 몸통(`REFLECT_BODY( DevReflect )`)입니다. 개발 구성에서는 `REFLECT_BODY()` 와 같고, 배포 구성에서는 아무것도 내지 않는다(`StaticType()` · 캐시 칸 · friend 가 없다).
     * @details 배포에서 `StaticType()` 이 없으니 그 형식의 `StaticType()` 을 부르는 코드는 개발 구성 코드(테스트 · 개발 도구)뿐이어야 한다. 언리얼 `WITH_EDITOR` 감싼 `UPROPERTY` 가 있는 자리다.
     */
    #define SW_REFLECT_BODY_DevReflect() SW_DEV_ONLY_DECL( SW_REFLECT_BODY_() )

    /**
     * @brief 기반이 `virtual getTypeInfo()` 를 둔 리플렉트 형식(위젯 · 화면 · 뷰모델 · 어빌리티)의 몸통(`REFLECT_BODY( Override )`)입니다. 자기 `StaticType()` 을 답한다.
     * @details 파생마다 손으로 쓰던 같은 재정의다. 빠뜨리면 기반 형식이 답이 되어 모듈을 내릴 때 UI 가 그 형식의 화면을 찾지 못한다.
     *          Godot `GDCLASS` 가 `get_class` 재정의를 만드는 자리다. `REFLECT_BODY()` 는 비가상 구조체에도 쓰여 거기에 넣지 않는다.
     */
    #define SW_REFLECT_BODY_Override()                     \
        const ::sw::TypeInfo* getTypeInfo() const override \
        {                                                  \
            return StaticType();                           \
        }                                                  \
        SW_REFLECT_BODY_()
#endif

/** @brief 리플렉트 형식의 몸통 첫 줄입니다. 지정자는 없음 · `DevReflect` · `Override` 가운데 하나입니다(위의 `SW_REFLECT_BODY_*`). */
#define REFLECT_BODY( ... ) SW_REFLECT_BODY_##__VA_ARGS__()

// 편집기에서만 인자 키 완성 · 오타 오류를 준다 — clangd(.clangd 가 SW_REFLECT_INTELLISENSE 를 정의)만 읽는다. 빌드와 생성기는 읽지 않는다.
// Visual Studio IntelliSense(EDG, __INTELLISENSE__)는 읽지 않는다 — 풀이가 MS 호환 모드의 dependent base 찾기 · `_Pragma( "clang diagnostic" )` ·
// static_assert 안의 제네릭 람다 지역 클래스에 기대는데 EDG 가 받는지는 사람이 VS 를 열어 봐야만 알 수 있다(오류 목록이 자동화로 안 나온다).
// 그쪽은 매크로가 빈 것으로 보인다(언리얼 UPROPERTY 가 IntelliSense 에 빈 매크로인 것과 같다).
#if !defined( __REFLECT_PARSER__ ) && defined( SW_REFLECT_INTELLISENSE )
    #include "Foundation/Reflection/ReflectionIntellisense.h"
#endif
