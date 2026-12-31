/**
 * @file ScopedFrameProfile.h
 * @brief 스코프 경과를 재는 RAII(`ScopedFrameProfile`)와 구간 매크로의 공통 몸통입니다.
 * @details 구간을 여는 데 필요한 것은 지점(`ProfileScopeID`)뿐이라 프로파일러 헤더와 나눈다. 에디터 View 는 프로파일러를 보지 못하지만(`[panelViewGuard]`)
 *          제 그리기 구간은 이 헤더로 연다(`SW_EDITOR_PROFILE_SCOPE`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Diagnostics/Profiling/ProfileScopeID.h"

namespace sw
{
    class IProfilerBackend;

    /**
     * @class ScopedFrameProfile
     * @brief 스코프 경과를 FrameProfilerSubsystem 에 더하는 RAII 도우미입니다.
     */
    class SW_API ScopedFrameProfile final
    {
    public:
        /** @brief 계측이 켜져 있을 때만 시작 시각을 읽고, 외부 출력이 있으면 그 구간을 엽니다. */
        explicit ScopedFrameProfile( const ProfileScopeID& scopeID ) noexcept;
        /** @brief 경과를 슬롯에 더하고 외부 구간을 닫습니다. */
        ~ScopedFrameProfile() noexcept;

        ScopedFrameProfile( const ScopedFrameProfile& )            = delete;
        ScopedFrameProfile& operator=( const ScopedFrameProfile& ) = delete;

    private:
        uint64 _startNanos;
#if SW_PROFILER_BACKEND_COMPILED
        int64             _startIdleWorkerNanos; ///< 구간을 열 때의 `TaskSubsystem::getWorkerIdleNanos`
        IProfilerBackend* _pBackend;             ///< 구간을 연 출력(닫을 때 같은 출력으로 닫는다). 없으면 nullptr
        uint64            _zoneToken;            ///< 그 출력이 돌려준 구간 값
#endif
        uint32 _slot;
        uint16 _depth; ///< 이 스레드에서 이 구간을 감싼 계측 구간 수(타임라인의 겹)
    };
} // namespace sw

// 엔진 · 에디터 구간 매크로가 함께 펼치는 몸통이다. 지점을 등록하는 함수만 다르다(에디터 모듈은 엔진 내부 서비스 테이블을 못 부른다, `ScopedEditorProfile.h`).
#define SW_PROFILE_SCOPE_INTERNAL( registerSite, name )                                             \
    static const ::sw::ProfileScopeID SW_CONCAT( swProfileSlot_, __LINE__ ) = registerSite( name ); \
    ::sw::ScopedFrameProfile          SW_CONCAT( swProfileScope_, __LINE__ )                        \
    {                                                                                               \
        SW_CONCAT( swProfileSlot_, __LINE__ )                                                       \
    }
