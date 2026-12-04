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
    struct PropertyInfo;
    struct EnumInfo;
    struct FunctionInfo;
    struct EventInfo;
    class TypeRegistry;

    /** @brief 상태 바이트 스트림(Engine `StateIO`)의 빈 바탕입니다. 반사 몸통은 Engine 아래 층이라 값 형식 코덱이 이 이름으로 받고 `StateIO` 가 물려받습니다. */
    class StateIOBase
    {
    protected:
        StateIOBase()  = default;
        ~StateIOBase() = default;
    };

    /** @brief 칸 배치 스키마(Engine `LayoutSchema`)의 빈 바탕입니다. `TypeInfo` 가 이 포인터로 들고 Engine 이 `LayoutSchema` 로 되돌려 읽습니다. */
    struct LayoutSchemaBase
    {
    };
} // namespace sw
