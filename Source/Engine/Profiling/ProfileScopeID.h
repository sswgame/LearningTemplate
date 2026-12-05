/**
 * @file ProfileScopeID.h
 * @brief 계측 지점 하나의 등록 결과(`ProfileScopeID`)입니다. 구간 값을 칸으로 드는 헤더는 `FrameProfilerSubsystem.h` 대신 이것만 include 합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"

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
    struct ProfileZoneSite; // 포인터로만 든다(정의는 `IProfilerGPUTimeline.h`)

    /**
     * @enum ProfileScopeKind
     * @brief 구간이 무엇을 재는지입니다. 쓰는 쪽이 등록할 때 밝히고(`FrameProfilerSubsystem::registerScope`), 읽는 쪽(GPU 시간 표 · 에디터 프로파일러)은 이 값으로만 가릅니다.
     * @details 구간 이름은 표시 라벨일 뿐이다. 이름 앞머리로 가르면 프레임 합계 · 컴퓨트 합계가 패스 행에 섞인다.
     *          언리얼 `SCOPED_GPU_STAT` 의 통계 그룹, 유니티 `ProfilerRecorder` 의 `ProfilerCategory` 자리. 카운터는 쌓는 함수(`addCount`)가 따로 표시한다.
     */
    enum class ProfileScopeKind : uint8
    {
        CPU,             ///< CPU 시간 구간(`SW_PROFILE_SCOPE`)과 카운터
        CPUSceneService, ///< 씬 서브시스템 하나의 `update` CPU 시간(`GameObjectManager` 가 서비스 이름으로 등록)
        GPUPass,         ///< GPU 패스 하나의 시간(뷰 패스 · 프레임 그래프 패스)
        GPUFrame,        ///< 프레임의 첫 GPU 명령부터 마지막 패스 끝까지
        GPUCompute,      ///< 패스 앞 컴퓨트 구간 전체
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
