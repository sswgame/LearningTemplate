#include "pch.h"

#include "Core/Concurrency/DiskIOForbiddenScope.h"

namespace sw
{
    namespace
    {
        /** @brief 이 스레드가 디스크 IO 를 금지한 구간 안인가입니다. */
        thread_local bool t_bDiskIOForbidden{ false };

        /** @brief 금지 깃발을 @p bForbidden 으로 바꾸고 앞 값을 돌려줍니다. 두 범위 객체가 들어갈 때 걸고 나올 때 앞 값으로 되돌린다. */
        bool exchangeDiskIOForbidden( const bool bForbidden )
        {
            const bool bOuter  = t_bDiskIOForbidden;
            t_bDiskIOForbidden = bForbidden;
            return bOuter;
        }
    } // namespace

    DiskIOForbiddenScope::DiskIOForbiddenScope()
        : _bOuter{ exchangeDiskIOForbidden( true ) }
    {
    }

    DiskIOForbiddenScope::~DiskIOForbiddenScope()
    {
        (void)exchangeDiskIOForbidden( _bOuter );
    }

    bool DiskIOForbiddenScope::isActive()
    {
        return t_bDiskIOForbidden;
    }

    DiskIOAllowedScope::DiskIOAllowedScope()
        : _bOuter{ exchangeDiskIOForbidden( false ) }
    {
    }

    DiskIOAllowedScope::~DiskIOAllowedScope()
    {
        (void)exchangeDiskIOForbidden( _bOuter );
    }
} // namespace sw
