/**
 * @file PassExecutorTable.h
 * @brief 패스 종류 → 실행 함수 표입니다. 뷰 패스 실행기(`FrameRecorder`)와 프레임 패스 실행기(`FramePassRecorder`)가 함께 쓴다.
 * @details 패스 종류 표(`RenderPassKindInfo`)는 파이프라인 층이라 실행기 멤버를 모른다. 그래서 칸은 실행기 쪽 표에 두고, 어느 종류가 칸을 가져야 하는지는
 *          그 표의 범위(`isViewPass` · `isFramePass`)가 정한다. 표는 컴파일 시간에 짓고 실행기가 `_bValid` 를 static_assert 로 본다 — 종류를 더하고 칸을 빠뜨리면 빌드가 멈춘다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Renderer/Pipeline/RenderPassKindInfo.h"

namespace sw
{
    /**
     * @struct PassExecutorTable
     * @brief 패스 종류마다 실행 함수(@p TExecutor — 실행기의 멤버 함수 포인터) 칸 하나를 둔 표입니다. 파일 머리말 참고.
     */
    template <typename TExecutor>
    struct PassExecutorTable
    {
        /** @brief 전용 실행이 있는 종류 한 줄입니다. */
        struct Row
        {
            RenderPassKind _type;
            TExecutor      _executor;
        };
        /** @brief 종류 판정(`RenderPassKindInfo` 의 constexpr 멤버)입니다. */
        using KindPredicate = bool ( RenderPassKindInfo::* )() const;

        TExecutor _arrExecutor[kRenderPassKindCount]{};
        bool      _bValid{ true }; ///< 범위 안 종류마다 실행 함수가 하나이고 범위 밖 종류는 칸이 비었다

        /**
         * @brief 표를 짓습니다. @p defaultKind 가 고른 종류는 줄 없이 @p defaultExecutor 를 받고, 그 위에 @p arrRow 를 채운 뒤 범위 @p owns 와 견준다.
         * @details 한 종류를 두 줄에 적거나 기본 칸이 있는 종류에 줄을 또 적으면 무효다(칸 하나에 실행 하나).
         */
        template <size_t N>
        static constexpr PassExecutorTable make( const Row ( &arrRow )[N], KindPredicate owns, KindPredicate defaultKind = nullptr, TExecutor defaultExecutor = nullptr )
        {
            PassExecutorTable table{};
            for ( uint32 index = 0; index < kRenderPassKindCount; ++index )
            {
                if ( defaultKind != nullptr && ( RenderPassKindInfo::find( static_cast<RenderPassKind>( index ) ).*defaultKind )() )
                    table._arrExecutor[index] = defaultExecutor;
            }
            for ( const Row& row : arrRow )
            {
                TExecutor& cell = table._arrExecutor[static_cast<uint32>( row._type )];
                table._bValid   = table._bValid && cell == nullptr && row._executor != nullptr;
                cell            = row._executor;
            }
            for ( uint32 index = 0; index < kRenderPassKindCount; ++index )
            {
                const bool bOwned = ( RenderPassKindInfo::find( static_cast<RenderPassKind>( index ) ).*owns )();
                table._bValid     = table._bValid && ( table._arrExecutor[index] != nullptr ) == bOwned;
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
