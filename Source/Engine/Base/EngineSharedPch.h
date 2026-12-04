/**
 * @file EngineSharedPch.h
 * @brief 엔진 전체에서 공통으로 쓰는 핵심 헤더를 한 번에 include 합니다.
 * @details Math, String, File, Time 등 엔진 곳곳에서 자주 쓰는 유틸리티를 묶어 둡니다. 층 0 우산이라 위 층 헤더는 넣지 않습니다.
 *          에셋 헬퍼(`Content/AssetIO.h` · `Content/AssetPaths.h`)는 쓰는 파일이 직접 include 합니다.
 *          CoreMinimal 에서 뺀 여섯(deque · map · set · unordered_set · FileUtil · fixed_string)과 `Subscription.h` 에서 뺀 SpinLock 은 엔진 pch 에 남긴다.
 *          빼면 다이어트 헤더 10 여 개(`Scene.h` · `ConfigSubsystem.h` · `GameObjectRegistry.h` …)의 pch 밖 헤더 수가 기준선(header-include-limits)을 넘는다.
 *          그 헤더들을 먼저 줄여야 여기서도 뺀다.
 */
#pragma once
#include "Core/Concurrency/SpinLock.h"
#include "Core/Container/deque.h"
#include "Core/Container/map.h"
#include "Core/Container/set.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/Math.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"
#include "Core/Time/IClock.h"

// `Engine/EngineMinimal.h` 와 같은 묶음을 직접 담는다. 그 헤더가 Base 를 include 하므로, 여기서 그것을 include 하면 층 0 안에서 순환이 생긴다.
#include "Core/CoreMinimal.h"

#include "Engine/Base/CoordinateAxis.h"
#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/ProcessorKind.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
