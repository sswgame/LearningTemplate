/**
 * @file Engine/Asset/EngineDefaultAssetsSubsystem.h
 * @brief 기동 순서의 EngineDefaultAssets 자리입니다. 엔진 데이터(`EngineDefaultAssets`)를 읽고 엔진 문화권 표 · 문자열을 올리며, 그 데이터를 소유합니다.
 * @details 플레이어 설정(언어)은 이 뒤(`UserSettings`)에 적용되고, 게임은 자기 프로젝트를 위에 올린다. 명령줄 `-language=` 가 있으면 그 언어로 시작한다.
 *          엔진 기본 설정 표(`SW_ENGINE_DEFAULT_SETTINGS` 로 등록한 형식)도 여기서 게임 스레드가 한 번에 읽는다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationSlot.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Content/AssetID.h"
#include "Engine/Serialization/Reference/DataPath.h"

namespace sw
{
    struct EngineDefaultAssets;

    /**
     * @struct EngineDefaultSettingsRegistrar
     * @brief 기동이 읽는 엔진 기본 설정 형식 하나의 정적 등록자입니다(`SW_ENGINE_DEFAULT_SETTINGS` 가 만든다).
     * @details 기본값을 처음 부르는 곳이 렌더 스레드 패킷(디스크 IO 금지)일 수 있어 지연 로드를 두지 않는다. 등록한 형식은 `EngineDefaultAssetsSubsystem::initializeSubsystem`
     *          (게임 스레드)이 모두 읽어 칸(`RegistrationSlot`)에 걸고, `getDefault` 는 칸만 읽는다. 읽기 전에 부르면 폴백 없이 단언한다.
     *          언리얼 `UDeveloperSettings` 가 기동 때 설정 파일로 CDO 를 채우고 런타임은 CDO 만 읽는 자리와 같다.
     *          사슬은 엔진 이미지 안 형식만 쓴다. 기동 뒤에 올리는 모듈의 등록자는 읽히지 않고, 내려가는 이미지는 사슬에 남기지 않는다(`RegistrationChain`).
     */
    struct SW_API EngineDefaultSettingsRegistrar
    {
        /** @brief @p defaultAssets 가 가리키는 파일을 읽어 칸에 걸고 그 소유를 돌려줍니다. 못 읽으면(까닭은 읽기가 남긴다) nullptr 입니다. */
        using LoadFunction = shared_ptr<const void> ( * )( const EngineDefaultAssets& defaultAssets );
        /** @brief 칸에서 @p pLoaded 를 뗍니다(종료 · 다시 읽기 앞). */
        using ResetFunction = void ( * )( const void* pLoaded );
        /** @brief 칸에 걸린 값입니다(없으면 nullptr). 테스트가 기동이 모두 읽었는지 본다. 배포 빌드는 nullptr 이다(`SW_DEV_ONLY_FUNCTION`). */
        using FindFunction = const void* (*)();

        const utf8*                           _pName;
        LoadFunction                          _pLoad;
        ResetFunction                         _pReset;
        FindFunction                          _pFind;
        const EngineDefaultSettingsRegistrar* _pNext;

        EngineDefaultSettingsRegistrar( const utf8* pName, LoadFunction pLoad, ResetFunction pReset, FindFunction pFind );
        /** @brief 이어 붙은 등록자 목록의 머리입니다. */
        static const EngineDefaultSettingsRegistrar* getHead();

        /** @brief @p path 의 `T` 를 읽어 @p slot 에 겁니다(`LoadFunction` 의 몸통). `T` 는 `[[nodiscard]] bool loadFromAsset( const AssetID& )` 를 둔다. */
        template <typename T>
        static shared_ptr<const void> loadInto( RegistrationSlot<const T>& slot, const DataPath& path, const utf8* pName )
        {
            shared_ptr<T> pLoaded = make_shared<T>();
            if ( pLoaded->loadFromAsset( AssetID{ path.get() } ) == false )
                return nullptr;
            if ( slot.setLogged( pLoaded.get(), "Engine default settings", pName ) != RegistrationResult::Added )
                return nullptr;
            return pLoaded;
        }

        /** @brief 칸에 걸린 값입니다. 어느 스레드에서도 부른다. 기동이 읽기 전이면 단언한다(지연 로드 길이 없다). */
        template <typename T>
        static const T& require( const RegistrationSlot<const T>& slot, const utf8* pName )
        {
            const T* const pLoaded = slot.get();
            SW_LOG_ASSERT( pLoaded != nullptr, "Engine default settings '%#' are read before EngineDefaultAssets loaded them at startup", pName );
            return *pLoaded;
        }
    };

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
        void                    shutdownSubsystem() override { releaseDefaultSettings(); }
        const utf8*             getSubsystemName() const override { return kSubsystemName; }
        span<const utf8* const> getSubsystemDependencies() const override;

        /** @brief 소유한 엔진 기본 에셋입니다(호스트가 범위에 `exposeMember` 로 걸어 서비스 표가 찾는다). */
        EngineDefaultAssets& getDefaultAssets() const { return *_defaultAssets; }

    private:
        /** @brief 등록한 기본 설정을 모두 읽어 칸에 겁니다. 하나라도 못 읽으면 false 입니다(필수 값이라 기동을 멈춘다). */
        [[nodiscard]] bool loadDefaultSettings();
        /** @brief 건 기본 설정을 칸에서 떼고 놓습니다. */
        void releaseDefaultSettings();

    private:
        /** @brief 읽어 칸에 건 기본 설정 하나입니다. */
        struct LoadedSettings
        {
            const EngineDefaultSettingsRegistrar* _pRegistrar;
            shared_ptr<const void>                _pValue;
        };

        unique_ptr<EngineDefaultAssets> _defaultAssets;
        vector<LoadedSettings>          _listLoadedSettings;
    };
} // namespace sw

/**
 * @brief 엔진 기본 설정 형식 @p Type 을 등록하고 `Type::getDefault()` 를 정의합니다. 값은 `EngineDefaultAssets::pathMember` 가 가리키는 파일이다.
 * @details 그 형식의 .cpp 의 `namespace sw` 안, 익명 네임스페이스 밖에서 한 번 쓴다. 헤더는 `static const Type& getDefault();` 를 선언한다.
 *          기동(게임 스레드)이 읽어 둔 값을 돌려주므로 렌더 · 오디오 스레드에서 처음 불러도 디스크를 읽지 않는다.
 */
#define SW_ENGINE_DEFAULT_SETTINGS( Type, pathMember )                                                                                                   \
    namespace                                                                                                                                            \
    {                                                                                                                                                    \
        struct Type##DefaultSettingsInternal                                                                                                             \
        {                                                                                                                                                \
            static ::sw::shared_ptr<const void> load( const ::sw::EngineDefaultAssets& defaultAssets )                                                   \
            {                                                                                                                                            \
                return ::sw::EngineDefaultSettingsRegistrar::loadInto<Type>( getSlot(), defaultAssets.pathMember, #Type );                               \
            }                                                                                                                                            \
            static void reset( const void* pLoaded )                                                                                                     \
            {                                                                                                                                            \
                (void)getSlot().reset( static_cast<const Type*>( pLoaded ) );                                                                            \
            }                                                                                                                                            \
            static const void* find()                                                                                                                    \
            {                                                                                                                                            \
                return getSlot().get();                                                                                                                  \
            }                                                                                                                                            \
            static SW_DEFINE_REGISTRATION_SLOT( getSlot, const Type, #Type )                                                                             \
        };                                                                                                                                               \
    }                                                                                                                                                    \
    const Type& Type::getDefault()                                                                                                                       \
    {                                                                                                                                                    \
        return ::sw::EngineDefaultSettingsRegistrar::require( Type##DefaultSettingsInternal::getSlot(), #Type );                                         \
    }                                                                                                                                                    \
    const ::sw::EngineDefaultSettingsRegistrar s_engineDefaultSettingsRegistrar##Type                                                                    \
    {                                                                                                                                                    \
        #Type, &Type##DefaultSettingsInternal::load, &Type##DefaultSettingsInternal::reset, SW_DEV_ONLY_FUNCTION( &Type##DefaultSettingsInternal::find ) \
    }
