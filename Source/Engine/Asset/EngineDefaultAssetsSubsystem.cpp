#include "pch.h"

#include "Engine/Asset/EngineDefaultAssetsSubsystem.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Registry/RegistrationChain.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Foundation/EngineConstants.h"
#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Localization/LocalizationSubsystem.h"
#include "Engine/Reflection/ReflectionSubsystem.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_CHAIN( EngineDefaultSettingsRegistrar::getChain, const EngineDefaultSettingsRegistrar )

    EngineDefaultSettingsRegistrar::EngineDefaultSettingsRegistrar( RegistrationSlot<const void>& slot, DataPath EngineDefaultAssets::* pPath, LoadFunction pLoad )
        : _slot{ slot }
        , _pPath{ pPath }
        , _pLoad{ pLoad }
        , _pNext{ getChain().pushFront( this ) }
    {
    }

    EngineDefaultAssetsSubsystem::EngineDefaultAssetsSubsystem()
        : _defaultAssets{ make_unique<EngineDefaultAssets>( EngineDefaultAssets::ConstructKey{} ) }
        , _listLoadedSettings{}
    {
    }

    EngineDefaultAssetsSubsystem::~EngineDefaultAssetsSubsystem()
    {
        releaseAllDefaultSettings(); // 기동이 중간에 멈춰 종료를 부르지 않은 때도 칸을 비운다
    }

    bool EngineDefaultAssetsSubsystem::loadDefaultSettings( string_view moduleName, const EngineDefaultSettingsRegistrar* pHead )
    {
        bool bAllLoaded = true;
        for ( const EngineDefaultSettingsRegistrar* pRegistrar = pHead; pRegistrar != nullptr; pRegistrar = pRegistrar->_pNext )
        {
            const DataPath&        path   = ( *_defaultAssets ).*( pRegistrar->_pPath );
            shared_ptr<const void> pValue = pRegistrar->_pLoad( path );
            if ( pValue == nullptr || pRegistrar->_slot.setLogged( pValue.get(), "Engine default settings", path.get() ) != RegistrationResult::Added )
            {
                SW_LOG_ERROR_ID( "EngineDefaultAssets.DefaultSettingsCould", "Engine default settings '%#' of '%#' could not be loaded", path.c_str(), moduleName );
                bAllLoaded = false;
                continue;
            }
            _listLoadedSettings.push_back( LoadedSettings{ pRegistrar, std::move( pValue ), string{ moduleName } } );
        }
        return bAllLoaded;
    }

    void EngineDefaultAssetsSubsystem::releaseDefaultSettings( string_view moduleName )
    {
        for ( size_t index = _listLoadedSettings.size(); index > 0; --index )
        {
            const LoadedSettings& loaded = _listLoadedSettings[index - 1];
            if ( string_view{ loaded._moduleName } != moduleName )
                continue;
            (void)loaded._pRegistrar->_slot.reset( loaded._pValue.get() ); // 건 값이므로 뗀다
            _listLoadedSettings.erase( _listLoadedSettings.begin() + static_cast<ptrdiff_t>( index - 1 ) );
        }
    }

    void EngineDefaultAssetsSubsystem::releaseAllDefaultSettings()
    {
        for ( const LoadedSettings& loaded : _listLoadedSettings )
        {
            (void)loaded._pRegistrar->_slot.reset( loaded._pValue.get() );
        }
        _listLoadedSettings.clear();
    }

    SubsystemInitResult EngineDefaultAssetsSubsystem::initializeSubsystem()
    {
        EngineDefaultAssets& defaultAssets = *_defaultAssets;
        // 셰이더 · 파이프라인 경로는 데이터에만 있다 — 못 읽으면 대신 쓸 값이 없으므로 기동을 멈춘다(이유는 loadFromAsset 가 남긴다).
        if ( defaultAssets.loadFromAsset( AssetID{ constant::path::kEngineDefaultAssets } ) == false )
        {
            SW_LOG_ERROR_ID( "EngineDefaultAssets.EngineDefaultAssetsCould", "Engine default assets could not be read - stopping startup" );
            return SubsystemInitResult::Failed;
        }
        // 호스트 이미지의 기본 설정 표는 여기서 모두 읽는다. 처음 부르는 곳이 렌더 스레드 패킷(디스크 IO 금지)일 수 있다(`EngineDefaultSettingsRegistrar`).
        // 사슬을 걷어 비운다. 다음에 올리는 모듈 라이브러리는 제 등록자만 단다(`engine::registerHostLibraryTypes` 가 이 머리를 남겨 두었다).
        releaseAllDefaultSettings();
        if ( loadDefaultSettings( "Engine", EngineDefaultSettingsRegistrar::getChain().takeAll() ) == false )
            return SubsystemInitResult::Failed;
        // 문화권 표 · 시간대 표 · 엔진 문자열은 필수 칸이다 — 못 읽으면 숫자 · 날짜 형식과 설정 메뉴 글이 없으므로 기동을 멈춘다(이유는 각 읽기가 남긴다).
        LocalizationSubsystem& localization = engine::getSubsystem<LocalizationSubsystem>();
        if ( localization.loadCultureTable( AssetID{ defaultAssets._cultureTable.get() } ) == false )
        {
            SW_LOG_ERROR_ID( "EngineDefaultAssets.EngineCultureTableCould", "Engine culture table '%#' could not be read - stopping startup", defaultAssets._cultureTable.c_str() );
            return SubsystemInitResult::Failed;
        }
        if ( localization.loadTimeZoneTable( AssetID{ defaultAssets._timeZoneTable.get() } ) == false )
        {
            SW_LOG_ERROR_ID( "EngineDefaultAssets.TimeZoneTableCould", "Engine time zone table '%#' could not be read - stopping startup", defaultAssets._timeZoneTable.c_str() );
            return SubsystemInitResult::Failed;
        }
        if ( localization.mountProject( AssetID{ defaultAssets._localizationProject.get() }, LocalizationScope::Engine ) == false )
        {
            SW_LOG_ERROR_ID( "EngineDefaultAssets.EngineLocalizationProjectNot", "Engine localization project '%#' is not (fully) loaded - stopping startup", defaultAssets._localizationProject.c_str() );
            return SubsystemInitResult::Failed;
        }
        if ( localization.syncModuleProjects() == false ) // 정적 링크(배포)는 키트의 등록이 이미 있다
            return SubsystemInitResult::Failed;
        string commandLineLanguage;
        if ( engine::getSubsystem<CommandLine>().getArgument( CommandLineArgument::LANGUAGE, commandLineLanguage ) && localization.hasLanguage( commandLineLanguage ) )
            localization.setCurrentLanguage( commandLineLanguage );
        return SubsystemInitResult::Succeeded;
    }

    span<const utf8* const> EngineDefaultAssetsSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { AssetManager::kSubsystemName, ReflectionSubsystem::kSubsystemName }; // 엔진 데이터의 enum 이름 풀이가 리플렉션 바인딩 뒤다
        return kArrDependency;
    }
} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM( EngineDefaultAssetsSubsystem, Process, Startup, (), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        const EngineDefaultAssetsSubsystem& defaultAssets = scope.emplaceSubsystem<EngineDefaultAssetsSubsystem>();
        (void)scope.exposeMember( defaultAssets, defaultAssets.getDefaultAssets() ); // 새 범위 — 겹치지 않는다
    } );

    // 위 공장이 건 엔진 기본 에셋 경로 표의 서브시스템 칸(읽기 전용). 게임 프레임워크도 엔진 데이터(포토 모드 입력 맵 등)의 경로를 여기서 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( EngineDefaultAssets, GameVisible );
} // namespace sw
