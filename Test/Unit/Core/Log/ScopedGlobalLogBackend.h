/**
 * @file ScopedGlobalLogBackend.h
 * @brief 스코프 동안 전역 로그 백엔드를 테스트 백엔드로 바꿔 끼우고 끝에서 호스트 백엔드를 되돌리는 가드입니다(Tests 폴더라 배포에 없다).
 * @details `SW_LOG_*` 가 그 백엔드로 들어간다. 백엔드보다 나중에 만든다(소멸이 거꾸로라 백엔드보다 먼저 풀린다).
 */
#pragma once
#include "Core/Log/Logger.h"

#include "Unit/Core/Log/LoggerTestAccess.h"

namespace sw::test
{
    class ScopedGlobalLogBackend
    {
    public:
        explicit ScopedGlobalLogBackend( ILogBackend& backend )
            : _suspension{ sw::LoggerTestAccess::suspendGlobalBackend() }
            , _subscription{ Logger::registerGlobalBackend( &backend ) }
        {
        }

        ScopedGlobalLogBackend( const ScopedGlobalLogBackend& )            = delete;
        ScopedGlobalLogBackend& operator=( const ScopedGlobalLogBackend& ) = delete;

    private:
        Logger::GlobalBackendSuspension   _suspension;   ///< 호스트 백엔드를 떼어 둔다(소멸할 때 되돌린다)
        Logger::GlobalBackendSubscription _subscription; ///< 떼어 둔 동안 건 백엔드(먼저 풀린다)
    };
} // namespace sw::test
