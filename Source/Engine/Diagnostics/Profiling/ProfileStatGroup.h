/**
 * @file ProfileStatGroup.h
 * @brief 프로파일 구간의 통계 그룹(`ProfileStatGroup`)과 그 등록 표입니다. 쓰는 쪽은 구간을 등록할 때 그룹을 넘기고(`FrameProfilerSubsystem::registerScope`), 읽는 쪽은 그룹 상수의 주소로 가립니다.
 * @details 장치(`ProcessorType`)는 닫힌 축이고 그룹은 열린 축이다. 새 그룹은 헤더의 상수 선언과 .cpp 의 `SW_DEFINE_PROFILE_STAT_GROUP` 한 줄로 늘고, 읽는 쪽의 switch 는 바뀌지 않는다.
 *          언리얼이 `DECLARE_STATS_GROUP`(그룹)과 stat 이 도는 스레드 · GPU 큐를 따로 두는 것과 같은 자리다. 유니티 `ProfilerCategory` 도 장치와 따로다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Engine/Diagnostics/Profiling/ProfileScopeID.h"

namespace sw
{
    /**
     * @struct ProfileStatGroup
     * @brief 통계 그룹 하나입니다. 이름은 표의 겹침 검사와 표시에만 쓰고, 읽는 쪽은 상수의 주소를 견준다.
     * @details 그룹 상수는 프로세스 수명이어야 한다(엔진 · 게임 모듈의 정적 상수). 프로파일러는 슬롯에 주소와 장치 사본을 들고, 주소는 견주기만 한다.
     */
    struct SW_API ProfileStatGroup
    {
        static constexpr const utf8* kEntryType = "Profile stat group";

        const utf8*   _pName;
        ProcessorType _device;

        const utf8* getEntryName() const { return _pName; }
        /** @brief 등록 목록입니다(등록 순서). 정적 초기화에서만 만진다. */
        static RegistrationList<const ProfileStatGroup>& getEntries();

        static const ProfileStatGroup kSceneService; ///< 씬 서브시스템 하나의 `update` CPU 시간(`GameObjectManager` 가 서비스 이름으로 등록)
        static const ProfileStatGroup kGPUPass;      ///< GPU 패스 하나의 시간(뷰 패스 · 프레임 그래프 패스)
        static const ProfileStatGroup kGPUFrame;     ///< 프레임의 첫 GPU 명령부터 마지막 패스 끝까지
        static const ProfileStatGroup kGPUCompute;   ///< 패스 앞 컴퓨트 구간 전체
    };

    /** @brief `SW_DEFINE_PROFILE_STAT_GROUP` 이 두는 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( ProfileStatGroupAutoRegister, ProfileStatGroup );
} // namespace sw

/**
 * @brief 헤더에 선언한 그룹 상수 @p qualifiedName 을 정의하고 표에 올립니다(.cpp 의 파일 범위, `namespace sw` 안). 그룹 이름은 @p id 글자 그대로입니다.
 * @code
 *     SW_DEFINE_PROFILE_STAT_GROUP( ProfileStatGroup::kGPUPass, GPUPass, ProcessorType::GPU );
 * @endcode
 */
#define SW_DEFINE_PROFILE_STAT_GROUP( qualifiedName, id, device )                        \
    const ::sw::ProfileStatGroup                    qualifiedName{ #id, device };        \
    static const ::sw::ProfileStatGroupAutoRegister sw_profileStatGroupAutoRegister_##id \
    {                                                                                    \
        &( qualifiedName ), ::sw::source_location::current()                             \
    }
