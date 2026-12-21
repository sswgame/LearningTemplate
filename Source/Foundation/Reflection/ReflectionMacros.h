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
 *   - 기반이 virtual getTypeInfo() 를 둔 파생(위젯 · 화면 · 뷰모델 · 어빌리티): REFLECT_TYPE_INFO_OVERRIDE() 도 적는다
 *   - std:: / int32 등: ReflectBuiltins.xxx (TypeInfo 는 ReflectBuiltins.gen.cpp)
 *   - 엔진 컴포넌트: REFLECT_BODY() (Component 를 상속하면 팩토리가 자동 등록됩니다)
 *   - 상태 선언: 컴포넌트와 상태 칸(RuntimeState · SaveGame)을 가진 형식의 값 멤버는 모두 PROPERTY 를 적습니다. 리플렉션 칸이 아닌 멤버는
 *     PROPERTY( Transient )(싣지 않는다) · PROPERTY( CustomState )(주인의 손 직렬화가 싣는다)이고, 새 표지 매크로를 더하지 않습니다(새 뜻은 PROPERTY 의 키로).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/ReflectionSchema/ReflectAnnotationMacros.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/TypeFqn.h"
#include "Foundation/Reflection/TypeLookupCache.h"

#include <cstddef> // `REFLECT_INTERFACE` 가 만드는 `swPortOffset` 의 offsetof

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
     * @brief 리플렉션 인터페이스 @p TInterface 의 포트(`REFLECT_INTERFACE( TInterface, _port )` 로 내보낸 멤버)에서 주인 객체로 돌아갑니다.
     * @details 포트는 주인 포인터를 들지 않는다 — 주인이 `REFLECT_INTERFACE` 가 만든 `swPortOffset` 에 멤버 오프셋을 적어 두므로 포트 쪽은 멤버 이름을 모른다
     *          (리눅스 `container_of` 와 같은 꼴). 인터페이스마다 포트 템플릿 하나(`HealthSourcePort<TOwner>` …)가 이것으로 주인의 같은 이름 함수에 넘긴다.
     *          const 포트(const 함수 안의 `*this`)면 주인도 const 로 돌려준다. @p TPort 는 포트의 가장 파생된 형식이라 그 주소가 멤버 주소다.
     */
    template <typename TOwner, typename TInterface, typename TPort>
    auto& getPortOwner( TPort& port ) noexcept
    {
        static_assert( std::is_base_of_v<TInterface, std::remove_const_t<TPort>>, "the port must derive from the interface it is exported as" );
        using Byte              = std::conditional_t<std::is_const_v<TPort>, const uint8, uint8>;
        using Owner             = std::conditional_t<std::is_const_v<TPort>, const TOwner, TOwner>;
        const size_t portOffset = TOwner::template swPortOffset<TOwner>( static_cast<const TInterface*>( nullptr ) );
        return *reinterpret_cast<Owner*>( reinterpret_cast<Byte*>( &port ) - portOffset );
    }
} // namespace sw

namespace sw::generated
{
    /**
     * @brief 생성 코드가 타입마다 특수화하는 등록기입니다. 선언만 여기 있고 정의는 .gen.cpp 가 냅니다.
     * @details 등록기는 `offsetof( Foo, _privateField )` 로 private 멤버를 만지므로 friend 여야 합니다.
     *          등록기를 타입으로 특수화되는 템플릿으로 두면 타입마다 이름을 만들 필요가 없어
     *          `template <typename> friend struct` 한 줄로 REFLECT_BODY() 안에 접힙니다(전방 선언도 필요 없습니다).
     */
    template <typename T>
    struct Registrar;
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
     *          - `PROPERTY( Transient )`: 되살리지 않는 값(캐시 · 이번 프레임 값 · 다시 세우는 리소스 · 바깥이 다시 넣는 값). 저장 · 스트리밍 · 핫 리로드가 싣지 않아도 같은 게임이
     *            이어지는 것만 적는다(언리얼 `UPROPERTY( Transient )` · 유니티 `[NonSerialized]`). 칸으로 읽히는 Transient 값은 쓰임을 적은 키(`ReadOnly` · `Watch` …)를 함께 적는다.
     *          - `PROPERTY( CustomState )`: 이 형식(이나 기반)의 손 직렬화 `serializeState` · `serializeGameState` 가 싣는 값(언리얼의 커스텀 `Serialize` 자리). 그 함수가 없는 형식에 적으면 생성 오류다.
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
     * @brief 컴포넌트가 리플렉션 인터페이스 @p InterfaceType 을 포트 멤버 @p PortMember 로 내보냅니다(`TypeInfo::_ownInterfaces` 한 칸, `GameObject::findInterface<I>()` 가 찾는다).
     * @details 언리얼 `UINTERFACE` 다중 상속 대신 포트 멤버다 — 기반은 하나(CppStyle), 포트는 주인에게 넘긴다(`getPortOwner`). 파서 모드에서는 이름 있는 표식 함수로
     *          선언해 같은 형식 안의 여러 줄을 멤버 수집이 차례로 읽는다. 생성 코드가 포트가 그 인터페이스를 잇는지(`std::is_base_of_v`) 컴파일에서 본다.
     *          같은 줄이 포트에서 주인으로 돌아오는 오프셋(`swPortOffset`)도 만든다 — 멤버 이름은 이 줄과 멤버 선언에만 적고, 인터페이스 헤더의 포트 템플릿은 모른다.
     *          포트 몸통은 인터페이스마다 헤더의 `XxxPort<TOwner>` 하나이고 주인은 `XxxPort<Owner> _port;` 한 줄만 둔다(포트를 주인 안에 다시 쓰지 않는다).
     *          줄은 공개 구역에 둔다(포트가 `swPortOffset` 을 부른다).
     * @note 본문에 주석을 넣지 마십시오. 주석 줄에 줄 이음(\)이 빠지면 매크로가 거기서 끊깁니다.
     */
    #define REFLECT_INTERFACE( InterfaceType, PortMember )          \
        template <typename TSwPortOwner>                            \
        static size_t swPortOffset( const InterfaceType* ) noexcept \
        {                                                           \
            return offsetof( TSwPortOwner, PortMember );            \
        }                                                           \
        void __sw_reflect_interface_##PortMember() __attribute__( ( annotate( SW_REFLECT_ANNOTATION_REFLECT_INTERFACE #InterfaceType "," #PortMember ) ) )

    /**
     * @brief GENERATED_BODY 와 같은 역할입니다. .gen.cpp 에 StaticType() 정의를 요청합니다(파서용 마커).
     * @note 본문에 주석을 넣지 마십시오. 주석 줄에 줄 이음(\)이 빠지면 매크로가 거기서 끊기고
     *       나머지 줄이 네임스페이스 스코프로 새어 나갑니다.
     */
    #define REFLECT_BODY()                                                                                   \
        template <typename>                                                                                  \
        friend struct ::sw::generated::Registrar;                                                            \
        template <typename>                                                                                  \
        friend struct ::sw::ReflectAccess;                                                                   \
        void        __sw_reflect_body() __attribute__( ( annotate( SW_REFLECT_ANNOTATION_REFLECT_BODY ) ) ); \
        const void* swReflectSelf() const

    /** @brief 파서 모드에서는 `REFLECT_BODY()` 와 같다(`REFLECT( DevOnly )` 형식의 몸통). */
    #define REFLECT_DEV_BODY() REFLECT_BODY()

    /** @brief 파서 모드에는 `StaticType()` 이 없어 선언만 둡니다. */
    #define REFLECT_TYPE_INFO_OVERRIDE() const ::sw::TypeInfo* getTypeInfo() const override
#else

    #define REFLECT( ... )
    #define PROPERTY( ... )
    #define FUNCTION( ... )
    #define REFLECT_CONTAINER( ... )
    /**
     * @brief 파서 모드와 같은 `swPortOffset`(포트 → 주인 오프셋)을 만들고, 끝의 `static_assert` 가 쓰는 쪽의 `;` 를 받는다.
     * @note 본문에 주석을 넣지 마십시오. 주석 줄에 줄 이음(\)이 빠지면 매크로가 거기서 끊깁니다.
     */
    #define REFLECT_INTERFACE( InterfaceType, PortMember )          \
        template <typename TSwPortOwner>                            \
        static size_t swPortOffset( const InterfaceType* ) noexcept \
        {                                                           \
            return offsetof( TSwPortOwner, PortMember );            \
        }                                                           \
        static_assert( true, "REFLECT_INTERFACE" )

    /**
     * @brief StaticType() 을 인라인으로 정의합니다. 적중 경로는 클래스의 캐시 칸(`swStaticTypeCache`)을 세대 비교 하나로 읽고, 놓치면 `swFindStaticType` 이
     *        형식 이름(`swStaticTypeName`)으로 레지스트리를 찾습니다.
     * @details 언리얼 `StaticClass()` 자리다. 핫 리로드 · 등록 · 해제는 세대를 올려 다음 한 번만 다시 찾는다(`TypeLookupCache`). 모듈마다 칸의 사본이 생겨도
     *          저마다 같은 답을 찾는다. 세 함수 모두 헤더 인라인이라 형식에 모듈 API 매크로가 없어도 다른 모듈이 링크된다(바깥으로 나가는 호출은 Engine 의
     *          `TypeLookupCache::findSlow` 하나).
     * @note 본문에 주석을 넣지 마십시오. 주석 줄에 줄 이음(\)이 빠지면 매크로가 거기서 끊기고
     *       나머지 줄이 네임스페이스 스코프로 새어 나갑니다.
     */
    #define REFLECT_BODY()                                                                           \
        template <typename>                                                                          \
        friend struct ::sw::generated::Registrar;                                                    \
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
     * @brief `REFLECT( DevOnly )` 형식의 몸통입니다. 개발 구성에서는 `REFLECT_BODY()` 와 같고, 배포 구성에서는 아무것도 내지 않는다(`StaticType()` · 캐시 칸 · friend 가 없다).
     * @details 배포에서 `StaticType()` 이 없으니 그 형식의 `StaticType()` 을 부르는 코드는 개발 구성 코드(테스트 · 개발 도구)뿐이어야 한다. 언리얼 `WITH_EDITOR` 감싼 `UPROPERTY` 가 있는 자리다.
     */
    #define REFLECT_DEV_BODY() SW_DEV_ONLY_DECL( REFLECT_BODY() )

    /**
     * @brief 기반이 `virtual getTypeInfo()` 를 둔 리플렉트 형식(위젯 · 화면 · 뷰모델 · 어빌리티)이 자기 `StaticType()` 을 답하게 합니다.
     * @details 파생마다 손으로 쓰던 같은 재정의다. 빠뜨리면 기반 형식이 답이 되어 모듈을 내릴 때 UI 가 그 형식의 화면을 찾지 못한다.
     *          Godot `GDCLASS` 가 `get_class` 재정의를 만드는 자리다. REFLECT_BODY 는 비가상 구조체에도 쓰여 거기에 넣지 않는다.
     *          끝의 `static_assert` 는 쓰는 쪽의 `;` 를 받는다.
     */
    #define REFLECT_TYPE_INFO_OVERRIDE()                   \
        const ::sw::TypeInfo* getTypeInfo() const override \
        {                                                  \
            return StaticType();                           \
        }                                                  \
        static_assert( true, "REFLECT_TYPE_INFO_OVERRIDE" )
#endif

// 편집기에서만 인자 키 완성 · 오타 오류를 준다 — clangd(.clangd 가 SW_REFLECT_INTELLISENSE 를 정의)만 읽는다. 빌드와 생성기는 읽지 않는다.
// Visual Studio IntelliSense(EDG, __INTELLISENSE__)는 읽지 않는다 — 풀이가 MS 호환 모드의 dependent base 찾기 · `_Pragma( "clang diagnostic" )` ·
// static_assert 안의 제네릭 람다 지역 클래스에 기대는데 EDG 가 받는지는 사람이 VS 를 열어 봐야만 알 수 있다(오류 목록이 자동화로 안 나온다).
// 그쪽은 매크로가 빈 것으로 보인다(언리얼 UPROPERTY 가 IntelliSense 에 빈 매크로인 것과 같다).
#if !defined( __REFLECT_PARSER__ ) && defined( SW_REFLECT_INTELLISENSE )
    #include "Foundation/Reflection/ReflectionIntellisense.h"
#endif
