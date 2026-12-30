/**
 * @file ReflectedMethod.h
 * @brief `Foundation/Reflection/ReflectedMethod.h` 로 옮긴 도우미를 테스트가 쓰던 이름으로 잇습니다. 새 테스트는 그 헤더를 바로 include 한다(계획의 마지막 묶음이 이 파일을 지운다).
 */
#pragma once
#include "Foundation/Reflection/ReflectedMethod.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

namespace sw::test
{
    template <typename TSignature>
    using ReflectedMethod = sw::ReflectedMethod<TSignature>;
} // namespace sw::test
