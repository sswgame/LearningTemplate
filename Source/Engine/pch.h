/**
 * @file pch.h
 * @brief 엔진 공통 Precompiled Header (CoreMinimal + EngineMinimal)
 * @details CMake `sw_configure_pch`가 `SW_ENABLE_PCH=ON`일 때 타겟별로 이 헤더를 강제 포함합니다.
 *
 * @note 자주 바뀌는 헤더를 넣지 않습니다. 여기 든 헤더 하나가 바뀌면 이 PCH를 쓰는 TU 약 2,200개가 전부 다시 컴파일됩니다.
 *       `Component.h` · `GameObject.h` · `Scene.h` · RHI 서술체 헤더는 쓰는 .cpp 가 직접 include 합니다(바뀌었을 때 다시 컴파일되는 TU:
 *       3,094 → 160 ~ 850). 대신 풀 빌드가 약 15 % 느립니다.
 */
#pragma once
#include "Core/Concurrency/SeqlockCell.h"        // 반사 형식마다 타입 캐시 칸(`TypeLookupCache`)이 끌어 엔진 TU 는 어차피 모두 읽는다. Core 전용 TU 는 쓰는 곳만 include
#include "Core/Concurrency/condition_variable.h" // `TaskFuture.h` 가 끌어 비동기 읽기 핸들을 보는 엔진 TU 는 어차피 읽는다. 주소 대기 위의 작은 헤더다
#include "Core/Concurrency/mutex.h"              // 엔진 .cpp 셋 중 둘이 읽는다. 전에는 `hashed_string.h` 가 끌었는데, 그 헤더는 이제 `spin_lock.h` 만 끈다
#include "Core/CoreMinimal.h"
// 반사 스키마 값(Predefined 표로 짓는 열거와 반사 상수 · 이름 규칙)이다. 프로퍼티 · 함수 정보(`PropertyInfo.h` · `ReflectMetadataBox.h`)가 끌어 엔진 TU 는 어차피 모두 읽는다.
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/Subsystem/SubsystemSlot.h" // 칸 선언과 보임 열거만 든 잎 헤더. 엔진 형식 헤더 114 곳과 `Subsystem.h` 가 끌어 엔진 TU 는 어차피 모두 읽는다

#include "Engine/Base/EngineFwd.h" // 앞 선언만 든 잎 헤더 — 쓰는 헤더가 include 해도 include 상한에 세지 않게 pch 닫힘에 둔다
#include "Engine/Base/EngineMinimal.h"
#include "Engine/Base/EngineSharedPCH.h"

#include "Foundation/Reflection/ReflectTypeName.h"  // 형식 이름 자르기(`ReflectTypeName`) — `REFLECT_BODY` 가 끌어 엔진 TU 는 어차피 모두 읽는다. 이름 문자열 헤더 하나만 include 한다
#include "Foundation/Reflection/ReflectionFwd.h"    // include 가 없는 잎 헤더다. StateIO · LayoutSchema 가 여기 바탕을 물려받아 엔진 TU 는 어차피 모두 읽는다
#include "Foundation/Reflection/ReflectionMacros.h" // `REFLECT` · `PROPERTY` · `REFLECT_BODY` — 반사 형식(`REFLECT( DevReflect )` 를 단 Foundation 헤더 포함)이 모두 끌어 엔진 TU 는 어차피 모두 읽는다
