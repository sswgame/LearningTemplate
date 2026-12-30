// EXPECT-ERROR: ENUM() 가 전역 범위에 있다
// 전역 범위의 표식은 그 헤더를 PCH 로 읽는 번역 단위에서 보이지 않는다(PCH 안의 전역 선언은 방문하지 않는다) — 비트 플래그가 조용히 사라지지 않게 선언한 헤더에서 멈춘다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

ENUM( Flags )
enum class MarkerAtGlobalScopeFlag : uint8
{
    None  = 0,
    First = 1,
};
