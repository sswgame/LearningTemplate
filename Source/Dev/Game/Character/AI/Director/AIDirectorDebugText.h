/**
 * @file AIDirectorDebugText.h
 * @brief AI 감독의 디버그 설명 글입니다. 감독의 공개 읽기만 쓴다.
 * @details 설명 글은 개발 전용이라 감독(런타임) 멤버로 두지 않는다. 언리얼 Gameplay Debugger 카테고리가 대상 형식 밖 개발 모듈에서 공개 상태를 읽어 줄을 적는 자리다.
 */
#pragma once
#include "Core/Container/string.h"

namespace sw
{
    class AIDirector;

    /** @struct AIDirectorDebugText @brief AI 감독의 상태를 사람이 읽는 글로 씁니다. */
    struct AIDirectorDebugText
    {
        /**
         * @brief "왜 지금 이 단계와 이 항목인가"에 답하는 글을 @p outText 에 씁니다.
         * @details 단계, 긴장도, 나가는 전환마다 막은 절, 풀마다 항목의 `+`/`-` 와 까닭(`AIDirectorBlock`)을 담는다. 초기화 전이면 한 줄로 알린다.
         */
        static void describe( const AIDirector& director, string& outText );
        /** @brief 최근 사건(`AIDirector::getTrace`)을 시간 순으로 한 줄씩 @p outText 에 씁니다. */
        static void describeTrace( const AIDirector& director, string& outText );
    };
} // namespace sw
