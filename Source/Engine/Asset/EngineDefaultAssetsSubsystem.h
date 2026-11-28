/**
 * @file Engine/Asset/EngineDefaultAssetsSubsystem.h
 * @brief 기동 순서의 EngineDefaultAssets 자리입니다. 엔진 데이터(`EngineDefaultAssets`)를 읽고 엔진 문화권 표 · 문자열을 올리며, 그 데이터를 소유합니다.
 * @details 플레이어 설정(언어)은 이 뒤(`UserSettings`)에 적용되고, 게임은 자기 프로젝트를 위에 올린다. 명령줄 `-language=` 가 있으면 그 언어로 시작한다.
 *          엔진 기본 설정 표(`EngineDefaultSettings<T, kPath>` 로 기본값을 얻는 형식)도 여기서 게임 스레드가 한 번에 읽는다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationChain.h"
#include "Core/Registry/RegistrationSlot.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Content/AssetID.h"
#include "Engine/Serialization/Reference/DataPath.h"

namespace sw
{
    struct EngineDefaultAssets;

    /**
     * @struct EngineDefaultSettingsRegistrar
     * @brief 기동이 읽는 엔진 기본 설정 형식 하나의 정적 등록자입니다(`EngineDefaultSettings<T, kPath>` 가 형식마다 하나 만든다).
     * @details 기본값을 처음 부르는 곳이 렌더 스레드 패킷(디스크 IO 금지)일 수 있어 지연 로드를 두지 않는다. 호스트 이미지의 등록자는 `EngineDefaultAssetsSubsystem::initializeSubsystem`
     *          (게임 스레드)이 사슬에서 걷어 읽고 칸에 건다. 기동 뒤 올리는 모듈의 등록자는 모듈을 올릴 때 다른 등록자 머리와 함께 걷혀(`engine::ModuleRegistrarHeads::_pDefaultSettings`)
     *          같은 길로 읽히고, 모듈을 내리기 전에 떨어진다.
     */
    struct SW_API EngineDefaultSettingsRegistrar
    {
        /** @brief @p path 의 파일을 읽어 그 소유를 돌려줍니다. 못 읽으면(까닭은 읽기가 남긴다) nullptr 입니다. */
        using LoadFunction = shared_ptr<const void> ( * )( const DataPath& path );

        RegistrationSlot<const void>& _slot;          ///< 형식의 칸(`EngineDefaultSettings::get` 이 읽는다)
        DataPath EngineDefaultAssets::*       _pPath; ///< 읽을 파일 칸
        LoadFunction                          _pLoad;
        const EngineDefaultSettingsRegistrar* _pNext;

        EngineDefaultSettingsRegistrar( RegistrationSlot<const void>& slot, DataPath EngineDefaultAssets::* pPath, LoadFunction pLoad );
        EngineDefaultSettingsRegistrar( const EngineDefaultSettingsRegistrar& )            = delete;
        EngineDefaultSettingsRegistrar& operator=( const EngineDefaultSettingsRegistrar& ) = delete;

        /** @brief 아직 아무도 걷지 않은 등록자 사슬입니다(Engine 이미지가 가진다). 걷은 쪽이 비운다. */
        static RegistrationChain<const EngineDefaultSettingsRegistrar>& getChain();
    };

    /**
     * @class EngineDefaultSettings
     * @brief 엔진 기본 설정 형식 @p T 의 기본값 창구입니다. 값은 `EngineDefaultAssets` 의 칸 @p kPath 가 가리키는 파일이다.
     * @details 형식의 .cpp 가 `const T& T::getDefault() { return EngineDefaultSettings<T, &EngineDefaultAssets::_x>::get(); }` 로 쓴다. `get` 이 등록자를 쓰므로
     *          기본값을 얻는 형식은 등록도 함께 생긴다(등록 없이 기본값을 얻는 길이 없다). `T` 는 `[[nodiscard]] bool loadFromAsset( const AssetID& )` 를 둔다.
     *          언리얼 `UDeveloperSettings` 가 기동 때 설정 파일로 CDO 를 채우고 런타임은 CDO 만 읽는 자리와 같다. 형식이 이미 `ReflectedXMLAsset` 을 물려받아(다중 상속 금지) CRTP 바탕 대신 정적 창구로 둔다.
     */
    template <typename T, DataPath EngineDefaultAssets::* kPath>
    class EngineDefaultSettings final
    {
    public:
        EngineDefaultSettings() = delete;

        /** @brief 기동이 읽어 둔 값입니다. 어느 스레드에서도 부른다. 읽기 전이면 폴백 없이 단언한다. */
        static const T& get()
        {
            // 등록자를 런타임에 읽는다. 템플릿 정적 멤버는 쓰는 곳이 없으면 생기지 않고, 링커가 쓰지 않는 것을 버린다.
            const void* const pLoaded = s_registrar._slot.get();
            SW_LOG_ASSERT( pLoaded != nullptr, "Engine default settings are read before EngineDefaultAssets loaded them at startup (%#)", SW_FUNCTION_SIGNATURE );
            return *static_cast<const T*>( pLoaded );
        }

    private:
        static SW_DEFINE_REGISTRATION_SLOT( getSlot, const void, "EngineDefaultSettings" )

            static shared_ptr<const void> load( const DataPath& path )
        {
            shared_ptr<T> pLoaded = make_shared<T>();
            if ( pLoaded->loadFromAsset( AssetID{ path.get() } ) == false )
                return nullptr;
            return pLoaded;
        }

        static const EngineDefaultSettingsRegistrar s_registrar;
    };

    template <typename T, DataPath EngineDefaultAssets::* kPath>
    const EngineDefaultSettingsRegistrar EngineDefaultSettings<T, kPath>::s_registrar{ getSlot(), kPath, &load };

    /**
     * @class EngineDefaultAssetsSubsystem
     * @brief 엔진 데이터와 엔진 문화권 · 문자열, 엔진 기본 설정 표를 올리는 서브시스템입니다.
     */
    class SW_API EngineDefaultAssetsSubsystem : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        static constexpr const utf8* kSubsystemName = "EngineDefaultAssets";

        /** @brief 읽지 않은 표를 만들어 소유합니다. 값은 `initializeSubsystem` 이 데이터에서 읽는다(호스트는 그 전에 표를 범위에 `exposeMember` 로 건다). */
        EngineDefaultAssetsSubsystem();
        ~EngineDefaultAssetsSubsystem() override;

        EngineDefaultAssetsSubsystem( const EngineDefaultAssetsSubsystem& )            = delete;
        EngineDefaultAssetsSubsystem& operator=( const EngineDefaultAssetsSubsystem& ) = delete;

        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override { releaseAllDefaultSettings(); }
        const utf8*             getSubsystemName() const override { return kSubsystemName; }
        span<const utf8* const> getSubsystemDependencies() const override;

        /** @brief 소유한 엔진 기본 에셋입니다(호스트가 범위에 `exposeMember` 로 걸어 서비스 표가 찾는다). */
        EngineDefaultAssets& getDefaultAssets() const { return *_defaultAssets; }

        /**
         * @brief @p pHead 부터 이어진 등록자를 모두 읽어 칸에 겁니다. 하나라도 못 읽으면 오류를 남기고 false 입니다.
         * @details 기동이 호스트 이미지 몫("Engine")을, 모듈을 올리는 길(`engine::registerModuleTypes`)이 그 이미지 몫을 넘긴다.
         */
        [[nodiscard]] bool loadDefaultSettings( string_view moduleName, const EngineDefaultSettingsRegistrar* pHead );
        /** @brief @p moduleName 이 건 기본 설정을 칸에서 떼고 놓습니다. 모듈을 내리기 전에 부른다(값의 소멸 코드가 그 이미지에 있다). */
        void releaseDefaultSettings( string_view moduleName );

        /** @brief 읽어 칸에 건 기본 설정 하나입니다. */
        struct LoadedSettings
        {
            const EngineDefaultSettingsRegistrar* _pRegistrar;
            shared_ptr<const void>                _pValue;
            string                                _moduleName;
        };
        /** @brief 읽어 칸에 건 기본 설정들입니다(진단 · 테스트가 모두 읽었는지 본다). */
        const vector<LoadedSettings>& getLoadedSettings() const { return _listLoadedSettings; }

    private:
        /** @brief 건 기본 설정을 모두 칸에서 떼고 놓습니다. */
        void releaseAllDefaultSettings();

    private:
        unique_ptr<EngineDefaultAssets> _defaultAssets;
        vector<LoadedSettings>          _listLoadedSettings;
    };
} // namespace sw
