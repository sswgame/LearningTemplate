/**
 * @file AssetImportEntry.cpp
 * @brief 에디터 모듈의 헤드리스 에셋 임포트 진입점(`EditorAPI::importAssets`)입니다. `App --import-textures` · `--check-textures` ·
 *        `--import-models` · `--check-models`(모델 · 옷차림 아틀라스 · 립싱크 트랙) · `--import-heightfields` · `--check-heightfields` 가 부릅니다.
 */
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Log/Logger.h"

#include "Editor/Common/Asset/AssetImportDigestUtil.h"
#include "Editor/Common/Asset/LipSyncImporter.h"
#include "Editor/Common/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Common/Asset/ModelImport/ModelImporter.h"
#include "Editor/Common/Asset/OutfitAtlasDef.h"
#include "Editor/Common/Asset/Texture/HeightfieldImporter.h"
#include "Editor/Common/Asset/Texture/TextureImportConfig.h"
#include "Editor/Common/Asset/Texture/TextureImporter.h"
#include "Editor/Common/EditorHeadlessEntry.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Base/Module/EditorAPI.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/Texture/TextureFormatFamily.h"

namespace sw::editor
{
    namespace
    {
        struct AssetImportEntryInternal
        {
            /** @brief 시작하지 못한 임포트(설정 · 종류 · 모드 오류)의 반환값입니다. 문제 수(0 이상)와 가른다. */
            static constexpr int32 kFailed = -1;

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
                const utf8* const  pKindLabel = runImport( kind, mode, summary );
                if ( pKindLabel == nullptr )
                    return AssetImportEntryInternal::kFailed;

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
                SW_LOG_INFO_ID( "AssetImportEntry.SourcesImportedProblems", "%# %#: %# sources, %# imported, %# problems.", pKindLabel, mode == WriteMode::CheckOnly ? "check" : "import", summary._sourceCount,
                                summary._importedCount, summary._listProblem.size() );
                return static_cast<int32>( summary._listProblem.size() );
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    int32 EditorHeadlessEntry::importAssets( uint32 kind, uint32 writeMode, const ISubsystemLocator* pService )
    {
        if ( writeMode > static_cast<uint32>( WriteMode::CheckOnly ) )
        {
            SW_LOG_ERROR_ID( "AssetImportEntry.UnknownWriteMode", "Unknown asset import write mode %#", writeMode );
            return AssetImportEntryInternal::kFailed;
        }
        // 인스턴스가 없는 헤드리스 호출이라 서비스 범위를 이 호출 동안만 묶는다(작업 시스템 · 로거 같은 엔진 서비스).
        if ( pService != nullptr )
            linkEditorSubsystems( *pService );
        const int32 result = AssetImportEntryInternal::importAssets( static_cast<EditorImportKind>( kind ), static_cast<WriteMode>( writeMode ) );
        if ( pService != nullptr )
            unlinkEditorSubsystems();
        return result;
    }
} // namespace sw::editor
