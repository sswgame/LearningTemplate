/**
 * @file AssetImportEntry.cpp
 * @brief 에디터 모듈의 헤드리스 에셋 임포트 진입점(`EditorAPI::importAssets`)입니다. `App --import-textures` · `--check-textures` ·
 *        `--import-models` · `--check-models`(모델 · 옷차림 아틀라스 · 립싱크 트랙) · `--import-heightfields` · `--check-heightfields` 가 부릅니다.
 */
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/Duration.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/thread.h"
#include "Core/Log/Logger.h"
#include "Core/Process/StandardInputReader.h"
#include "Core/String/StringUtil.h"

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

#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/Texture/TextureFormatFamily.h"

#include "Host/ModuleAPI/ABI/EditorAPI.h"

namespace sw::editor
{
    namespace
    {
        struct AssetImportEntryInternal
        {
            /** @brief 시작하지 못한 임포트(설정 · 종류 · 모드 오류)의 반환값입니다. 문제 수(0 이상)와 가른다. */
            static constexpr int32 kFailed = -1;

            /** @brief 덮어쓰기 질문의 답을 기다리며 입력을 들여다보는 간격입니다(사람이 치는 답이라 짧을 까닭이 없다). */
            static constexpr Duration kAnswerPoll = Duration::fromMilliseconds( 50 );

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
                        // 립싱크 트랙은 얼굴(모델 결과)과 함께 쓰는 산출물이라 모델 종류에 붙인다 — 종류를 새로 두면 ModuleAPI ABI 를 바꿔야 한다.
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

            /**
             * @brief 제 산출물이 아닌 파일을 덮게 되어 임포트하지 않은 원본(`AssetImportSummary::_listOverwriteRefused`)이 있으면 터미널에서 덮을지 묻고, `y` 면 그 파일을 지웁니다.
             * @details 언리얼 임포트의 덮어쓰기 확인 자리다. 자동 실행(`-unattended`)은 묻지 않고 실패로 남긴다. 표준 입력이 닫혀 있으면(EOF) 답이 없는 것으로 보고 덮지 않는다 —
             *          Windows App 은 GUI 서브시스템이라 콘솔 창에서 띄우면 표준 입력이 없다(Git Bash 처럼 파이프로 띄우면 답할 수 있다). 열린 파이프는 답이 올 때까지 기다린다.
             * @return 덮을 파일을 모두 지웠으면 true 입니다(부른 쪽이 같은 종류를 한 번 더 임포트한다).
             */
            static bool confirmOverwrite( const AssetImportSummary& summary )
            {
                if ( summary._listOverwriteRefused.empty() || editor::getSubsystem<CommandLine>().isAutomatedRun() )
                    return false;
                vector<AbsolutePath> listTarget;
                for ( const AssetOverwriteRefusal& refusal : summary._listOverwriteRefused )
                {
                    for ( const AbsolutePath& target : refusal._listTarget )
                    {
                        SW_LOG_WARNING_ID( "AssetImportEntry.OverwriteTarget", "Importing '%#' would overwrite '%#', which is not one of its outputs", refusal._assetPath, target.str() );
                        listTarget.push_back( target );
                    }
                }
                SW_LOG_WARNING_ID( "AssetImportEntry.OverwriteQuestion", "Overwrite these %# file(s) and import again? Type y and Enter to overwrite - anything else keeps them", listTarget.size() );
                StandardInputReader reader;
                reader.start();
                vector<string> listLine;
                while ( listLine.empty() && reader.isEndOfInput() == false )
                {
                    ThreadUtil::sleep( kAnswerPoll );
                    reader.pollLines( listLine );
                }
                reader.pollLines( listLine ); // 입력이 닫히기 직전에 온 줄(`echo y | App …`)
                const bool bAccepted = listLine.empty() == false && StringUtil::equals( StringUtil::trim( listLine.front() ), "y", TextCase::IgnoreCase );
                if ( bAccepted == false )
                {
                    SW_LOG_INFO_ID( "AssetImportEntry.OverwriteDeclined", "Kept the %# file(s) - their sources stay unimported", listTarget.size() );
                    return false;
                }
                return AssetImportDigestUtil::removeOverwriteTargets( listTarget );
            }

            /** @brief 종류 하나를 대조하거나 임포트합니다. 반환은 남은 문제 수이고, 설정을 읽지 못하거나 모르는 종류면 음수입니다. 덮어쓰기를 허락받으면 한 번 더 임포트한다(다시 묻지 않는다). */
            static int32 importAssets( EditorImportKind kind, WriteMode mode )
            {
                AssetImportSummary summary;
                const utf8* const  pKindLabel = runImport( kind, mode, summary );
                if ( pKindLabel == nullptr )
                    return AssetImportEntryInternal::kFailed;
                if ( confirmOverwrite( summary ) )
                {
                    // 다시 돈 결과가 이 실행의 결과다 — 맞던 원본의 산출물 표도 다시 모인다(`syncOutputTable`). 앞서 임포트한 수만 더한다.
                    const uint32 firstImportedCount = summary._importedCount;
                    summary                         = AssetImportSummary{};
                    if ( runImport( kind, mode, summary ) == nullptr )
                        return AssetImportEntryInternal::kFailed;
                    summary._importedCount += firstImportedCount;
                }

                summary.writePendingMeta( editor::getSubsystem<CommandLine>() );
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
