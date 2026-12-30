/**
 * @file ReflectionFwd.h
 * @brief 리플렉션 표 형식(`TypeInfo` · `PropertyInfo` · `EnumInfo` · `FunctionInfo` · `EventInfo` · `TypeRegistry`)의 이름만 알리는 전방 선언 헤더입니다. Engine 형식이 물려받는 빈 바탕 셋과
 *        타입 플래그 비트(`TypeDescFlag`)도 둡니다.
 * @details 이 형식을 포인터 · 참조로만 받는 헤더가 `TypeRegistry.h` · `TypeInfo.h`(EnumInfo · FunctionInfo · PropertyInfo 묶음)를 끌어오지 않게 한다(언리얼의 `*Fwd.h` 와 같은 자리,
 *          docs/agents/CppStyle.md Includes and layers). 멤버를 읽거나 레지스트리를 부르는 파일은 정의 헤더를 직접 include 한다.
 *          `TypeDescFlag` 는 서술자(`TypeDesc.h`)와 형식 정보(`TypeInfo.h`)가 함께 쓰는데 두 헤더는 서로를 include 하지 않아 둘이 함께 읽는 이 헤더에 둔다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 타입의 플래그 비트입니다. 서술자(`TypeDesc::_flags`)가 적고 등록이 `TypeInfo::_flags` 로 그대로 옮긴다. */
    ENUM( Flags )
    enum class TypeDescFlag : uint32
    {
        None      = 0,
        Abstract  = 1u << 0, ///< `REFLECT( Abstract )` 이거나 C++ 추상 클래스다. 생성할 수 없다(`UCLASS( Abstract )` 자리)
        Static    = 1u << 1, ///< `REFLECT( Static )` 타입(함수 라이브러리)이다. `FunctionMetadataFlag::Static` 과 다르다
        Primitive = 1u << 2, ///< 내장 스칼라나 문자열 타입이다(int32, bool, sw::string 등). REFLECT 코드젠이 없다
        /** @brief `REFLECT( Interface )` 형식이다 — 상태 없는 계약(순수 가상 + vptr 하나, 생성 코드의 `static_assert` 가 지킨다). 만들 수 없고 컴포넌트가 포트 멤버로 내보낸다. */
        Interface = 1u << 3,
        /**
         * @brief 이 타입(또는 조상)이 틱 함수 · 상태 함수를 가졌는지다. 생성 코드가 컴파일 타임 트레이트로 켠다(`generated::GeneratedTypeUtil::makeTypeDesc`) — 엔진의 판정과 같은 답이다.
         * @details `onTick` 은 `HasOnTickOverride_v`(주 틱을 켜는 판정과 같다), `onSubTick` 은 `HasOnSubTickOverride_v` 이고 컴포넌트만 켠다.
         *          `serializeState` 는 `HasSerializeState`(Engine/Base/EngineFwd.h, 상태 해시 · 롤백 대상)다. 일괄 틱 등록은 직접 선언 여부를 따로 컴파일에서 본다(`TickBatchOf::makeDeclaredTickEntry`).
         */
        OverridesTick           = 1u << 4,
        OverridesSubTick        = 1u << 5,
        OverridesSerializeState = 1u << 6,
        RegisteredComponent     = 1u << 7, ///< 씬 레지스트리(`ComponentRegistry`)의 자기 목록을 가지는 컴포넌트(`SW_REGISTERED_COMPONENT`, 스스로 표시한 것만)
        /** @brief RuntimeState 칸을 상태 바이트로만 싣는 컴포넌트다(`Component::kStateBytesRoot`, 물려받은 것도 센다). 상태 칸 전수 테스트가 이것으로 컴포넌트를 고른다. */
        StateBytesRoot = 1u << 8,
        /**
         * @brief `REFLECT( DevReflect )` 형식이다 — 테스트 접근용 개발 구성 반사다. 런타임의 이름 조회 · 순회(`TypeRegistry::findType` · `forEachType` · 칸 형식 풀이)는
         *        배포처럼 이 형식을 모른다. 그러지 않으면 `serializeState` · 글 처리기로 저장하던 값을 개발 구성만 반사 구조체(저장 칸 0)로 저장한다.
         */
        DevReflect = 1u << 9,
    };

    struct TypeInfo;
    struct TypeResolver;
    struct PropertyInfo;
    struct EnumInfo;
    struct FunctionInfo;
    struct EventInfo;
    class TypeRegistry;
    struct TypeDesc;
    struct EnumInfoDesc;
    struct ReflectValueOps; // 정의는 ReflectValueOps.h
    class PropertyName;     // 정의는 ReflectionMacros.h

    template <typename TDesc>
    struct DescAutoRegister;
    using TypeAutoRegister = DescAutoRegister<TypeDesc>;     ///< 생성 코드의 타입 등록자(`DescAutoRegister.h`)
    using EnumAutoRegister = DescAutoRegister<EnumInfoDesc>; ///< 생성 코드의 열거형 등록자

    /** @brief 상태 바이트 스트림(Engine `StateIO`)의 빈 바탕입니다. 반사 몸통은 Engine 아래 층이라 값 형식 코덱이 이 이름으로 받고 `StateIO` 가 물려받습니다. */
    class StateIOBase
    {
    protected:
        StateIOBase()  = default;
        ~StateIOBase() = default;
    };

    // 생성 코드가 내는 프로퍼티 함수 꼴이다. 서술자(`PropertyDesc::BindingDesc`)와 `PropertyInfo` 가 서로를 모르므로 둘 다 보는 이 머리에 한 번만 둔다.
    /** @brief 값 형식 하나를 형식을 지운 채 상태 바이트로 싣는 함수입니다. `StateIO::findStateValue` 가 내고 형식 묶음(`ReflectValueBinding`) · 서술자가 든다. */
    using StateValueFunction = void ( * )( StateIOBase& io, void* pValue );
    /** @brief 값이 객체 밖에 있는 프로퍼티의 값 주소를 돌려주는 함수입니다(`PropertyInfo::_pValueAccessor`). */
    using PropertyValueAccessor = void* ( * )( void* pInstance );
    /** @brief `RepNotify` 함수를 부르는 함수입니다(`PropertyInfo::_pRepNotify`). @p pOldValue 는 바뀌기 전 값의 주소입니다. */
    using PropertyRepNotifyFunction = void ( * )( void* pInstance, const void* pOldValue );
    /** @brief 비트필드에서 그 비트 하나만 1 로 세우는 함수입니다. 인자는 0 으로 채운, 그 타입 크기의 메모리입니다(`PropertyInfo::resolveBitField`). */
    using PropertySetBitFunction = void ( * )( void* pInstance );

    /** @brief 칸 배치 스키마(Engine `LayoutSchema`)의 빈 바탕입니다. `TypeInfo` 가 이 포인터로 들고 Engine 이 `LayoutSchema` 로 되돌려 읽습니다. */
    struct LayoutSchemaBase
    {
    };

    /** @brief 값 형식의 상태 해시 함수가 받는 문맥(Engine `StateHashContext`)의 빈 바탕입니다. 핸들은 가리키는 오브젝트의 이름으로 접는데 반사 몸통은 오브젝트 매니저를 모릅니다. */
    struct StateHashContextBase
    {
    };
} // namespace sw
