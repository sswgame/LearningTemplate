/**
 * @file ReflectionFwd.h
 * @brief 리플렉션 표 형식(`TypeInfo` · `PropertyInfo` · `EnumInfo` · `FunctionInfo` · `EventInfo` · `TypeRegistry`)의 이름만 알리는 전방 선언 헤더입니다. Engine 형식이 물려받는 빈 바탕 둘도 둡니다.
 * @details 이 형식을 포인터 · 참조로만 받는 헤더가 `TypeRegistry.h` · `TypeInfo.h`(EnumInfo · FunctionInfo · PropertyInfo 묶음)를 끌어오지 않게 한다(언리얼의 `*Fwd.h` 와 같은 자리,
 *          docs/agents/CppStyle.md Includes and layers). 멤버를 읽거나 레지스트리를 부르는 파일은 정의 헤더를 직접 include 한다.
 */
#pragma once

namespace sw
{
    struct TypeInfo;
    struct TypeResolver;
    struct PropertyInfo;
    struct EnumInfo;
    struct FunctionInfo;
    struct EventInfo;
    class TypeRegistry;
    struct TypeDesc;
    struct EnumInfoDesc;

    template <typename TDesc>
    struct DescRegistrar;
    using TypeRegistrar = DescRegistrar<TypeDesc>;     ///< 생성 코드의 타입 등록자(`DescRegistrar.h`)
    using EnumRegistrar = DescRegistrar<EnumInfoDesc>; ///< 생성 코드의 열거형 등록자

    /** @brief 상태 바이트 스트림(Engine `StateIO`)의 빈 바탕입니다. 반사 몸통은 Engine 아래 층이라 값 형식 코덱이 이 이름으로 받고 `StateIO` 가 물려받습니다. */
    class StateIOBase
    {
    protected:
        StateIOBase()  = default;
        ~StateIOBase() = default;
    };

    // 생성 코드가 내는 프로퍼티 함수 꼴이다. 서술자(`PropertyBindingDesc`)와 `PropertyInfo` 가 서로를 모르므로 둘 다 보는 이 머리에 한 번만 둔다.
    /** @brief 값 형식 하나를 형식을 지운 채 상태 바이트로 싣는 함수입니다. `StateIO::findStateValue` 가 내고 프로퍼티 · 형식 묶음 · 서술자가 든다. */
    using StateValueFunction = void ( * )( StateIOBase& io, void* pValue );
    /** @brief 값이 객체 밖에 있는 프로퍼티의 값 주소를 돌려주는 함수입니다(`PropertyInfo::_pValueAccessor`). */
    using PropertyValueAccessor = void* (*)( void* pInstance );
    /** @brief `RepNotify` 함수를 부르는 함수입니다(`PropertyInfo::_pRepNotify`). @p pOldValue 는 바뀌기 전 값의 주소입니다. */
    using PropertyRepNotifyFunction = void ( * )( void* pInstance, const void* pOldValue );
    /** @brief 비트필드에서 그 비트 하나만 1 로 세우는 함수입니다. 인자는 0 으로 채운, 그 타입 크기의 메모리입니다(`PropertyInfo::resolveBitField`). */
    using PropertySetBitFunction = void ( * )( void* pInstance );

    /** @brief 칸 배치 스키마(Engine `LayoutSchema`)의 빈 바탕입니다. `TypeInfo` 가 이 포인터로 들고 Engine 이 `LayoutSchema` 로 되돌려 읽습니다. */
    struct LayoutSchemaBase
    {
    };
} // namespace sw
