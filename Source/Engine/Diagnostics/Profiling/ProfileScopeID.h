/**
 * @file ProfileScopeID.h
 * @brief 계측 지점 하나의 등록 결과(`ProfileScopeID`)입니다. 구간 값을 칸으로 드는 헤더는 `FrameProfilerSubsystem.h` 대신 이것만 include 합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Base/EngineConstants.h"

/**
 * @brief 외부 프로파일러 출력이 이 빌드에 컴파일되는지 나타냅니다. Shipping 에서는 0 입니다(계측 매크로가 출력을 묻지도 않는다).
 * @details `ProfileScopeID` 의 칸(`_pSite`)이 이 값으로 갈려 정의를 여기 둔다. 출력 헤더(`ProfilerBackend.h`)는 이 헤더를 포함해 같은 값을 본다.
 *          그래서 구간 값을 칸으로 드는 헤더(게임 오브젝트 매니저)가 출력 · 태스크 훅 헤더 사슬을 끌지 않는다.
 *          Tracy 가 이 빌드에 링크되었는지는 따로입니다(`TracyProfilerBackend::isCompiled`). 링크하지 않은 개발 빌드는 출력 자리만 있고 비어 있습니다.
 */
#if defined( SW_SHIPPING )
    #define SW_PROFILER_BACKEND_COMPILED 0
#else
    #define SW_PROFILER_BACKEND_COMPILED 1
#endif

namespace sw
{
    struct ProfileZoneSite;  // 포인터로만 든다(정의는 `IProfilerGPUTimeline.h`)
    struct ProfileStatGroup; // 포인터로만 든다(정의는 `ProfileStatGroup.h`)

    /**
     * @struct ProfileScopeID
     * @brief 계측 지점 하나의 등록 결과입니다 — `FrameProfilerSubsystem` 표의 슬롯과 외부 출력의 지점. 매크로가 static 으로 한 번 받습니다.
     * @details 기본값은 "어디에도 쌓이지 않는 지점" 입니다 — 0 이 기본이면 등록하지 못한 칸이 슬롯 0 의 구간에 섞인다.
     */
    struct ProfileScopeID
    {
        uint32 _slot{ constant::invalid_index::kUint32 }; ///< `FrameProfilerSubsystem` 슬롯(없으면 `kInvalidSlot`)
#if SW_PROFILER_BACKEND_COMPILED
        const ProfileZoneSite* _pSite{ nullptr }; ///< 외부 출력 지점(프로세스 수명, 없으면 nullptr)
#endif
    };
} // namespace sw
