/**
 * @file PassExecutorTable.h
 * @brief 실행 원형 이름 → 실행 함수 표입니다. 뷰 패스 실행기(`FrameRecorder`)와 프레임 패스 실행기(`FramePassRecorder`)가 함께 쓴다.
 * @details 패스 종류 표(`RenderPassKindInfo`)는 파이프라인 층의 데이터라 실행기 멤버를 모른다. 그래서 종류의 줄은 원형 이름만 적고(`RenderPassKindInfo::getExecutorName`),
 *          이름과 함수의 짝은 실행기 쪽 표가 든다. 종류를 더해도 있는 원형을 쓰면 이 표를 고치지 않는다(종류의 줄은 XML 이다).
 *          줄 이름은 컴파일 때 해시로 바꿔 두고, 조회는 종류의 줄이 적은 이름의 해시를 원형 수만큼 견준다(프레임마다 글을 견주지 않는다).
 *          줄이 적은 이름이 표에 없으면 `find` 가 nullptr 를 돌려주고 실행기가 오류로 멈춘다. 단위 테스트(`PassKindExecutorTest`)가 배포 표의 모든 종류를 GPU 없이 본다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Renderer/Pipeline/RenderPassKindInfo.h"

namespace sw
{
    /**
     * @struct PassExecutorTable
     * @brief 실행 원형 줄(@p TExecutor — 실행기의 멤버 함수 포인터)의 표에서 패스 종류의 실행 함수를 찾습니다. 파일 머리말 참고.
     */
    template <typename TExecutor>
    struct PassExecutorTable
    {
        /** @brief 실행 원형 한 줄입니다(이름은 패스 종류 표의 `_executor` 칸과 같은 글이다, 대소문자 무시). */
        struct Row
        {
            const utf8* _pName;
            NameHash    _nameHash;
            TExecutor   _executor;

            template <size_t N>
            constexpr Row( const utf8 ( &name )[N], TExecutor executor ) noexcept
                : _pName{ name }
                , _nameHash{ hashed_string::computeHash( string_view{ name, N - 1 } ) }
                , _executor{ executor }
            {
            }
        };
        /** @brief 종류 판정(`RenderPassKindInfo` 의 멤버)입니다. */
        using KindPredicate = bool ( RenderPassKindInfo::* )() const;

        /** @brief 줄마다 함수가 있고 이름이 겹치지 않으면 true 입니다(실행기가 static_assert 로 본다 — 겹친 이름은 뒤 줄을 가린다). */
        template <size_t N>
        static constexpr bool hasUniqueRows( const Row ( &arrRow )[N] )
        {
            for ( size_t rowIndex = 0; rowIndex < N; ++rowIndex )
            {
                if ( arrRow[rowIndex]._executor == nullptr )
                    return false;
                for ( size_t earlierIndex = 0; earlierIndex < rowIndex; ++earlierIndex )
                {
                    if ( arrRow[earlierIndex]._nameHash == arrRow[rowIndex]._nameHash )
                        return false;
                }
            }
            return true;
        }

        /**
         * @brief 종류 @p info 의 실행 함수입니다. 범위 @p owns 밖의 종류는 nullptr 입니다(다른 실행기의 것). 패스마다 부른다.
         * @details 줄이 원형 이름을 적었으면 @p arrRow 에서 찾고, 적지 않은 종류 가운데 @p defaultKind 가 고른 것은 @p defaultExecutor 를 받는다.
         *          범위 안인데 nullptr 이면 줄이 적은 이름이 표에 없는 것이다 — 부르는 쪽이 오류로 알린다.
         */
        template <size_t N>
        static TExecutor find( const Row ( &arrRow )[N], const RenderPassKindInfo& info, KindPredicate owns, KindPredicate defaultKind = nullptr, TExecutor defaultExecutor = nullptr )
        {
            if ( ( info.*owns )() == false )
                return nullptr;
            const hashed_string& executorName = info.getExecutorName();
            if ( executorName.empty() )
                return ( defaultKind != nullptr && ( info.*defaultKind )() ) ? defaultExecutor : nullptr;
            const NameHash nameHash = executorName.getHash();
            for ( const Row& row : arrRow )
            {
                if ( row._nameHash == nameHash )
                    return row._executor;
            }
            return nullptr;
        }
    };
} // namespace sw
