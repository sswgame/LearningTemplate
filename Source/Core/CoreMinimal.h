/**
 * @file CoreMinimal.h
 * @brief Core 를 쓰는 TU 가 먼저 포함하는 묶음입니다. 기본 타입 · 자주 쓰는 컨테이너 · 문자열 · 로그 · 메모리 · 수학을 담는다.
 * @details 쓰는 TU 가 적은 헤더(deque · map · set · unordered_set · fixed_string · FileUtil)는 쓰는 파일이 직접 include 한다. pch 닫힘이 줄어
 *          그 헤더가 바뀔 때 다시 컴파일되는 TU 도 준다(언리얼 CoreMinimal 도 파일 · 드문 컨테이너 헤더는 쓰는 곳이 include).
 *          엔진 pch 는 아직 `Engine/Base/EngineSharedPch.h` 가 여섯을 담는다(까닭은 그 파일 머리말).
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Constants.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h" // 패스키 바탕 — 열쇠를 든 헤더(thread · RHI 생성 · 씬 순회)가 넓게 퍼져 pch 에 둔다
#include "Core/Base/ReadResult.h"
#include "Core/Base/Requirement.h"
#include "Core/Base/StagedRead.h" // 새 값에 읽고 통과해야 옮기는 읽기 — 에셋 · 카탈로그 · 설정 읽기 헤더가 모두 쓴다
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/TypedID.h"
#include "Core/Container/array.h"
#include "Core/Container/pair.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"
#include "Core/Time/Countdown.h"   // 쿨다운 · 반복 간격 칸 — 손 타이머 대신 게임 · 입력 · UI 헤더가 상태 칸으로 넓게 쓴다
#include "Core/Time/TimeSeconds.h" // 시계별 시간 길이 — 프레임 시간을 받는 거의 모든 헤더가 쓴다
