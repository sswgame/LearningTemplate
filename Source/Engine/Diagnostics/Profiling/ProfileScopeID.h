/**
 * @file ProfileScopeID.h
 * @brief 계측 지점 하나의 등록 결과(`ProfileScopeID`)입니다. 구간 값을 칸으로 드는 헤더는 `FrameProfilerSubsystem.h` 대신 이것만 include 합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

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
     * @enum ProfileDevice
     * @brief 구간의 시간을 잰 장치입니다. 그룹(`ProfileStatGroup`)이 들고, 그룹 없는 구간은 CPU 입니다. 에디터 프로파일러는 이 값으로 CPU · GPU 표를 가른다.
     * @details 닫힌 축이라 열거로 둔다. 무엇을 재는지(패스 · 프레임 합계 · 서비스)는 열린 축이라 등록 표의 그룹이 든다. 카운터는 쌓는 함수(`addCount`)가 따로 표시한다.
     */
    ENUM()
    enum class ProfileDevice : uint8
    {
        CPU, ///< CPU 시간 구간(`SW_PROFILE_SCOPE`)과 카운터
        GPU, ///< GPU 타임스탬프 구간
    };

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
