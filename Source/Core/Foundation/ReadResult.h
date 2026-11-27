/**
 * @file ReadResult.h
 * @brief 없어도 되는 것(파일 · 설정 파일 · JSON 멤버 · XML 값 · 팩 항목 · 바이트 스냅숏)을 읽은 결과입니다. 층마다 따로 두던 셋짜리 결과를 이 하나로 씁니다.
 * @details 없는 것과 틀린 것을 가른다. 없으면 부르는 쪽이 필수인지 보고 정한다. 로그를 누가 남기는지는 읽는 함수의 설명이 정한다.
 *          Core 에는 리플렉션(`ENUM()`)이 없어 평범한 enum 이다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief 읽기 한 번의 결과입니다. */
    enum class ReadResult : uint8
    {
        Read = 0, ///< 읽었다
        Missing,  ///< 없다. 필수인지는 부르는 쪽이 정한다
        Invalid,  ///< 있는데 읽지 못했거나 틀렸다
    };
} // namespace sw
