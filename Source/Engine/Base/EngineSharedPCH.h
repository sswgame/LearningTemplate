/**
 * @file EngineSharedPCH.h
 * @brief 엔진 전체에서 공통으로 쓰는 핵심 헤더를 한 번에 include 합니다.
 * @details Math, String, File, Time 등 엔진 곳곳에서 자주 쓰는 유틸리티를 묶어 둡니다. 층 0 우산이라 위 층 헤더는 넣지 않습니다.
 *          에셋 헬퍼(`Content/AssetIO.h` · `Content/AssetPaths.h`)는 쓰는 파일이 직접 include 합니다.
 *          map · unordered_set · FileUtil · fixed_string · spin_lock 은 넣지 않는다. pch 에 넣으면 쓰지 않는 파일도 그 헤더가 바뀔 때 다시 컴파일되고,
 *          빠진 include 가 pch 에 가려 드러나지 않는다. 쓰는 파일이 직접 include 한다(언리얼 IWYU 와 같은 규칙).
 */
#pragma once
#include "Core/Math/Math.h"
#include "Core/String/FormatString.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/EngineMinimal.h"
