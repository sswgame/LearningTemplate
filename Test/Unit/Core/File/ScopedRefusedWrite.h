/**
 * @file ScopedRefusedWrite.h
 * @brief 범위 동안 한 경로만 쓰기를 거절하는 쓰기 게이트 테스트 도우미입니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/File/FileWriteTarget.h"
#include "Core/File/PathUtil.h"

namespace sw::test
{
    /**
     * @brief 범위 동안 @p refusedPath 하나만 쓰기를 거절합니다(`AccessDenied`). 다른 경로는 허락한다.
     * @details `FileWritePolicy::registerWriteFilter` 는 함수 포인터만 받아 경로를 정적 칸에 둔다. 칸은 프로세스에 하나라 이 범위도 한 번에 하나다(둘째 등록은 단언).
     */
    class ScopedRefusedWrite final
    {
    public:
        explicit ScopedRefusedWrite( string refusedPath )
            : _subscription{ bind( std::move( refusedPath ) ) }
        {
        }

        ~ScopedRefusedWrite() { _s_refusedPath.clear(); }

        ScopedRefusedWrite( const ScopedRefusedWrite& )            = delete;
        ScopedRefusedWrite& operator=( const ScopedRefusedWrite& ) = delete;

    private:
        static FileWritePolicy::WriteFilterSubscription bind( string refusedPath )
        {
            _s_refusedPath = std::move( refusedPath ); // 게이트를 걸기 전에 둔다 — 건 순간부터 다른 스레드의 쓰기가 묻는다
            return FileWritePolicy::registerWriteFilter( &reject );
        }

        static expected<void> reject( const FileWriteTarget& target )
        {
            const string_view path = target.getPath().str();
            if ( PathUtil::isSameDiskPath( path, _s_refusedPath ) )
                return sw::unexpected( Error{ Error::Type::AccessDenied, "refused by the test", path } );
            return {};
        }

    private:
        static inline string                     _s_refusedPath{};
        FileWritePolicy::WriteFilterSubscription _subscription;
    };
} // namespace sw::test
