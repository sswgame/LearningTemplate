#include "pch.h"

#include "Dev/Tools/Host/EditorModuleHeadlessSession.h"

#include "Core/Base/BuildConfig.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Dev/Tools/DevToolsArguments.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Module/ModuleInstanceUtil.h"

#include "sw/config/ConfigConstants.h"

// 동적 모듈 구성에만 있다 — 정적 구성(배포 · 웹 · Android 개발)은 에디터 모듈이 없다.
// 부르는 자리(아래 작업 표의 본문)는 `build::kStaticModules` 로 가른다 — 버려지는 갈래라 정의가 없어도 된다(docs/agents/CppStyle.md "Build configuration switches" 첫 줄).
#if SW_WITH_DYNAMIC_MODULES
    #include "Core/Module/DynamicLibrary.h"

    #include "Dev/Tools/Cook/ScopedLocalContentHashCache.h"
    #include "Dev/Tools/Diagnostics/UnitTestRun.h"
    #include "Dev/Tools/Module/ModuleAPISymbols.h"
    #include "Dev/Tools/Module/ModuleCatalogLoader.h"

    #include "Engine/Base/Module/IModuleStateTable.h"
    #include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
    #include "Engine/System/Module/ModuleCatalog.h"
#endif

namespace sw
{
#if SW_WITH_DYNAMIC_MODULES
    EditorModuleHeadlessSession::~EditorModuleHeadlessSession()
    {
        // 확장은 에디터 모듈에 의존한다 — 올린 순서의 거꾸로 내린다.
        for ( auto it = _listExtension.rbegin(); it != _listExtension.rend(); ++it )
        {
            it->unload();
        }
        if ( _editorModule.isValid() )
        {
            SW_LOG_INFO_ID( "EditorModuleCommandlets.SessionUnloaded", "Editor module loaded once for %# commandlet(s)", _entryCallCount );
            _editorModule.unload();
        }
    }

    const EditorAPI* EditorModuleHeadlessSession::loadEditorAPI( const utf8* pPurpose )
    {
        if ( _bLoadAttempted == SW_FALSE )
        {
            _bLoadAttempted = SW_TRUE;
            _editorModule   = ModuleLibrary::load( sw::config::kTargetEditorModule );
            if ( _editorModule.isValid() == false )
            {
                SW_LOG_ERROR_ID( "EditorModuleCommandlets.NeedsEditorModuleBin", "%# needs the editor module in Bin/Modules: %#", pPurpose,
                                 DynamicLibrary::findModuleLibraryPath( sw::config::kTargetEditorModule ).c_str() );
                return nullptr;
            }
            // 인스턴스 경로와 같은 표를 받는다 — ABI 대조와 표 받기가 한 절차다(`ModuleAPISymbols::exportAPI`).
            if ( kEditorModuleSymbols.exportAPI<EditorAPI, PFN_ExportEditorAPI>( _editorModule.getView(), _api ) == false )
            {
                _editorModule.unload();
                return nullptr; // 대조가 이유를 남겼다
            }
        }
        if ( _editorModule.isValid() == false )
            return nullptr;
        ++_entryCallCount;
        return &_api;
    }

    bool EditorModuleHeadlessSession::loadExtensions()
    {
        ModuleCatalog    catalog;
        ModuleResolution resolution;
        if ( ModuleCatalogLoader::loadAndResolve( ModuleCatalog::getBuildTargetMask(), catalog, resolution ) == false )
            return false;
        vector<const ModuleManifest*> listExtension;
        resolution.collectLoadOrderOfType( catalog, ModuleType::EditorExtension, listExtension );
        for ( const ModuleManifest* const pManifest : listExtension )
        {
            ModuleLibrary extension = ModuleLibrary::load( pManifest->_name );
            if ( extension.isValid() == false )
            {
                SW_LOG_ERROR_ID( "EditorModuleCommandlets.CannotLoadExtension", "Editor extension module %# could not be loaded", pManifest->_name );
                return false;
            }
            _listExtension.push_back( std::move( extension ) );
        }
        return true;
    }

    namespace
    {
        /**
         * @brief 세션이 올린 에디터 모듈의 표에서 헤드리스 항목 하나를 엔진 서비스 범위와 함께 부릅니다(헤드리스 임포트 · 로컬라이제이션 · 참조 검사 공통).
         * @details @p call 은 `( const EditorAPI&, const ISubsystemLocator& ) -> bool` 입니다. 모듈을 올리고 내리는 일은 세션이 한 번 한다.
         */
        template <typename TCall>
        [[nodiscard]] bool callEditorModuleEntry( EditorModuleHeadlessSession& session, const utf8* pPurpose, TCall&& call )
        {
            const EditorAPI* const pAPI = session.loadEditorAPI( pPurpose );
            if ( pAPI == nullptr )
                return false;
            SubsystemCollection service;
            engine::EngineScopeUtil::getRegistrationList().linkModuleSubsystems( service, false );
            return call( *pAPI, static_cast<const ISubsystemLocator&>( service ) );
        }
    } // namespace

    bool EditorModuleHeadlessSession::importAssets( const utf8* pImporterID, WriteMode mode )
    {
        // 인스턴스 없이 부르므로 엔진 서비스 범위를 직접 넘긴다. 임포터가 작업 시스템으로 압축을 나눈다.
        return callEditorModuleEntry( *this, "Asset importing", [pImporterID, mode]( const EditorAPI& api, const ISubsystemLocator& service )
        {
            return api.importAssets( pImporterID, static_cast<uint32>( mode ), &service ) == 0;
        } );
    }

    bool EditorModuleHeadlessSession::runLocalization( EditorLocalizationTask task, string_view poPath, string_view projectArgument )
    {
        const string poPathText( poPath );
        const string projectText( projectArgument );
        return callEditorModuleEntry( *this, "Localization tools", [task, &poPathText, &projectText]( const EditorAPI& api, const ISubsystemLocator& service )
        {
            return api.runLocalizationTask( static_cast<uint32>( task ), poPathText.c_str(), projectText.c_str(), &service ) == 0;
        } );
    }

    bool EditorModuleHeadlessSession::validateAssetReferences()
    {
        return callEditorModuleEntry( *this, "Asset reference check", []( const EditorAPI& api, const ISubsystemLocator& service )
        {
            return api.validateAssetReferences( &service ) == 0;
        } );
    }

    bool EditorModuleHeadlessSession::runUnitTests( const CommandLine& commandLine )
    {
        if ( commandLine.isAutomatedRun() == false )
        {
            SW_LOG_ERROR_ID( "EditorModuleCommandlets.EditorTestsNeedUnattended", "--test-editor needs -unattended - the editor instance would read and write the user's editor state" );
            return false;
        }
        const EditorAPI* const pAPI = loadEditorAPI( "Editor unit tests" );
        if ( pAPI == nullptr || loadExtensions() == false )
            return false;
        EditorAPI api = *pAPI; // 인스턴스를 내릴 때(`destroyInstance`) 표를 고쳐 쓸 수 있어 사본을 쥔다
        // 에디터 모듈이 보는 범위는 보통 실행(`GameHostLoop::fillModuleSubsystemScope`)과 같다 — 엔진 서비스, 모듈이 드러낸 서브시스템, 맡김 칸.
        SubsystemCollection services;
        engine::EngineScopeUtil::getRegistrationList().linkModuleSubsystems( services, false );
        if ( const ModuleRegistrationHostSubsystem* const pRegistrationHost = engine::EngineScopeUtil::findSubsystem<ModuleRegistrationHostSubsystem>() )
            services.setParentScope( &pRegistrationHost->getHostModuleLocator() );
        if ( IModuleStateTable* const pStateStore = engine::EngineScopeUtil::findSubsystem<IModuleStateTable>() )
            (void)services.registerBorrowed( pStateStore ); // 새 범위라 겹치지 않는다
        const auto linkSubsystemSlots = [&api, &services]
        { api.registerService( &services ); };
        const auto initializeHeadless = [&api]( EditorHandle editor )
        { return api.initializeHeadless( editor ); };
        EditorHandle editor = nullptr;
        bool         bPassed{ false };
        if ( ModuleInstanceUtil::createInstance( api, editor, linkSubsystemSlots, initializeHeadless, nullptr, false, "Editor" ) )
        {
            bPassed = UnitTestRun::run( commandLine, "/Editor/", "editorApp" ); // 에디터 모듈은 모두 `Editor/` 폴더다(확장 · 플러그인도)
            api.requestBackgroundStop( editor );
        }
        ModuleInstanceUtil::destroyInstance( api, editor, false, [] {} ); // 타입 등록 · 라이브러리는 세션이 내린다(`_editorModule.unload`)
        return bPassed;
    }
#else
    // 정적 모듈 구성 — 에디터 모듈이 없다. 작업 표가 세션을 쥐지만 작업은 모듈을 찾기 전에 실패로 답한다(`build::kStaticModules`).
    EditorModuleHeadlessSession::~EditorModuleHeadlessSession() = default;

    const EditorAPI* EditorModuleHeadlessSession::loadEditorAPI( const utf8* /*pPurpose*/ )
    {
        return nullptr;
    }

    bool EditorModuleHeadlessSession::loadExtensions()
    {
        return false;
    }
#endif // SW_WITH_DYNAMIC_MODULES

    EditorModuleHeadlessSession::EditorModuleHeadlessSession()
        : _listExtension{}
        , _editorModule{}
        , _api{}
        , _entryCallCount{ 0 }
        , _bLoadAttempted{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    namespace
    {
        /** @brief 작업 표의 본문입니다. */
        struct EditorModuleCommandletRun
        {
            // 임포트 줄이 부르는 임포터의 id(에디터 모듈의 등록 줄 `EditorImporterRegistration`)다. 글 리터럴은 템플릿 인자가 되지 못해 배열로 둔다. 모르는 id 면 에디터 모듈이 등록된 이름을 대며 실패한다.
            static constexpr utf8 kArrTextureImporterID[]           = "Texture";
            static constexpr utf8 kArrTextureVariantImporterID[]    = "TextureVariant";
            static constexpr utf8 kArrModelImporterID[]             = "Model";
            static constexpr utf8 kArrHeightfieldImporterID[]       = "Heightfield";
            static constexpr utf8 kArrSourceCompressionImporterID[] = "SourceCompression";

            /** @brief 인자 @p kArgument 가운데 하나라도 주어졌으면 true 입니다(줄의 "청해졌는가"). */
            template <const CommandLineOption&... kArgument>
            static bool isAnyProvided( const CommandLine& commandLine )
            {
                // NOLINTNEXTLINE(readability-redundant-parentheses): 오탐 — 참조 템플릿 인자(`kArgument`)가 인스턴스에서 괄호 식으로 바뀐 것을 본다
                return ( commandLine.isArgumentProvided( kArgument ) || ... );
            }

            /**
             * @brief 로컬라이제이션 도구(`--gather-text`, `--check-text`, `--import-po=<파일>`, `--export-po`, 프로젝트는 `-loc-project`)입니다.
             * @details 번역을 수집한 직후 교환할 수 있도록, 한 번의 실행에서 수집, 가져오기, 내보내기 순서로 처리합니다. 이 단계는 타입 공급자 모듈 뒤라 글 수집이 리플렉션 프로퍼티(`Meta = "Localizable"`)를 본다.
             */
            static bool runLocalizationTools( const CommandLine& commandLine, EditorModuleHeadlessSession& editorModule )
            {
                bool   bGatherText = false;
                bool   bCheckText  = false;
                bool   bExportPo   = false;
                string importPoPath;
                string projectPath;
                commandLine.overrideIfGiven( DevToolsArguments::kGatherText, bGatherText );
                commandLine.overrideIfGiven( DevToolsArguments::kCheckText, bCheckText );
                commandLine.overrideIfGiven( DevToolsArguments::kExportPo, bExportPo );
                commandLine.overrideIfGiven( DevToolsArguments::kImportPo, importPoPath );
                commandLine.overrideIfGiven( DevToolsArguments::kLocProject, projectPath );
                const bool bNothingAsked = bGatherText == false && bCheckText == false && bExportPo == false && importPoPath.empty();
                if ( bNothingAsked )
                    return true; // 꺼서 준 인자(`--gather-text=false`)뿐이다 — 할 일이 없다
                // 쓰는 실행과 대조만 하는 실행은 하나만 고른다. 둘 다 주면 하나를 말없이 버리게 된다(CI 의 대조가 쓰기로 바뀌거나 쓰기가 빠진다).
                if ( bGatherText && bCheckText )
                {
                    SW_LOG_ERROR_ID( "App.GatherAndCheckTextTogether", "--gather-text 와 --check-text 를 함께 주었다 - 쓰는 실행과 대조만 하는 실행 가운데 하나만 준다" );
                    return false;
                }

                if constexpr ( build::kStaticModules ) // 에디터 모듈의 일이다 — 정적 구성에는 에디터 모듈도 그것을 올리는 길도 없다
                {
                    SW_LOG_ERROR_ID( "App.LocalizationToolsNeedEditor", "Localization tools need the editor module, which a build with statically linked modules does not have - run them from a desktop Dev build." );
                    return false;
                }
                else
                {
                    bool bSucceeded = true;
                    if ( bGatherText || bCheckText )
                    {
                        const EditorLocalizationTask gatherTask = bCheckText ? EditorLocalizationTask::CheckText : EditorLocalizationTask::GatherText;
                        bSucceeded                              = editorModule.runLocalization( gatherTask, {}, projectPath ) && bSucceeded;
                    }
                    if ( importPoPath.empty() == false )
                        bSucceeded = editorModule.runLocalization( EditorLocalizationTask::ImportPo, importPoPath, projectPath ) && bSucceeded;
                    if ( bExportPo )
                        bSucceeded = editorModule.runLocalization( EditorLocalizationTask::ExportPo, {}, projectPath ) && bSucceeded;
                    return bSucceeded;
                }
            }

            /** @brief 에셋 참조 검사(`--check-asset-refs`)입니다. 글 에셋 · 테스트 CMake 의 경로 칸과 리플렉션 `AssetPath` 프로퍼티를 칸 목록(`Config/Dev/AssetReferenceFields.json`)으로 본다. */
            static bool runAssetReferenceCheck( const CommandLine& commandLine, EditorModuleHeadlessSession& editorModule )
            {
                bool bCheck = false;
                commandLine.overrideIfGiven( DevToolsArguments::kCheckAssetRefs, bCheck );
                if ( bCheck == false )
                    return true;                       // 꺼서 준 인자다
                if constexpr ( build::kStaticModules ) // 에디터 모듈의 일이다 — 정적 구성에는 에디터 모듈도 그것을 올리는 길도 없다
                {
                    SW_LOG_ERROR_ID( "App.AssetReferenceCheckNeedsEditor", "The asset reference check needs the editor module, which a build with statically linked modules does not have - run it from a desktop Dev build." );
                    return false;
                }
                else
                {
                    return editorModule.validateAssetReferences();
                }
            }

            /** @brief 에디터 단위 테스트(`--test-editor`)입니다. */
            static bool runEditorUnitTests( const CommandLine& commandLine, EditorModuleHeadlessSession& editorModule )
            {
                bool bRun = false;
                commandLine.overrideIfGiven( DevToolsArguments::kTestEditor, bRun );
                if ( bRun == false )
                    return true;                       // 꺼서 준 인자다
                if constexpr ( build::kStaticModules ) // 에디터 모듈의 일이다 — 정적 구성에는 에디터 모듈도 그것을 올리는 길도 없다
                {
                    SW_LOG_ERROR_ID( "App.EditorTestsNeedEditor", "Editor unit tests need the editor module, which a build with statically linked modules does not have - run them from a desktop Dev build." );
                    return false;
                }
                else
                {
                    return editorModule.runUnitTests( commandLine );
                }
            }

            /**
             * @brief 원본 임포트(`--import-<종류>`) 또는 대조만 하는 실행(`--check-<종류>`)입니다.
             * @tparam kImporterID 임포터의 id. @tparam kImportArgument 임포트 인자. @tparam kCheckArgument 대조만 하는 인자.
             */
            template <const utf8* kImporterID, const CommandLineOption& kImportArgument, const CommandLineOption& kCheckArgument>
            static bool runEditorImport( const CommandLine& commandLine, EditorModuleHeadlessSession& editorModule )
            {
                bool bImport = false;
                bool bCheck  = false;
                // NOLINTBEGIN(readability-redundant-parentheses): 오탐 — 참조 템플릿 인자가 인스턴스에서 괄호 식으로 바뀐 것을 본다
                commandLine.overrideIfGiven( kImportArgument, bImport );
                commandLine.overrideIfGiven( kCheckArgument, bCheck );
                // NOLINTEND(readability-redundant-parentheses)
                if ( bImport == false && bCheck == false )
                    return true; // 꺼서 준 인자다
                if ( bImport && bCheck )
                {
                    SW_LOG_ERROR_ID( "App.ImportAndCheckTogether", "%# 와 %# 를 함께 주었다 - 임포트와 대조만 하는 실행 가운데 하나만 준다", kImportArgument._pSpelling, kCheckArgument._pSpelling );
                    return false;
                }
                if constexpr ( build::kStaticModules ) // 에디터 모듈의 일이다 — 정적 구성에는 에디터 모듈도 그것을 올리는 길도 없다
                {
                    SW_LOG_ERROR_ID( "App.AssetImportingNeedsEditor", "Asset importing needs the editor module, which a build with statically linked modules does not have - run it from a desktop Dev build." );
                    return false;
                }
                else
                {
                    const WriteMode mode = bCheck ? WriteMode::CheckOnly : WriteMode::Apply; // 명령줄 경계에서 한 번 바꾼다(둘 다 준 것은 위에서 거절했다)
                    // 변경 없는 임포트 · 대조가 원본과 산출물을 다시 읽지 않는다(git 색인처럼 크기 · 시각이 그대로인 파일만 건너뛴다 — 판정은 여전히 내용 해시다).
                    const ScopedLocalContentHashCache hashCacheScope{ mode == WriteMode::CheckOnly ? LocalContentHashCacheUse::LoadOnly : LocalContentHashCacheUse::LoadAndSave };
                    return editorModule.importAssets( kImporterID, mode );
                }
            }

            /** @brief 원본 임포트 · 대조 줄입니다 — 두 인자를 한 번만 적는다. 원본 임포트는 App 의 일이라 서버에 주면 기동이 실패한다. */
            template <const utf8* kImporterID, const CommandLineOption& kImportArgument, const CommandLineOption& kCheckArgument>
            static constexpr EditorModuleCommandlet makeImportTask()
            {
                // NOLINTNEXTLINE(readability-redundant-parentheses): 오탐 — 참조 템플릿 인자가 인스턴스에서 괄호 식으로 바뀐 것을 본다
                return { &isAnyProvided<kImportArgument, kCheckArgument>, EngineSubsystemHost::kClient, &runEditorImport<kImporterID, kImportArgument, kCheckArgument> };
            }
        };

        /**
         * @brief 작업 표입니다. 줄 순서가 실행 순서다(수집 · PO 교환 → 참조 검사 → 임포트). 글 도구 · 참조 검사는 어느 호스트에서나 헤드리스로 서고(돌리는 것은 App), 원본 임포트 · 대조는 App 만 받는다.
         * @details 본문 구조체 밖에 둔다 — 줄을 만드는 constexpr 함수(`makeImportTask`)는 그 구조체가 닫힌 뒤에야 상수식에서 부를 수 있다.
         */
        using CommandletRun                                           = EditorModuleCommandletRun;
        constexpr EditorModuleCommandlet kArrEditorModuleCommandlet[] = {
            { &CommandletRun::isAnyProvided<DevToolsArguments::kGatherText, DevToolsArguments::kCheckText, DevToolsArguments::kExportPo, DevToolsArguments::kImportPo>, SubsystemHostMask::All,
             &CommandletRun::runLocalizationTools },
            { &CommandletRun::isAnyProvided<DevToolsArguments::kCheckAssetRefs>, SubsystemHostMask::All, &CommandletRun::runAssetReferenceCheck },
            { &CommandletRun::isAnyProvided<DevToolsArguments::kTestEditor>, EngineSubsystemHost::kClient, &CommandletRun::runEditorUnitTests },
            CommandletRun::makeImportTask<CommandletRun::kArrTextureImporterID, DevToolsArguments::kImportTextures, DevToolsArguments::kCheckTextures>(),
            CommandletRun::makeImportTask<CommandletRun::kArrTextureVariantImporterID, DevToolsArguments::kCookTextureVariants, DevToolsArguments::kCheckTextureVariants>(),
            CommandletRun::makeImportTask<CommandletRun::kArrModelImporterID, DevToolsArguments::kImportModels, DevToolsArguments::kCheckModels>(),
            CommandletRun::makeImportTask<CommandletRun::kArrHeightfieldImporterID, DevToolsArguments::kImportHeightfields, DevToolsArguments::kCheckHeightfields>(),
            CommandletRun::makeImportTask<CommandletRun::kArrSourceCompressionImporterID, DevToolsArguments::kCompressSources, DevToolsArguments::kCheckCompressedSources>(),
        };

        /** @brief 엔진 `Headless` 단계에 올리는 줄의 판정 · 본문입니다. */
        struct EditorModuleCommandletEntry
        {
            /** @brief 표에서 호스트가 @p kHost 인 줄이 하나라도 청해졌으면 true 입니다 — 엔진 `Headless` 단계의 등록 줄이 호스트 값마다 하나씩 이것으로 묻는다. */
            template <SubsystemHostMask kHost>
            static bool isRequestedOnHost( const CommandLine& commandLine )
            {
                for ( const EditorModuleCommandlet& task : kArrEditorModuleCommandlet )
                {
                    if ( task._host == kHost && task._pIsRequested( commandLine ) )
                        return true;
                }
                return false;
            }

            /** @brief 엔진 단계의 본문 — 창 · RHI 없이 세우기만 한다. 모듈을 올려 돌리는 것은 엔진이 선 뒤의 호스트다(`EditorModuleCommandlet::runRequested`). */
            static bool enterHeadless( CommandletRegistration::Context& /*context*/ )
            {
                SW_LOG_INFO_ID( "Headless.StartingHeadlessEditorTools", "Starting Headless (editor tools: localization or asset import/check)..." );
                return true;
            }
        };
    } // namespace

    // 엔진의 `Headless` 단계에 올리는 줄 — 호스트 값마다 하나이고 무엇이 청해졌는지는 위 표가 답한다(새 작업은 표에만 더한다).
    using CommandletEntry = EditorModuleCommandletEntry;
    // 표의 작업은 모두 소스를 읽는다(임포트 원본 `raw/…` · 글 수집 · 참조 검사 · 에디터 테스트의 데이터).
    SW_STATIC_REGISTRATION( CommandletRegistration, editorModuleTasks, "EditorModuleTasks", CommandletPriority::kEditorTools, SubsystemHostMask::All, ModuleOpenMode::Direct, CommandletContent::Source, &CommandletEntry::isRequestedOnHost<SubsystemHostMask::All>, &CommandletEntry::enterHeadless );
    SW_STATIC_REGISTRATION( CommandletRegistration, editorModuleClientTasks, "EditorModuleClientTasks", CommandletPriority::kEditorTools, EngineSubsystemHost::kClient, ModuleOpenMode::Direct, CommandletContent::Source, &CommandletEntry::isRequestedOnHost<EngineSubsystemHost::kClient>, &CommandletEntry::enterHeadless );
    SW_STATIC_REGISTRATION( CommandletRegistration, editorModuleServerTasks, "EditorModuleServerTasks", CommandletPriority::kEditorTools, EngineSubsystemHost::kServer, ModuleOpenMode::Direct, CommandletContent::Source, &CommandletEntry::isRequestedOnHost<EngineSubsystemHost::kServer>, &CommandletEntry::enterHeadless );

    bool EditorModuleCommandlet::runRequested( const CommandLine& commandLine )
    {
        EditorModuleHeadlessSession editorModule; // 에디터 모듈 작업이 여럿이어도 모듈은 한 번 올리고 표가 끝나면 내린다
        return runTable( kArrEditorModuleCommandlet, commandLine, editorModule );
    }

    bool EditorModuleCommandlet::runTable( span<const EditorModuleCommandlet> listTask, const CommandLine& commandLine, EditorModuleHeadlessSession& editorModule )
    {
        bool bSucceeded = true;
        for ( const EditorModuleCommandlet& task : listTask )
        {
            if ( task._pIsRequested( commandLine ) && task._pRun( commandLine, editorModule ) == false )
                bSucceeded = false;
        }
        return bSucceeded;
    }
} // namespace sw
