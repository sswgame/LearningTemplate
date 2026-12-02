/**
 * @file CoreMinimal.h
 * @brief Core 를 쓰는 TU 가 먼저 포함하는 묶음입니다 — 기본 타입 · 컨테이너 · 문자열 · 로그 · 메모리 · 수학 · 파일.
 */
#pragma once
#include "Core/Concurrency/SeqlockCell.h" // 타입 캐시 칸(`TypeLookupCache`)이 반사 형식마다 끌어 pch 에 둔다
#include "Core/Container/array.h"
#include "Core/Container/deque.h"
#include "Core/Container/map.h"
#include "Core/Container/pair.h"
#include "Core/Container/set.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/File/FileUtil.h"
#include "Core/Foundation/AsyncLoadState.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/EnumUtil.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/PassKey.h" // 패스키 바탕 — 열쇠를 든 헤더(thread · RHI 생성 · 씬 순회)가 넓게 퍼져 pch 에 둔다
#include "Core/Foundation/ReadResult.h"
#include "Core/Foundation/Requirement.h"
#include "Core/Foundation/StagedRead.h" // 새 값에 읽고 통과해야 옮기는 읽기 — 에셋 · 카탈로그 · 설정 읽기 헤더가 모두 쓴다
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/TypedID.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"
#include "Core/Time/TimeSeconds.h" // 시계별 시간 길이 — 프레임 시간을 받는 거의 모든 헤더가 쓴다
