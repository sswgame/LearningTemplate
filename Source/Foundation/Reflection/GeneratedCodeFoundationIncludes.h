/**
 * @file GeneratedCodeFoundationIncludes.h
 * @brief ReflectionParser 가 만드는 코드가 쓰는 Foundation 이하의 헤더입니다.
 * @details 생성 코드가 쓰는 Foundation · Core 헤더는 여기에서만 더하고 뺍니다. Engine 아래 층의 `.cpp.gen.inl` 은 이것만 include 하고
 *          (Engine 헤더는 층 가드에 걸린다), Engine 이상의 생성 코드는 `Engine/Data/Serialization/Layout/GeneratedCodeIncludes.h` 를 이어서 include 합니다.
 *          형식 정보(`TypeInfo.h` · `PropertyInfo.h` · `EnumInfo.h`)와 레지스트리(`TypeRegistry.h`)는 넣지 않습니다 — 생성 코드는 서술자 표를 사슬에 달기만 하고(`DescAutoRegister.h`),
 *          그 헤더를 고칠 때마다 생성 단위 전부(컴파일의 약 30 %)가 다시 컴파일되던 자리입니다.
 */
#pragma once
#include "Core/Concurrency/ThreadRole.h" // SW_NO_THREAD_SAFETY_ANALYSIS
#include "Core/Memory/Memory.h"
#include "Core/ReflectionSchema/ReflectUnit.h"

#include "Foundation/Reflection/DescAutoRegister.h"
#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeDesc.h"
