/**
 * @file pch.h
 * @brief 엔진 공통 Precompiled Header (CoreMinimal + EngineMinimal)
 * @details CMake `sw_configure_pch`가 `SW_ENABLE_PCH=ON`일 때 타겟별로 이 헤더를 강제 포함합니다.
 *
 * @note 자주 바뀌는 헤더를 넣지 않습니다. 여기 든 헤더 하나가 바뀌면 이 PCH를 쓰는 TU 약 2,200개가 전부 다시 컴파일됩니다.
 *       `Component.h` · `GameObject.h` · `Scene.h` · `RHITypes.h` 는 쓰는 .cpp 가 직접 include 합니다(바뀌었을 때 다시 컴파일되는 TU:
 *       3,094 → 160 ~ 850). 대신 풀 빌드가 약 15 % 느립니다.
 */
#pragma once
#include "Core/Concurrency/SeqlockCell.h" // 반사 형식마다 타입 캐시 칸(`TypeLookupCache`)이 끌어 엔진 TU 는 어차피 모두 읽는다. Core 전용 TU 는 쓰는 곳만 include
#include "Core/CoreMinimal.h"

#include "Engine/Base/EngineFwd.h" // 앞 선언만 든 잎 헤더 — 쓰는 헤더가 include 해도 include 상한에 세지 않게 pch 닫힘에 둔다
#include "Engine/Base/EngineMinimal.h"
#include "Engine/Base/EngineSharedPch.h"

#include "Foundation/Reflection/ReflectionFwd.h" // include 가 없는 잎 헤더다. StateIO · LayoutSchema 가 여기 바탕을 물려받아 엔진 TU 는 어차피 모두 읽는다
