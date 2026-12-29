/**
 * @file OutputCleanupSubsystem.h
 * @brief 실행 산출물 폴더(`<Bin>` 아래 종류별 폴더)에서 오래된 것을 지웁니다 — 시나리오 실행 · 로그 · 스크린샷 · 트레이스 · 버그 · 크래시 보고 · 실패한 테스트 실행.
 * @details 개발 도구다 — 산출물 폴더는 실행 파일 옆의 개발 산출물 자리이고 배포 빌드는 이 단위(DevTools)를 짓지 않는다. 언리얼 `FMaintenance::DeleteOldLogs` 와 같은 자리다. 지우는 쪽이 없어 실행마다 쌓였다(자동화 실행 폴더만 100 GB 넘게). 무엇을 몇 개 남길지 · 최소 나이 · 버릴 자리는 데이터(`Config/Dev/DevConfig.json:_outputCleanup`)가 정하고,
 *          최근에 바뀐 것은 지우지 않는다. 나란히 도는 다른 프로세스(ctest 의 백엔드 넷)의 폴더를 건드리지 않으려는 것이다.
 *          버릴 것은 먼저 이 프로세스의 더미 `<Bin>/.Trash/<파일 세션 id>` 로 옮기고(이름만 바꿔 곧바로 끝난다) 지우기는 자기 스레드가 뒤에서 한다 — 기동을 늦추지 않고
 *          공용 일꾼을 붙잡지 않는다. 더미 경로는 옮기기 전에 파일 세션 기록(`kTrashRecordFileName`)에 적고, 지우다 끝난 프로세스의 더미는 다음 기동이 그 세션의 잠금을 쥔 채
 *          거둔다(`removeAbandonedTrashFolders` — 잠금을 잡은 한 프로세스만 지운다). 셰이더 캐시 · 에디터 상태 · 사용자 설정은 보지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/System/Config/ConfigFileID.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class StopToken;

    /** @class OutputCleanupSubsystem @brief 오래된 실행 산출물을 지우는 서브시스템입니다. */
    REFLECT()
    class SW_DEV_TOOLS_API OutputCleanupSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY();

        SW_SUBSYSTEM_NAME( "OutputCleanup", MemoryTag::EngineMisc );

        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override;
        span<const utf8* const> getSubsystemDependencies() const override;

        // 규칙 파일(`Config/Dev/DevConfig.json:_outputCleanup`)의 스키마다 — 키는 칸 이름 그대로(`JSONSerializer`). 중첩 반사 형식은 public 으로만 반사한다(CppStyle "Reflection"),
        // 그래서 테스트도 friend 없이 이름을 본다.
        // 짧은 이름은 레지스트리 전역에서 하나여야 해서 `Retention` 을 붙인다.
        /** @brief 폴더 하나의 보존 규칙입니다. `_bPerChild` 면 그 아래 폴더마다(시나리오마다) 따로 센다. */
        REFLECT()
        struct RetentionRule
        {
            REFLECT_BODY();

            PROPERTY( Required )
            string _folder;
            PROPERTY( Required )
            uint32 _keepCount{ 0 };
            PROPERTY( Required )
            bool _bPerChild{ false }; ///< 그 아래 폴더마다 따로 센다
        };
        /** @brief 규칙 파일 전체입니다. */
        REFLECT()
        struct RetentionSettings
        {
            REFLECT_BODY();

            static constexpr ConfigFileID<RetentionSettings> kConfigFile{ kDevConfigFile, "_outputCleanup" };

            PROPERTY( Required, Min = 0 )
            int64 _minAgeSeconds{ 0 }; ///< 이보다 최근에 바뀐 것은 지우지 않는다 — 나란히 도는 프로세스의 것일 수 있다. 0 이면 방금 쓴 것까지 지운다(음수는 `Min` 이 거절한다)
            PROPERTY( Required )
            string _trashFolder; ///< 버릴 것을 먼저 옮기는 자리 — 지우기는 뒤에서, 다음 기동이 남은 것을 이어 지운다
            PROPERTY( Required )
            uint32 _defaultKeepCount{ 0 }; ///< 제 규칙이 없는 산출물 폴더(`constant::path::kListOutputFolder`)에 남기는 수 — 폴더를 더할 때 규칙을 함께 적지 않아도 쌓이지 않는다
            PROPERTY( Required )
            vector<RetentionRule> _listRule; ///< 기본과 다르게 남기는 폴더만 적는다

            /** @brief 규칙 폴더가 모두 산출물 폴더(또는 그 아래)이고 버릴 자리가 점 폴더인지 봅니다(`ConfigSubsystem::readConfig` 가 부른다). */
            void validate( ValidationContext& context ) const;
            /** @brief 적용할 규칙 전부입니다 — 적은 규칙에, 제 규칙이 없는 산출물 폴더마다 `_defaultKeepCount` 규칙을 더한다. */
            vector<RetentionRule> makeFolderRules() const;
        };

        /** @brief 파일 세션 폴더 안의 버릴 더미 기록입니다 — 더미 경로 한 줄. 남아 있으면 그 세션 폴더도 남아 다음 기동이 더미를 거둔다. 값 상수라 공개한다(테스트가 같은 이름의 기록을 쓴다). */
        static constexpr const utf8* kTrashRecordFileName = "OutputTrash";

    private:
        /** @brief 규칙 @p settings 대로 오래된 산출물을 이 프로세스의 더미로 옮기고 더미를 비웁니다(일꾼 스레드 본문). */
        static void run( const RetentionSettings& settings, const StopToken& stopToken );
        /**
         * @brief @p sessionsRoot 아래 주인이 끝난 파일 세션의 더미 기록을 그 세션의 잠금을 쥔 채 거둡니다 — 기록에 적힌 버릴 자리 @p trashRoot 아래 더미만 지운다.
         * @details 둘이 한 더미를 함께 지우면 한쪽이 "비어 있지 않음" 으로 진다. 잠금을 잡은 한 프로세스만 지운다. 멈추라 하면 남은 더미를 다음 기동에 둔다. 테스트는 개발 메서드로 부른다.
         */
        FUNCTION( TestCallable )
        static void removeAbandonedTrashFolders( const AbsolutePath& sessionsRoot, const AbsolutePath& trashRoot, const StopToken& stopToken );

        thread _worker; ///< 지우는 스레드 — 종료가 멈추라 하고 합류한다
    };
} // namespace sw
