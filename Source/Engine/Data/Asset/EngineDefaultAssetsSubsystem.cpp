#include "pch.h"

#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Registry/RegistrationChain.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetIdentityProjectRules.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/EngineDefaultSettings.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 이 프로젝트의 정체성 규칙을 읽습니다(기동이 한 번 부른다). 못 읽으면 nullptr 이고 까닭은 `load` 가 남긴다. */
        shared_ptr<const AssetIdentityRules> loadProjectIdentityRules()
        {
            shared_ptr<AssetIdentityRules> pLoaded = make_shared<AssetIdentityRules>();
            if ( AssetIdentityProjectRules::load( EngineDefaultSettingsAutoRegister::getProjectRoot(), *pLoaded ) == false )
                return nullptr;
            return pLoaded;
        }
    } // namespace

    EngineDefaultAssetsSubsystem::EngineDefaultAssetsSubsystem()
        : _defaultAssets{ make_unique<EngineDefaultAssets>( EngineDefaultAssets::ConstructKey{} ) }
        , _listLoadedSettings{}
    {
    }

    EngineDefaultAssetsSubsystem::~EngineDefaultAssetsSubsystem()
    {
        releaseAllDefaultSettings(); // 기동이 중간에 멈춰 종료를 부르지 않은 때도 칸을 비운다
    }

    bool EngineDefaultAssetsSubsystem::loadDefaultSettings( string_view moduleName, const EngineDefaultSettingsAutoRegister* pHead )
    {
        bool bAllLoaded = true;
        for ( const EngineDefaultSettingsAutoRegister* pAutoRegister = pHead; pAutoRegister != nullptr; pAutoRegister = pAutoRegister->_pNext )
        {
            if ( pAutoRegister->_pIsNeeded != nullptr && pAutoRegister->_pIsNeeded() == false )
                continue; // 이 프로세스가 쓰지 않는 값이다. 칸이 비어 있어 부르면 멈춘다
            shared_ptr<const void> pValue  = pAutoRegister->_pLoad( *_defaultAssets );
            Subscription           binding = pValue != nullptr ? RegistrationUtil::bindOrLogError( pAutoRegister->_target, pValue.get(), "Engine default settings" ) : Subscription{};
            if ( binding.isActive() == false )
            {
                SW_LOG_ERROR_ID( "EngineDefaultAssets.DefaultSettingsCould", "Engine startup settings of '%#' could not be loaded (the reason is logged above)", moduleName );
                bAllLoaded = false;
                continue;
            }
            _listLoadedSettings.push_back( LoadedSettings{ pAutoRegister, std::move( pValue ), string{ moduleName }, std::move( binding ) } );
        }
        return bAllLoaded;
    }

    void EngineDefaultAssetsSubsystem::releaseDefaultSettings( string_view moduleName )
    {
        VectorUtil::removeIf( _listLoadedSettings, [moduleName]( LoadedSettings& loaded )
        {
            if ( string_view{ loaded._moduleName } != moduleName )
                return false;
            loaded._binding.reset(); // 지우기는 뒤 줄을 당겨 대입하고 대입은 값부터 바꾼다. 값을 놓기 전에 칸에서 먼저 뗀다(지울 칸은 덮이기 전에 여기서 불린다)
            return true;
        } );
    }

    void EngineDefaultAssetsSubsystem::releaseAllDefaultSettings()
    {
        _listLoadedSettings.clear(); // 줄마다 걸기(`_binding`)가 값보다 먼저 풀린다
    }

    const AssetIdentityRules& EngineDefaultAssetsSubsystem::getIdentityRules() const
    {
        return getSettings<EngineStartupSettings<AssetIdentityRules, &loadProjectIdentityRules, &EngineDefaultSettingsAutoRegister::isSourceTree>>();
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
        // 호스트 이미지의 기본 설정 표는 여기서 모두 읽는다. 처음 부르는 곳이 렌더 스레드 패킷(디스크 IO 금지)일 수 있다(`EngineDefaultSettingsAutoRegister`).
        // 사슬을 걷어 비운다. 다음에 올리는 모듈 라이브러리는 제 등록자만 단다(`engine::ModuleRegistrationUtil::registerHostLibraryTypes` 가 이 머리를 남겨 두었다).
        releaseAllDefaultSettings();
        if ( loadDefaultSettings( "Engine", EngineDefaultSettingsAutoRegister::getChain().takeAll() ) == false )
            return SubsystemInitResult::Failed;
        // 직렬화 · 현지화 폴더의 저장은 규칙 파일을 읽지 못한다(층 방향) - 읽은 값을 합성 상태에 넣어 준다. 패키지에는 규칙이 없고 에셋도 저장하지 않는다.
        if ( EngineDefaultSettingsAutoRegister::isSourceTree() )
            engine::EngineScopeUtil::getSubsystem<AssetComposition>().setIdentityRules( getIdentityRules() );
        // 문화권 표 · 시간대 표 · 엔진 문자열은 필수 칸이다 — 못 읽으면 숫자 · 날짜 형식과 설정 메뉴 글이 없으므로 기동을 멈춘다(이유는 각 읽기가 남긴다).
        LocalizationSubsystem& localization = engine::EngineScopeUtil::getSubsystem<LocalizationSubsystem>();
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
        if ( engine::EngineScopeUtil::getSubsystem<CommandLine>().tryGetArgument( CommandLineArgument::LANGUAGE, commandLineLanguage ) && localization.hasLanguage( commandLineLanguage ) )
            localization.setCurrentLanguage( commandLineLanguage );
        return SubsystemInitResult::Succeeded;
    }

    span<const utf8* const> EngineDefaultAssetsSubsystem::getSubsystemDependencies() const
    {
        // 엔진 데이터의 enum 이름 풀이는 리플렉션 바인딩 뒤다. Reflection 은 위 층(Module)이라 그쪽이 이것을 역방향 의존으로 적는다.
        static constexpr const utf8* kArrDependency[] = { AssetManager::kSubsystemName };
        return kArrDependency;
    }

    SW_ENGINE_SUBSYSTEM( EngineDefaultAssetsSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        const EngineDefaultAssetsSubsystem& defaultAssets = scope.emplaceSubsystem<EngineDefaultAssetsSubsystem>();
        (void)scope.exposeMember( defaultAssets, defaultAssets.getDefaultAssets() ); // 새 범위 — 겹치지 않는다
    } );

    SW_ENGINE_SUBSYSTEM_SLOT( EngineDefaultAssetsSubsystem );
    // 위 공장이 건 엔진 기본 에셋 경로 표의 서브시스템 칸(읽기 전용). 게임 프레임워크도 엔진 데이터(포토 모드 입력 맵 등)의 경로를 여기서 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( EngineDefaultAssets );
} // namespace sw
