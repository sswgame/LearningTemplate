/**
 * @file ReflectAnnotationMacros.h
 * @brief 리플렉션 표식 매크로가 annotate · static_assert 에 적는 머리 글입니다. 매크로(`ReflectionMacros.h` · `ReflectionEnumMacros.h`)와 ReflectionParser 가 이 한 곳을 읽는다.
 * @details 매크로 쪽은 `#__VA_ARGS__` 와 이어 붙이는 문자열 리터럴이어야 해서 constexpr 상수 대신 매크로로 둔다. 엔진 pch 가 끄는 잎 헤더가 읽으므로 아무것도 include 하지 않는다.
 */
#pragma once

/** @brief 표식 매크로 @p Name(`REFLECT` · `ENUM` · `ENUMERATOR` · `PROPERTY` · `FUNCTION` · `REFLECT_BODY`)의 머리 글 `"<Name>;"` 입니다. 인자는 펼치지 않고 철자 그대로 글이 된다. */
#define SW_REFLECT_ANNOTATION( Name ) #Name ";"
