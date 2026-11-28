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
    namespace
    {
        struct EngineDefaultAssetsSubsystemInternal
        {
            /** @brief 기본 설정 등록자 사슬입니다(상수 초기화라 정적 초기화 순서와 무관하다). */
            static SW_DEFINE_REGISTRATION_CHAIN( getRegistrarChain, const EngineDefaultSettingsRegistrar )
        };
    } // namespace

    EngineDefaultSettingsRegistrar::EngineDefaultSettingsRegistrar( const utf8* pName, LoadFunction pLoad, ResetFunction pReset, FindFunction pFind )
        : _pName{ pName }
        , _pLoad{ pLoad }
        , _pReset{ pReset }
        , _pFind{ pFind }
        , _pNext{ EngineDefaultAssetsSubsystemInternal::getRegistrarChain().pushFront( this ) }
    {
    }

    const EngineDefaultSettingsRegistrar* EngineDefaultSettingsRegistrar::getHead()
    {
        return EngineDefaultAssetsSubsystemInternal::getRegistrarChain().getHead();
    }

    EngineDefaultAssetsSubsystem::EngineDefaultAssetsSubsystem()
        : _defaultAssets{ make_unique<EngineDefaultAssets>( EngineDefaultAssets::ConstructKey{} ) }
        , _listLoadedSettings{}
    {
    }

    EngineDefaultAssetsSubsystem::~EngineDefaultAssetsSubsystem()
    {
        releaseDefaultSettings(); // 기동이 중간에 멈춰 종료를 부르지 않은 때도 칸을 비운다
    }

    bool EngineDefaultAssetsSubsystem::loadDefaultSettings()
    {
        releaseDefaultSettings();
        bool bAllLoaded = true;
        for ( const EngineDefaultSettingsRegistrar* pRegistrar = EngineDefaultSettingsRegistrar::getHead(); pRegistrar != nullptr; pRegistrar = pRegistrar->_pNext )
        {
            shared_ptr<const void> pValue = pRegistrar->_pLoad( *_defaultAssets );
            if ( pValue == nullptr )
            {
                SW_LOG_ERROR_ID( "EngineDefaultAssets.DefaultSettingsCould", "Engine default settings '%#' could not be loaded - stopping startup", pRegistrar->_pName );
                bAllLoaded = false;
                continue;
            }
            _listLoadedSettings.push_back( LoadedSettings{ pRegistrar, std::move( pValue ) } );
        }
        return bAllLoaded;
    }

    void EngineDefaultAssetsSubsystem::releaseDefaultSettings()
    {
        for ( const LoadedSettings& loaded : _listLoadedSettings )
        {
            loaded._pRegistrar->_pReset( loaded._pValue.get() );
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
        // 기본 설정 표는 여기서 모두 읽는다. 처음 부르는 곳이 렌더 스레드 패킷(디스크 IO 금지)일 수 있다(`EngineDefaultSettingsRegistrar`).
        if ( loadDefaultSettings() == false )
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
