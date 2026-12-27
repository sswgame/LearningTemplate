/**
 * @file PassExecutorTable.h
 * @brief 실행 원형 이름 → 실행 함수 표입니다. 뷰 패스 실행기(`FrameRecorder`)와 프레임 패스 실행기(`FramePassRecorder`)가 함께 쓴다.
 * @details 패스 종류 표(`RenderPassKindInfo`)는 파이프라인 층이라 실행기 멤버를 모른다. 그래서 종류의 줄은 원형 이름만 적고(`RenderPassKindInfo::getExecutorName`),
 *          이름과 함수의 짝은 실행기 쪽 표가 든다. 종류를 더해도 있는 원형을 쓰면 이 표를 고치지 않는다.
 *          표는 컴파일 시간에 짓고 실행기가 `_bValid` 를 static_assert 로 본다 — 줄이 적은 이름이 표에 없거나, 원형을 두 번 적거나, 아무 종류도 쓰지 않는 원형이 남으면 빌드가 멈춘다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Renderer/Pipeline/RenderPassKindInfo.h"

namespace sw
{
    /**
     * @struct PassExecutorTable
     * @brief 패스 종류마다 실행 함수(@p TExecutor — 실행기의 멤버 함수 포인터) 칸 하나를 둔 표입니다. 칸은 종류의 줄이 적은 원형 이름으로 채운다. 파일 머리말 참고.
     */
    template <typename TExecutor>
    struct PassExecutorTable
    {
        /** @brief 실행 원형 한 줄입니다(이름은 패스 종류 표의 `executor` 칸과 같은 글이다). */
        struct Row
        {
            const utf8* _pName;
            TExecutor   _executor;
        };
        /** @brief 종류 판정(`RenderPassKindInfo` 의 constexpr 멤버)입니다. */
        using KindPredicate = bool ( RenderPassKindInfo::* )() const;

        TExecutor _arrExecutor[kRenderPassKindCount]{};
        bool      _bValid{ true }; ///< 범위 안 종류마다 실행 함수가 하나이고 범위 밖 종류는 칸이 비었다. 원형 이름은 겹치지 않고 모두 쓰인다

        /**
         * @brief 표를 짓습니다. 범위 @p owns 안의 종류마다 줄이 적은 원형 이름을 @p arrRow 에서 찾아 칸을 채운다. 이름을 적지 않은 종류 가운데 @p defaultKind 가 고른 것은 @p defaultExecutor 를 받는다.
         * @details 범위 안 종류가 칸을 얻지 못하면(모르는 이름 · 이름도 기본 칸도 없음) 무효다. 범위 밖 종류는 이름이 있어도 다른 실행기의 것이라 칸을 비워 둔다.
         */
        template <size_t N>
        static constexpr PassExecutorTable make( const Row ( &arrRow )[N], KindPredicate owns, KindPredicate defaultKind = nullptr, TExecutor defaultExecutor = nullptr )
        {
            PassExecutorTable table{};
            bool              arrRowUsed[N]{};
            for ( size_t rowIndex = 0; rowIndex < N; ++rowIndex )
            {
                table._bValid = table._bValid && arrRow[rowIndex]._pName != nullptr && arrRow[rowIndex]._executor != nullptr;
                for ( size_t earlierIndex = 0; earlierIndex < rowIndex && table._bValid; ++earlierIndex )
                {
                    table._bValid = string_view{ arrRow[rowIndex]._pName } != string_view{ arrRow[earlierIndex]._pName };
                }
            }
            if ( table._bValid == false )
                return table;
            for ( uint32 index = 0; index < kRenderPassKindCount; ++index )
            {
                const RenderPassKindInfo& info = RenderPassKindInfo::find( static_cast<RenderPassKind>( index ) );
                if ( ( info.*owns )() == false )
                    continue;
                const utf8* const pName = info.getExecutorName();
                TExecutor&        cell  = table._arrExecutor[index];
                if ( pName == nullptr )
                {
                    if ( defaultKind != nullptr && ( info.*defaultKind )() )
                        cell = defaultExecutor;
                }
                else
                {
                    for ( size_t rowIndex = 0; rowIndex < N; ++rowIndex )
                    {
                        if ( string_view{ arrRow[rowIndex]._pName } != string_view{ pName } )
                            continue;
                        cell                 = arrRow[rowIndex]._executor;
                        arrRowUsed[rowIndex] = true;
                    }
                }
                table._bValid = table._bValid && cell != nullptr;
            }
            for ( const bool bUsed : arrRowUsed )
            {
                table._bValid = table._bValid && bUsed;
            }
            return table;
        }

        /** @brief 종류 @p type 의 실행 함수입니다(배열 칸 하나). 범위 밖 종류는 오류로 멈춘다(`RenderPassKindInfo::reportOutOfRange`). 표 줄을 거치지 않고 열거 값으로 바로 읽는다(패스마다 부른다). */
        constexpr TExecutor find( RenderPassKind type ) const
        {
            const uint32 index = static_cast<uint32>( type );
            if ( index >= kRenderPassKindCount )
                RenderPassKindInfo::reportOutOfRange( index );
            return _arrExecutor[index];
        }
    };
} // namespace sw
