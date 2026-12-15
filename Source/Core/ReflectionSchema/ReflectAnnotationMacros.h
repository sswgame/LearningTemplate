/**
 * @file ReflectAnnotationMacros.h
 * @brief 리플렉션 표식 매크로가 annotate · static_assert 에 적는 머리 글입니다. 매크로(`ReflectionMacros.h` · `ReflectionEnumMacros.h`)와 ReflectionParser 가 이 한 곳을 읽는다.
 * @details 매크로 쪽은 `#__VA_ARGS__` 와 이어 붙이는 문자열 리터럴이어야 해서 constexpr 상수 대신 매크로로 둔다. 엔진 pch 가 끄는 잎 헤더가 읽으므로 아무것도 include 하지 않는다.
 */
#pragma once

#define SW_REFLECT_ANNOTATION_REFLECT           "REFLECT;"
#define SW_REFLECT_ANNOTATION_ENUM              "ENUM;"
#define SW_REFLECT_ANNOTATION_ENUMERATOR        "ENUMERATOR;"
#define SW_REFLECT_ANNOTATION_PROPERTY          "PROPERTY;"
#define SW_REFLECT_ANNOTATION_FUNCTION          "FUNCTION;"
#define SW_REFLECT_ANNOTATION_REFLECT_CONTAINER "REFLECT_CONTAINER;"
#define SW_REFLECT_ANNOTATION_REFLECT_INTERFACE "REFLECT_INTERFACE;"
/** @brief `REFLECT_BODY()` 표식 함수의 annotate 글 전체입니다. 인자가 없어 `;` 를 붙이지 않는다. */
#define SW_REFLECT_ANNOTATION_REFLECT_BODY "REFLECT_BODY"
