// EXPECT-GEN: #include "Foundation/Reflection/ReflectValueOps.h"
// EXPECT-GEN: .withValueOps( &::sw::ReflectValueOpsOf<Self>::kOps )
// EXPECT-GEN: REFLECT( Value ) type is carried as one value
// EXPECT-GEN: is outside the layout encoding table
// EXPECT-TYPE: sw::fixture::ValueType
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 값 하나로 싣는 형식 — 서술자에 함수 표를 잇는다. 개발 구성 칸(단독 `NoSave`)은 적을 수 있다. 파서는 멤버 함수를 보지 않는다(없으면 생성 코드가 컴파일에서 멈춘다).
    REFLECT( Value )
    struct ValueType
    {
        REFLECT_BODY();

    private:
        PROPERTY( NoSave )
        uint32 _number{ 0 };
    };

    // 값 형식 칸은 풀어 실을 칸이 없어 고정 배치 스키마의 표 밖이다 — 이 형식은 이유와 함께 적격이 아니다.
    REFLECT()
    struct ValueTypeOwner
    {
        REFLECT_BODY();

        PROPERTY()
        ValueType _value;
    };
} // namespace sw::fixture
