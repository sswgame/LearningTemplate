/**
 * @file Math.h
 * @brief 수학 기능(Vector · Matrix · MathUtil · 각 Radians)을 한 번에 포함하는 통합 헤더입니다.
 */
#pragma once
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Radians.h" // 각 값 형식은 80 곳 넘는 헤더가 칸으로 든다(언리얼 CoreMinimal 의 FRotator 자리). 의존이 pch 안 헤더뿐이라 pch 비용은 이 파일 하나다
#include "Core/Math/VectorMath.h"
