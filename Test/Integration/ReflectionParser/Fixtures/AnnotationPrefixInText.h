// EXPECT-GEN: "count", "count", "int32"
// EXPECT-GEN: PropertyMetadataFlag::kHandRead
// EXPECT-GEN: self->ping()
// EXPECT-NOT-GEN: TaskValue{ self->ping() }
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 반환이 없는지는 반환 형식 철자(`void`)가 아니라 clang 정규 형식으로 본다 — 별칭으로 적은 void 도 값을 돌려주지 않는다.
    using FixtureNothing = void;

    // 애노테이션은 머리 글로 가른다 — FUNCTION 의 글 값 안에 `PROPERTY;` 가 들어도 접근자 프로퍼티가 아니다(부분 문자열로 찾으면 값 참조를 돌려주지 않는다는 오류로 멈췄다).
    // `PROPERTY( HandRead )` 는 런타임 플래그 하나로 실린다(자동 읽기가 건너뛸 칸을 이름 목록으로 적지 않는다).
    REFLECT()
    struct AnnotationPrefixInTextType
    {
        REFLECT_BODY();

        FUNCTION( Tooltip = "PROPERTY;count" )
        int32 count() const { return _layout; }

        FUNCTION()
        FixtureNothing ping() {}

        PROPERTY( HandRead )
        int32 _layout{ 0 };
    };
} // namespace sw::fixture
