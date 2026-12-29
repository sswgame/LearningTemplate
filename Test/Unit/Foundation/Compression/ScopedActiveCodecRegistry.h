/**
 * @file ScopedActiveCodecRegistry.h
 * @brief 케이스 동안 활성 압축 코덱 레지스트리를 바꿔 끼우고 끝에 되돌리는 테스트 가드입니다(Tests 폴더라 배포에 없다).
 * @details 엔진 서비스가 건 레지스트리는 건드리지 않고 떼어 둔다. 소멸은 선언 반대 순서라 케이스의 구독이 먼저 풀리고 떼어 둔 것이 돌아온다.
 */
#pragma once
#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Unit/Foundation/Compression/CompressionCodecRegistrySubsystemTestAccess.h"

namespace sw::test
{
    struct ScopedActiveCodecRegistry
    {
        CompressionCodecRegistrySubsystem::ScopedActiveSuspension _suspension;   ///< 호스트가 건 레지스트리를 떼어 둔다(소멸할 때 되돌린다)
        Subscription                                              _subscription; ///< 떼어 둔 동안 건 케이스의 레지스트리(먼저 풀린다)

        explicit ScopedActiveCodecRegistry( CompressionCodecRegistrySubsystem* pRegistry )
            : _suspension{ sw::CompressionCodecRegistrySubsystemTestAccess::suspendActive() }
            , _subscription{ sw::CompressionCodecRegistrySubsystemTestAccess::bindActive( pRegistry ) }
        {
        }

        ScopedActiveCodecRegistry( const ScopedActiveCodecRegistry& )            = delete;
        ScopedActiveCodecRegistry& operator=( const ScopedActiveCodecRegistry& ) = delete;
    };
} // namespace sw::test
