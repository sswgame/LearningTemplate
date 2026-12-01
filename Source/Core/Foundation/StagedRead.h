/**
 * @file StagedRead.h
 * @brief 형식 있는 읽기를 새 값에 하고, 다 읽었을 때만 대상으로 옮기는 함수입니다.
 * @details 대상에 바로 읽으면 틀린 칸에서 멈출 때 앞 칸만 바뀐 값이 남고, 먼저 비우면 실패한 다시 읽기가 쓰던 값을 지운다.
 *          언리얼 재가져오기(reimport)가 실패하면 옛 에셋을 그대로 두는 것과 같은 꼴이다. 형식을 지운 칸(`void*`)에 읽는 층에는 대상 객체 대신 이 함수가 만든 새 값을 넘긴다.
 */
#pragma once

#include "Core/Foundation/Macros.h"

#include <type_traits>
#include <utility>

namespace sw
{
    /**
     * @struct StagedRead
     * @brief 읽을 형식마다 주인이 달라 멤버로 붙일 곳이 없는 템플릿 하나라 정적 함수로 둔다.
     */
    struct SW_API StagedRead
    {
        /**
         * @brief @p fnRead 로 `T{}` 에 읽고, 참이면 @p outTarget 으로 옮깁니다. 거짓이면 @p outTarget 은 부르기 전 값 그대로입니다.
         * @param fnRead `bool( T& staged )`. 읽기 · 검사 · 읽은 뒤 단계를 모두 @p staged 에 한다.
         */
        template <typename T, typename TRead>
        [[nodiscard]] static bool into( T& outTarget, const TRead& fnRead )
        {
            static_assert( std::is_move_assignable_v<T>, "a staged read builds T{} and moves it into the target" );
            T staged{}; // 기본 생성은 형식 특성으로 묻지 않는다. 빈 값을 읽기에만 열려고 생성자를 private 으로 두고 `friend struct StagedRead;` 하는 형식(EngineDefaultAssets)이 있다
            if ( fnRead( staged ) == false )
                return false;
            outTarget = std::move( staged );
            return true;
        }
    };
} // namespace sw
