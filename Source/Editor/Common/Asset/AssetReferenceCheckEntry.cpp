/**
 * @file AssetReferenceCheckEntry.cpp
 * @brief 에디터 모듈의 헤드리스 에셋 참조 검사 진입점(`EditorAPI::validateAssetReferences`)입니다. `App --check-asset-refs`(ctest `ToolCheckAssetRefs`)가 부릅니다.
 * @details 두 가지를 본다. 1) 리플렉션 `AssetPath` 프로퍼티가 모두 칸 목록(`Config/Dev/AssetReferenceFields.generated.json`)에 있는지 — 새 경로 칸이 목록을 비켜 가면
 *          그 칸의 끊긴 경로를 아무도 못 잡는다. 2) `Content/` 의 글 에셋, 테스트 CMake, 설정 파일의 경로 칸이 모두 있는 것을 가리키는지(임포트 산출물도 `Content/` 에 그 파일이 있어야 한다)와
 *          설정 파일에 선언한 glob 패턴 칸(팩 쿠킹의 항상 담기 · 뺄 패턴)에 맞는 에셋이 있는지.
 *          커밋 전 검사(`Scripts/assets/asset_reference_scan.py`)와 같은 칸 목록 · 같은 규칙이다 — 그쪽은 스테이지만, 이쪽은 디스크의 트리(임포트 산출물 포함)를 본다.
 *          개발 도구라 에디터 모듈에 둔다(배포 엔진에는 검증 코드가 없다 — 언리얼 Data Validation 이 에디터 모듈인 것과 같다).
 * @note 모듈 전용입니다. `EditorTest` 는 이 파일을 넣지 않는다.
 */
#include "pch.h"

#include "Core/Container/pair.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Asset/Reference/AssetReferenceFields.h"

#include "Editor/Common/Asset/AssetSourceLocator.h"
#include "Editor/Common/Asset/EditorContentScan.h"
#include "Editor/Common/EditorHeadlessEntry.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Base/Module/EditorAPI.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        struct AssetReferenceCheckEntryInternal
        {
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

                // 뿌리 둘(콘텐츠 · 원본)의 파일이 있는 것이다. 산출물도 커밋한 파일이 있어야 한다. 참조자는 그 가운데 글 에셋이다(임포터가 맞추는 산출물은 뺀다).
                const AbsolutePath&       contentRoot   = editor::getSubsystem<AssetPaths>().getRootFolderPath();
                const AssetIdentityRules& identityRules = AssetIdentityRules::getProjectRules();
                vector<AbsolutePath>      listFile;
                for ( const AbsolutePath& root : { contentRoot, AssetPaths::joinContentPath( contentRoot, AssetPaths::getDomainName( AssetDomainRole::ImportSource ) ) } )
                {
                    // 옛 작업 도메인 자리(`Content/scratch/`)의 찌꺼기는 트리의 에셋이 아니다(EditorContentScan). 원본 뿌리가 없는 체크아웃은 그 몫이 비었다.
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
} // namespace sw::editor

namespace sw::editor
{
    int32 EditorHeadlessEntry::validateAssetReferences( const ISubsystemLocator* pService )
    {
        // 인스턴스가 없는 헤드리스 호출이라 서비스 범위를 이 호출 동안만 묶는다(`importAssets` 와 같은 길).
        if ( pService != nullptr )
            linkEditorSubsystems( *pService );
        const optional<uint32> problemCount = AssetReferenceCheckEntryInternal::validateAssetReferences();
        if ( pService != nullptr )
            unlinkEditorSubsystems();
        // 모듈 표는 C 꼴 함수 포인터라 "읽지 못함" 을 음수 하나로 나른다(`EditorAPI::validateAssetReferences`).
        return problemCount.has_value() ? static_cast<int32>( *problemCount ) : -1;
    }
} // namespace sw::editor
