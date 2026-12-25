/**
 * @file EditorHeadlessEntry.cpp
 * @brief 에디터 모듈의 헤드리스 진입점 셋(`EditorHeadlessEntry`)입니다.
 * @details - 에셋 임포트(`EditorAPI::importAssets`): `App --import-textures` · `--check-textures` · `--import-models` · `--check-models`(모델 · 옷차림 아틀라스 · 립싱크 트랙 · 머리카락 그룸) ·
 *            `--import-heightfields` · `--check-heightfields`.
 *          - 로컬라이제이션(`EditorAPI::runLocalizationTask`): `App --gather-text` · `--check-text` · `--import-po=<파일>` · `--export-po`.
 *          - 에셋 참조 검사(`EditorAPI::validateAssetReferences`): `App --check-asset-refs`(ctest `ToolCheckAssetRefs`). 두 가지를 본다.
 *            1) 리플렉션 `AssetPath` 프로퍼티가 모두 칸 목록(`AssetReferenceFields::kGeneratedFile`)에 있는지 — 새 경로 칸이 목록을 비켜 가면 그 칸의 끊긴 경로를 아무도 못 잡는다.
 *            2) `Content/` 의 글 에셋, 테스트 CMake, 설정 파일의 경로 칸이 모두 있는 것을 가리키는지(임포트 산출물도 `Content/` 에 그 파일이 있어야 한다)와 설정 파일에 선언한
 *            glob 패턴 칸(팩 쿠킹의 항상 담기 · 뺄 패턴)에 맞는 에셋이 있는지. 커밋 전 검사(`Scripts/assets/asset_reference_scan.py`)와 같은 칸 목록 · 같은 규칙이다 — 그쪽은
 *            스테이지만, 이쪽은 디스크의 트리(임포트 산출물 포함)를 본다. 개발 도구라 에디터 모듈에 둔다(배포 엔진에는 검증 코드가 없다 — 언리얼 Data Validation 이 에디터 모듈인 것과 같다).
 */
#include "pch.h"

#include "Editor/Common/EditorHeadlessEntry.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Container/pair.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Data/Asset/Reference/AssetReferenceFields.h"

#include "Editor/Common/Asset/AssetImportPipeline.h"
#include "Editor/Common/Asset/AssetSourceLocator.h"
#include "Editor/Common/Asset/EditorContentScan.h"
#include "Editor/Common/Asset/LipSyncImporter.h"
#include "Editor/Common/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Common/Asset/ModelImport/ModelImporter.h"
#include "Editor/Common/Asset/OutfitAtlasDef.h"
#include "Editor/Common/Asset/StrandGroomImporter.h"
#include "Editor/Common/Asset/Texture/HeightfieldImporter.h"
#include "Editor/Common/Asset/Texture/TextureImportConfig.h"
#include "Editor/Common/Asset/Texture/TextureImporter.h"
#include "Editor/Common/Localization/LocalizationTools.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Base/Module/EditorAPI.h"
#include "Engine/Data/Asset/AssetIdentityProjectRules.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/Rendering/Graphics/Texture/TextureFormatFamily.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        struct EditorHeadlessEntryInternal
        {
            /** @brief 모듈 표는 C 꼴 함수 포인터라 "시작하지 못함" · "읽지 못함" 을 음수 하나로 나른다. 문제 수(0 이상)와 가른다. */
            static constexpr int32 kFailed = -1;

            /** @brief 인스턴스가 없는 헤드리스 호출이라 에디터 서비스 범위(작업 시스템 · 로거 같은 엔진 서비스)를 이 객체가 사는 동안만 묶습니다. @p pService 가 없으면 묶지 않는다. */
            struct ScopedHeadlessService
            {
                const ISubsystemLocator* _pService;

                explicit ScopedHeadlessService( const ISubsystemLocator* pService )
                    : _pService{ pService }
                {
                    if ( _pService != nullptr )
                        linkEditorSubsystems( *_pService );
                }
                ~ScopedHeadlessService()
                {
                    if ( _pService != nullptr )
                        unlinkEditorSubsystems();
                }

                ScopedHeadlessService( const ScopedHeadlessService& )            = delete;
                ScopedHeadlessService& operator=( const ScopedHeadlessService& ) = delete;
            };

            /** @brief 종류 하나를 대조하거나 임포트해 @p outSummary 에 담습니다. 반환은 로그에 쓸 종류 이름이고, 설정을 읽지 못하거나 모르는 종류면 nullptr 입니다(까닭은 로그로 남겼다). */
            static const utf8* runImport( EditorImportKind kind, WriteMode mode, AssetImportSummary& outSummary )
            {
                // 경로 상태는 이 호출이 묶은 호스트 서브시스템에서 한 번 찾아 넘긴다 — 임포트는 워커에서 돌아 서비스를 찾지 않는다.
                const AssetPaths& assetPaths = editor::getSubsystem<AssetPaths>();
                switch ( kind )
                {
                    case EditorImportKind::Texture:
                    {
                        if constexpr ( build::kDebug )
                        {
                            if ( mode == WriteMode::Apply )
                                SW_LOG_WARNING_ID( "AssetImportEntry.TextureImportDebugBuild", "Texture import in a Debug build is slow (unoptimized BC7/BC6H compressor, minutes per large texture) - run --import-textures with the Release App" );
                        }
                        const AbsolutePath  configPath = TextureImporter::makeDefaultImportConfigPath();
                        TextureImportConfig config;
                        if ( config.loadFromFile( configPath ) == false )
                        {
                            SW_LOG_ERROR_ID( "AssetImportEntry.CannotImportTexturesWithout", "Cannot import textures without the import config: %#", configPath.c_str() );
                            return nullptr;
                        }
                        outSummary = TextureImporter::importAllTextures( assetPaths.getRootFolderPath(), config, mode );
                        return "Texture";
                    }
                    case EditorImportKind::Model:
                    {
                        const AbsolutePath configPath = ModelImportConfig::makeDefaultConfigPath();
                        ModelImportConfig  config;
                        if ( config.loadFromFile( configPath ) == false )
                        {
                            SW_LOG_ERROR_ID( "AssetImportEntry.CannotImportModelsWithout", "Cannot import models without the import config: %#", configPath.c_str() );
                            return nullptr;
                        }
                        outSummary = ModelImporter::importAllModels( assetPaths, assetPaths.getRootFolderPath(), config, mode );
                        // 아틀라스는 부품 메시(모델 결과)를 읽으므로 모델 다음이다. 아틀라스 DDS 와 쿠킹 변형은 자기 결과 옆 폴더에 굽는다(텍스처 임포트 · 변형 쿠킹을 거치지 않는다).
                        outSummary.append( OutfitAtlasDef::importAllAtlases( assetPaths, mode ) );
                        // 립싱크 트랙은 얼굴(모델 결과)과 함께 쓰는 산출물이라 모델 종류에 붙인다 — 종류를 새로 두면 모듈 C-ABI(`Engine/Base/Module/EditorAPI.h`)를 바꿔야 한다.
                        outSummary.append( LipSyncImporter::importAllLipSync( assetPaths, mode ) );
                        // DCC 머리카락도 모델 종류에 붙인다(같은 까닭).
                        outSummary.append( StrandGroomImporter::importAllGrooms( assetPaths, mode ) );
                        return "Model";
                    }
                    case EditorImportKind::Heightfield:
                    {
                        outSummary = HeightfieldImporter::importAllHeightfields( assetPaths.getRootFolderPath(), mode );
                        return "Heightfield";
                    }
                    case EditorImportKind::TextureVariant:
                    {
                        const AbsolutePath  configPath = TextureImporter::makeDefaultImportConfigPath();
                        TextureImportConfig config;
                        if ( config.loadFromFile( configPath ) == false )
                        {
                            SW_LOG_ERROR_ID( "AssetImportEntry.CannotCookVariantsWithout", "Cannot cook texture variants without the import config: %#", configPath.c_str() );
                            return nullptr;
                        }
                        // 모든 배포 대상의 변형을 한 번에 굽는다 — 팩은 대상마다 같고 실행이 장치에 맞는 변형을 고른다(`TextureFormatFamily::resolveCookFamilies`).
                        vector<TextureFormatFamily> listFamily;
                        if ( TextureFormatFamily::resolveEngineCookFamilies( listFamily ) == false )
                            return nullptr; // 까닭은 표를 푸는 쪽이 남겼다
                        for ( const TextureFormatFamily& family : listFamily )
                        {
                            outSummary.append( TextureImporter::cookTextureVariants( assetPaths.getRootFolderPath(), config, family, mode ) );
                        }
                        return "Texture variant";
                    }
                }
                SW_LOG_ERROR_ID( "AssetImportEntry.UnknownAssetImportKind", "Unknown asset import kind %#", static_cast<uint32>( kind ) );
                return nullptr;
            }

            /** @brief 종류 하나를 대조하거나 임포트합니다. 반환은 남은 문제 수이고, 설정을 읽지 못하거나 모르는 종류면 음수입니다. */
            static int32 importAssets( EditorImportKind kind, WriteMode mode )
            {
                AssetImportSummary summary;
                const Stopwatch    stopwatch; // 종류 하나의 전체 임포트 · 대조 시간
                const utf8* const  pKindLabel = runImport( kind, mode, summary );
                if ( pKindLabel == nullptr )
                    return kFailed;

                summary.writePendingMeta();
                // App 은 덮을지 묻지 않는다(언리얼 ImportAssets 커맨드릿 · Godot `--import` 도 명령줄에서는 대화가 없다. Windows App 은 GUI 서브시스템이라 콘솔 입력도 없다).
                // 덮게 될 손 파일을 한 줄에 하나씩(본문은 절대 경로) 남기면 `py -3 -m Scripts import-assets` 가 읽어 사람에게 묻고, 허락받은 파일만 지운 뒤 다시 돌린다.
                for ( const AssetOverwriteRefusal& refusal : summary._listOverwriteRefused )
                {
                    for ( const AbsolutePath& target : refusal._listTarget )
                    {
                        SW_LOG_WARNING_ID( "AssetImportEntry.OverwriteTarget", "%#", target.str() );
                    }
                }
                for ( const string& problem : summary._listProblem )
                {
                    SW_LOG_ERROR_ID( "AssetImportEntry.ImportProblem", "%#", problem.c_str() );
                }
                SW_LOG_INFO_ID( "AssetImportEntry.SourcesImportedProblems", "%# %#: %# sources, %# imported, %# problems, %# ms.", pKindLabel, mode == WriteMode::CheckOnly ? "check" : "import", summary._sourceCount,
                                summary._importedCount, summary._listProblem.size(), stopwatch.getElapsed().toMilliseconds() );
                return static_cast<int32>( summary._listProblem.size() );
            }

            /** @brief 작업 하나를 돌립니다. 성공하면 true 입니다(모르는 작업은 false). */
            static bool runTask( EditorLocalizationTask task, const AbsolutePath& poPath, string_view projectArgument )
            {
                switch ( task )
                {
                    case EditorLocalizationTask::GatherText:
                        return LocalizationTools::runGatherCommand( WriteMode::Apply, projectArgument );
                    case EditorLocalizationTask::CheckText:
                        return LocalizationTools::runGatherCommand( WriteMode::CheckOnly, projectArgument );
                    case EditorLocalizationTask::ImportPo:
                        return LocalizationTools::runImportCommand( poPath, projectArgument );
                    case EditorLocalizationTask::ExportPo:
                        return LocalizationTools::runExportCommand( projectArgument );
                }
                SW_LOG_ERROR_ID( "LocalizationToolEntry.UnknownLocalizationTask", "Unknown localization task %#", static_cast<uint32>( task ) );
                return false;
            }

            /** @brief 리플렉션 경로 칸(`AssetRef<T>` · `DataPath`) 가운데 칸 목록에 없는 것을 오류로 남깁니다. 반환은 그 수입니다. */
            static uint32 validateReflectedProperties( const AssetReferenceFields& params )
            {
                uint32 problemCount{ 0 };
                editor::getSubsystem<TypeRegistry>().forEachType( [&params, &problemCount]( const TypeInfo& type )
                {
                    for ( const PropertyInfo& property : type._listProperty )
                    {
                        if ( property._metadata->hasFlag( PropertyMetadataFlag::kAssetPath ) == false || params.isField( property._name.c_str() ) )
                            continue;
                        SW_LOG_ERROR_ID( "AssetReferenceCheck.FieldNotListed", "%#.%# is an asset path field but '%#' is not in %# - its paths would not be checked or fixed on move. The build rewrites that file: commit it",
                                         type._fullyQualifiedName.c_str(), property._name.c_str(), property._name.c_str(), AssetReferenceFields::kGeneratedFile );
                        ++problemCount;
                    }
                } );
                return problemCount;
            }

            /** @brief 파일 하나의 참조 가운데 없는 것을 `파일:줄` 과 함께 오류로 남깁니다. 반환은 그 수입니다. */
            static uint32 validateFile( const AssetReferenceFields& params, const AssetIDSet& assets, string_view label, string_view text, AssetReferenceSyntax syntax )
            {
                vector<AssetReference> listReference;
                params.extract( text, syntax, listReference );
                uint32 problemCount{ 0 };
                for ( const AssetReference& reference : listReference )
                {
                    const bool bSkipped = params.isChecked( reference._path ) == false || params.isWriteTarget( reference._field );
                    if ( bSkipped || assets.contains( reference._path ) )
                        continue;
                    SW_LOG_ERROR_ID( "AssetReferenceCheck.Missing", "%#:%#: %# = '%#' does not exist", label, reference._line, reference._field, reference._path );
                    ++problemCount;
                }
                return problemCount;
            }

            /**
             * @brief 설정 파일(`AssetReferenceFields::collectConfigFiles`)의 경로 칸 · 선언 밖 경로 모양 칸 · 패턴 칸을 봅니다.
             * @param inoutScannedCount 훑은 파일 수에 더한다
             * @return 문제 수. 폴더를 훑지 못했거나 파일 · JSON 을 읽지 못하면 비어 있습니다(이유는 남겼다).
             */
            [[nodiscard]] static optional<uint32> validateConfigFiles( const AssetReferenceFields& params, const AssetIDSet& assets, const AbsolutePath& projectRoot, uint32& inoutScannedCount )
            {
                const optional<vector<string>> listConfigFile = params.collectConfigFiles( projectRoot );
                if ( listConfigFile.has_value() == false )
                    return nullopt; // 이유는 collectConfigFiles 가 남겼다
                uint32 problemCount{ 0 };
                for ( const string& configFile : *listConfigFile )
                {
                    string text;
                    if ( FileUtil::readTextFile( projectRoot.join( configFile ), text ).has_value() == false )
                        return nullopt; // 이유는 FileUtil 이 남겼다
                    if ( params.isConfigReferrer( configFile ) )
                        problemCount += validateFile( params, assets, configFile, text, AssetReferenceSyntax::JSON );
                    for ( const AssetUndeclaredValue& value : params.findUndeclaredPathValues( configFile, text ) )
                    {
                        SW_LOG_ERROR_ID( "AssetReferenceCheck.UndeclaredPathValue",
                                         "%#: %# = '%#' looks like an asset path or pattern but the field is not declared - make it a reflected path field (AssetRef, DataPath) or add it to _listConfigPattern in %#",
                                         configFile, value._keyPath, value._value, AssetReferenceFields::kConfigFile );
                        ++problemCount;
                    }
                    const optional<vector<AssetPatternMiss>> listMiss = params.findUnmatchedPatterns( configFile, text, assets );
                    if ( listMiss.has_value() == false )
                        return nullopt; // 이유는 findUnmatchedPatterns 가 남겼다
                    for ( const AssetPatternMiss& miss : *listMiss )
                    {
                        SW_LOG_ERROR_ID( "AssetReferenceCheck.PatternUnmatched", "%#: %# = '%#' matches no asset (an exclude pattern must match inside its include patterns; set _bMayMatchNothing in %# if empty is normal)",
                                         configFile, miss._keyPath, miss._pattern, AssetReferenceFields::kConfigFile );
                        ++problemCount;
                    }
                    ++inoutScannedCount;
                }
                return problemCount;
            }

            /** @brief 검사 전체입니다. 반환은 문제 수이고, 칸 목록 · 트리를 읽지 못하면 비어 있습니다. */
            [[nodiscard]] static optional<uint32> validateAssetReferences()
            {
                const AbsolutePath   projectRoot = ProcessRoots::get()._project;
                AssetReferenceFields params;
                if ( params.load( projectRoot ) == false )
                    return nullopt;
                uint32 problemCount = validateReflectedProperties( params );

                // 뿌리 셋(콘텐츠 · 원본 · 개발 전용)의 파일이 있는 것이다. 산출물도 커밋한 파일이 있어야 한다. 참조자는 그 가운데 글 에셋이다(임포터가 맞추는 산출물은 뺀다).
                const AbsolutePath&       contentRoot   = editor::getSubsystem<AssetPaths>().getRootFolderPath();
                const AssetIdentityRules& identityRules = AssetIdentityProjectRules::get();
                vector<AbsolutePath>      listFile;
                vector<AbsolutePath>      listRoot{ contentRoot };
                AssetPaths::collectSiblingRoots( contentRoot, listRoot );
                for ( const AbsolutePath& root : listRoot )
                {
                    // 이웃 뿌리가 없는 체크아웃은 그 몫이 비었다.
                    const bool bRootExists = root == contentRoot || FileUtil::isFolder( root );
                    if ( bRootExists && EditorContentScan::collectFiles( root, "", listFile, ScanDepth::Recursive ) == false )
                    {
                        SW_LOG_ERROR_ID( "AssetReferenceCheck.ContentUnlisted", "Asset reference check: the files under %# could not be listed", root.str() );
                        return nullopt;
                    }
                }
                AssetSourceLocator::collectStoredSources( contentRoot, listFile ); // 저장소 밖 원본의 산출물도 있는 것이다
                AssetIDSet                         assets;
                vector<pair<AbsolutePath, string>> listReferrer; // (디스크 경로, 에셋 id)
                for ( const AbsolutePath& filePath : listFile )
                {
                    const string assetID = AssetPaths::toContentAssetID( contentRoot, filePath.str() );
                    if ( assetID.empty() )
                        continue;
                    assets.addFile( assetID );
                    const bool bGenerated = params.isGeneratedReferrerName( assetID ) && identityRules.isImportOutput( contentRoot, filePath, assetID );
                    if ( params.isReferrer( assetID ) && bGenerated == false )
                        listReferrer.emplace_back( filePath, assetID );
                }

                uint32 scannedCount{ 0 };
                for ( const auto& [filePath, assetID] : listReferrer )
                {
                    string text;
                    if ( FileUtil::readTextFile( filePath, text ).has_value() == false )
                        return nullopt; // 이유는 FileUtil 이 남겼다
                    problemCount += validateFile( params, assets, assetID, text, AssetReferenceFields::getSyntaxOf( assetID ) );
                    ++scannedCount;
                }
                for ( const string& cmakeFile : params.getCMakeFiles() )
                {
                    string text;
                    if ( FileUtil::readTextFile( projectRoot.join( cmakeFile ), text ).has_value() == false )
                        return nullopt; // 칸 목록이 적은 파일이 없으면 목록이 틀린 것이다
                    problemCount += validateFile( params, assets, cmakeFile, text, AssetReferenceSyntax::CMake );
                    ++scannedCount;
                }
                // 설정 파일: 경로 칸은 글 에셋과 같은 판정, 선언한 glob 패턴 칸은 맞는 에셋이 있어야 한다(산출물 자리를 옮긴 뒤 팩 패턴 · 스플래시 경로가 옛 자리를 가리켰다).
                const optional<uint32> configProblemCount = validateConfigFiles( params, assets, projectRoot, scannedCount );
                if ( configProblemCount.has_value() == false )
                    return nullopt;
                problemCount += *configProblemCount;
                SW_LOG_INFO_ID( "AssetReferenceCheck.Summary", "Asset reference check: %# files, %# problems (fields: %#)", scannedCount, problemCount, AssetReferenceFields::kGeneratedFile );
                return problemCount;
            }
        };
    } // namespace

    int32 EditorHeadlessEntry::importAssets( uint32 kind, uint32 writeMode, const ISubsystemLocator* pService )
    {
        if ( writeMode > static_cast<uint32>( WriteMode::CheckOnly ) )
        {
            SW_LOG_ERROR_ID( "AssetImportEntry.UnknownWriteMode", "Unknown asset import write mode %#", writeMode );
            return EditorHeadlessEntryInternal::kFailed;
        }
        const EditorHeadlessEntryInternal::ScopedHeadlessService serviceScope{ pService };
        return EditorHeadlessEntryInternal::importAssets( static_cast<EditorImportKind>( kind ), static_cast<WriteMode>( writeMode ) );
    }

    int32 EditorHeadlessEntry::runLocalizationTask( uint32 task, const utf8* pPoPath, const utf8* pProjectArgument, const ISubsystemLocator* pService )
    {
        const EditorHeadlessEntryInternal::ScopedHeadlessService serviceScope{ pService };
        const bool                                               bSucceeded = EditorHeadlessEntryInternal::runTask( static_cast<EditorLocalizationTask>( task ), pPoPath != nullptr ? FileUtil::toDiskPath( pPoPath ) : AbsolutePath{},
                                                                                                                    pProjectArgument != nullptr ? pProjectArgument : "" );
        return bSucceeded ? 0 : 1;
    }

    int32 EditorHeadlessEntry::validateAssetReferences( const ISubsystemLocator* pService )
    {
        const EditorHeadlessEntryInternal::ScopedHeadlessService serviceScope{ pService };
        const optional<uint32>                                   problemCount = EditorHeadlessEntryInternal::validateAssetReferences();
        return problemCount.has_value() ? static_cast<int32>( *problemCount ) : EditorHeadlessEntryInternal::kFailed;
    }
} // namespace sw::editor
