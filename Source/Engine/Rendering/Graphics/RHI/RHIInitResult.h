/**
 * @file RHIInitResult.h
 * @brief RHI 초기화 결과와, "이 기계에서 그 백엔드를 못 돌린다"를 프로세스 밖(테스트, 스크립트)으로 알리는 종료 코드입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "sw/config/ProcessExitCodes.gen.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @brief RHI 초기화 결과입니다. 실패가 환경 탓(이 빌드나 드라이버에 없다)인지, 결함일 수 있는지를 가릅니다.
     * @details 테스트 · 시나리오 실행은 로그 문구가 아니라 이 값에서 나온 종료 코드(`kRHIUnusableHereExitCode`)로 해당 백엔드를 건너뜁니다.
     */
    ENUM()
    enum class RHIInitResult : uint8
    {
        NotStarted,        ///< 아직 초기화하지 않았습니다(헤드리스 작업이거나 RHI 앞 단계에서 실패했습니다)
        Succeeded,         ///< 디바이스가 생성됐습니다
        BackendNotBuilt,   ///< 이 빌드나 플랫폼에 그 백엔드가 없습니다(리눅스의 DX12, DX11, Shipping 이 링크하지 않은 백엔드). 환경 문제입니다
        DriverUnsupported, ///< 드라이버가 백엔드에 필요한 기능을 제공하지 않습니다(GL 의 `GL_ARB_gl_spirv`, WSLg Mesa). 환경 문제입니다
        DeviceUnsupported, ///< 휴대 기기의 GPU 가 하한(docs/agents/Platform.md 필수 기능 표)에 못 미칩니다. 지원하지 않는 기기이고 환경 문제입니다(Android Vulkan)
        Failed,            ///< 그 밖의 실패입니다. 결함일 수 있습니다
    };

    /** @brief RHI 기동 단계의 서브시스템 이름입니다(`RHISubsystem::kSubsystemName`). 렌더러를 모르는 층이 "이 단계보다 먼저" 를 적을 때 씁니다(`HeadlessSubsystem`). */
    inline constexpr const utf8* kRHISubsystemName = "RHI";

    /** @brief App 이 "이 기계에서 그 백엔드를 못 돌린다"로 끝날 때의 종료 코드입니다(automake 와 CTest `SKIP_RETURN_CODE` 의 건너뜀 관례). */
    inline constexpr int32 kRHIUnusableHereExitCode = static_cast<int32>( ProcessExitCode::RHIUnusableHere ); // 값은 종료 코드 표(ProcessExitCodes.json)
} // namespace sw
