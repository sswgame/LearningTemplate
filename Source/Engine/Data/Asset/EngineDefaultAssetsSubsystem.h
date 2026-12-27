/**
 * @file EngineDefaultAssetsSubsystem.h
 * @brief 기동 순서의 EngineDefaultAssets 자리입니다. 엔진 데이터(`EngineDefaultAssets`)를 읽고 엔진 문화권 표 · 문자열을 올리며, 그 데이터를 소유합니다.
 * @details 플레이어 설정(언어)은 이 뒤(`UserSettings`)에 적용되고, 게임은 자기 프로젝트를 위에 올린다. 명령줄 `-language=` 가 있으면 그 언어로 시작한다.
 *          엔진 기본 설정 표(`EngineDefaultSettings<T, kPath>` 로 기본값을 얻는 형식)와 프로세스 설정(`EngineStartupSettings<T, kLoad>`)도 여기서 게임 스레드가 한 번에 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    struct AssetIdentityRules;
    struct EngineDefaultAssets;
    struct EngineDefaultSettingsAutoRegister;

    /**
     * @class EngineDefaultAssetsSubsystem
     * @brief 엔진 데이터와 엔진 문화권 · 문자열, 엔진 기본 설정 표를 올리는 서브시스템입니다.
     */
    class SW_API EngineDefaultAssetsSubsystem : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "EngineDefaultAssets", MemoryTag::Asset );

        /** @brief 읽지 않은 표를 만들어 소유합니다. 값은 `initializeSubsystem` 이 데이터에서 읽는다(호스트는 그 전에 표를 범위에 `exposeMember` 로 건다). */
        EngineDefaultAssetsSubsystem();
        ~EngineDefaultAssetsSubsystem() override;

        EngineDefaultAssetsSubsystem( const EngineDefaultAssetsSubsystem& )            = delete;
        EngineDefaultAssetsSubsystem& operator=( const EngineDefaultAssetsSubsystem& ) = delete;

        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override { releaseAllDefaultSettings(); }
        span<const utf8* const> getSubsystemDependencies() const override;

        /** @brief 소유한 엔진 기본 에셋입니다(호스트가 범위에 `exposeMember` 로 걸어 서비스 표가 찾는다). */
        EngineDefaultAssets& getDefaultAssets() const { return *_defaultAssets; }

        /**
         * @brief 기동이 읽어 둔 설정 값입니다. @p TSlot 은 `EngineDefaultSettings<…>` · `EngineStartupSettings<…>` · `ProjectDevSettings<…>` 입니다. 어느 스레드에서도 부른다.
         * @details 값에 닿는 길은 주인인 이 서브시스템 하나다. 읽기 전이거나 이 프로세스가 읽지 않는 값이면 폴백 없이 멈춘다(`EngineDefaultSettingsAutoRegister::requireLoaded`).
         */
        template <typename TSlot>
        const typename TSlot::Value& getSettings() const
        {
            return TSlot::requireValue();
        }
        /**
         * @brief 이 프로젝트의 에셋 정체성 규칙(`AssetIdentityRules::kConfigFile`)입니다. 소스 트리에서 뜬 프로세스의 기동이 읽어 두고 그 뒤로 바뀌지 않는다. 못 읽으면 기동이 멈춘다.
         * @details 임포터와 에디터의 종류 판정이 원본 확장자(`isImportSource`)를 물을 때 쓴다. 워커에서도 부른다. 패키지(개발 정책 파일이 없다)에서 부르면 멈춘다.
         */
        const AssetIdentityRules& getIdentityRules() const;

        /**
         * @brief @p pHead 부터 이어진 등록자를 모두 읽어 칸에 겁니다. 하나라도 못 읽으면 오류를 남기고 false 입니다.
         * @details 기동이 호스트 이미지 몫("Engine")을, 모듈을 올리는 길(`engine::ModuleRegistrationUtil::registerModuleTypes`)이 그 이미지 몫을 넘긴다.
         */
        [[nodiscard]] bool loadDefaultSettings( string_view moduleName, const EngineDefaultSettingsAutoRegister* pHead );
        /** @brief @p moduleName 이 건 기본 설정을 칸에서 떼고 놓습니다. 모듈을 내리기 전에 부른다(값의 소멸 코드가 그 이미지에 있다). */
        void releaseDefaultSettings( string_view moduleName );

        /** @brief 읽어 칸에 건 기본 설정 하나입니다. 지우면 칸에서 떼고 값을 놓는다. */
        struct LoadedSettings
        {
            const EngineDefaultSettingsAutoRegister* _pAutoRegister;
            shared_ptr<const void>                   _pValue;
            string                                   _moduleName;
            Subscription                             _binding; ///< 칸 걸기. 값보다 뒤에 두어 값을 놓기 전에 칸에서 뗀다
        };
        /** @brief 읽어 칸에 건 기본 설정들입니다(진단 · 테스트가 모두 읽었는지 본다). */
        const vector<LoadedSettings>& getLoadedSettings() const { return _loadedSettingsList; }

    private:
        /** @brief 건 기본 설정을 모두 칸에서 떼고 놓습니다. */
        void releaseAllDefaultSettings();

    private:
        unique_ptr<EngineDefaultAssets> _defaultAssets;
        vector<LoadedSettings>          _loadedSettingsList;

        // 게임 프레임워크도 기동 설정(캐릭터 LOD 표)을 읽어 게임 모듈에 보인다.
        SW_SUBSYSTEM_SLOT( EngineDefaultAssetsSubsystem, Required, GameVisible );
    };
} // namespace sw
