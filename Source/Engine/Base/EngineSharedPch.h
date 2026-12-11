/**
 * @file EngineSharedPch.h
 * @brief 엔진 전체에서 공통으로 쓰는 핵심 헤더를 한 번에 include 합니다.
 * @details Math, String, File, Time 등 엔진 곳곳에서 자주 쓰는 유틸리티를 묶어 둡니다. 층 0 우산이라 위 층 헤더는 넣지 않습니다.
 *          에셋 헬퍼(`Content/AssetIO.h` · `Content/AssetPaths.h`)는 쓰는 파일이 직접 include 합니다.
 *          map · unordered_set · FileUtil · fixed_string · SpinLock 은 넣지 않는다. pch 에 넣으면 쓰지 않는 파일도 그 헤더가 바뀔 때 다시 컴파일되고,
 *          빠진 include 가 pch 에 가려 드러나지 않는다. 쓰는 파일이 직접 include 한다(언리얼 IWYU 와 같은 규칙).
 */
#pragma once
#include "Core/Math/Math.h"
#include "Core/String/formatString.h"
#include "Core/Time/IClock.h"

// `Engine/Base/EngineMinimal.h` 와 같은 묶음을 직접 담는다. 그 헤더가 Base 를 include 하므로, 여기서 그것을 include 하면 층 0 안에서 순환이 생긴다.
#include "Core/CoreMinimal.h"

#include "Engine/Base/EngineConstants.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
