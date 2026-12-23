// `RunReflectionStepCheck` 가 FlagOps 우산을 받는 타깃으로 구성하는 헤더. 파서는 돌지 않는다.
#pragma once

ENUM( Flags )
enum class FixtureFlag : unsigned
{
    None  = 0,
    First = 1,
};
