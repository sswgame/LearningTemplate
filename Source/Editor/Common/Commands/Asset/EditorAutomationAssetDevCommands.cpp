/**
 * @file EditorAutomationAssetDevCommands.cpp
 * @brief 시나리오가 저장소 에셋을 바꾸지 않고 에셋 편집 · 임포트 · 프리팹 만들기를 거치게 하는 콘솔 명령입니다(`asset.open` · `asset.import` · `prefab.create` …).
 * @details 쓰는 자리는 작업 폴더의 `Saved/Automation/`(콘텐츠 트리 밖)과 사본 도메인의 `scratch/import` 만 받는다 — 이 파일의 경로 검사가 그 문지기다.
 *          예전 `EditorDevCommands.cpp`(여러 기능의 콘솔 명령을 모은 파일)에서 뗐다. 플레이 · 씬 · 선택 명령은 그 기능의 명령 파일로 갔다.
 */
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationScratch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"
#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Common/Commands/Asset/EditorAssetFileCommands.h"
#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Commands/Scene/EditorInspectorCommands.h"
#include "Editor/Common/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Common/Commands/Scene/EditorSceneFileCommands.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/View/EditorCamera.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Console/DebugOverlaySubsystem.h"
#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Content/AssetGUID.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    // 콘솔 명령 — 시나리오 · 콘솔 입력 줄이 부른다(`DevCommandRegistrySubsystem`). 그 기능 옆에 둔다(언리얼 Exec 명령이 그 시스템 파일에 있는 것과 같다).
    namespace
    {
        struct EditorAutomationAssetCommandsInternal
        {
            /**
             * @brief `asset.import` 가 받는 임시 에셋 폴더(에셋 id)입니다. 사본 도메인(`AutomationScratch::kScratchDomain` — 실행 뿌리 아래, 콘텐츠 트리 밖)이라
             *        자동화 쓰기 게이트가 막지 않고 저장소에 남지 않는다. 자동화가 쓰는 에셋 폴더는 이 도메인 하나다(결정 5-11).
             */
            static constexpr const utf8* kImportTempFolder = AutomationScratch::kImportDomain;

            /** @brief `asset.snapshotScratch` 가 붙잡은 사본 파일의 글입니다(id → 글). 에디터 범위의 상태 저장소가 소유한다. */
            struct ScratchSnapshotState
            {
                unordered_map<string, string> _mapTextByID{};
            };

            /** @brief 마지막으로 `asset.open` 한 임시 에셋의 상태입니다. 감시 값 `Editor.TempAssetExists` 가 읽는다. 에디터 범위의 상태 저장소가 소유한다. */
            struct TempAssetState
            {
                AbsolutePath _lastPath{}; ///< 마지막으로 연 임시 에셋의 절대 경로. 연 적이 없으면 비어 있다
            };

            /**
             * @brief 임시 에셋 인자를 읽습니다. 자동화 산출물 폴더(`makeAutomationOutputFolderPath`) 아래이고 콘텐츠 트리 밖인 절대 경로일 때만 그 경로, 아니면 까닭을 담은 실패입니다.
             * @details 시나리오가 저장 단계를 밟아도 저장소 에셋이 바뀌지 않게 하는 문지기다. 절대 경로만 받는다(`scene.saveAs` 와 같다).
             */
            [[nodiscard]] static expected<AbsolutePath, DevCommandFailure> resolveTempAssetPath( const string& path )
            {
                expected<AbsolutePath, DevCommandFailure> absolutePath = DevCommandRegistrySubsystem::readDiskPathArgument( path );
                if ( absolutePath.has_value() == false )
                    return absolutePath;
                const string automationFolder = makeAutomationOutputFolderPath().str();
                if ( PathText::isPathUnderRoot( automationFolder, absolutePath->str(), RootInclusion::IncludeRoot ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> reasonBuilder;
                    reasonBuilder.appendFormat( "temp assets must be under Saved/Automation/: '%#'", absolutePath->str() );
                    return DevCommandFailure::make( reasonBuilder.view() );
                }
                const string& contentRoot = editor::getSubsystem<AssetPaths>().getRootFolderPath().str();
                if ( contentRoot.empty() == false && PathText::isPathUnderRoot( contentRoot, absolutePath->str(), RootInclusion::IncludeRoot ) )
                {
                    StringBuilder<constant::buffer::kMax256> reasonBuilder;
                    reasonBuilder.appendFormat( "temp assets must not be in the content tree: '%#'", absolutePath->str() );
                    return DevCommandFailure::make( reasonBuilder.view() );
                }
                return absolutePath;
            }

            /** @brief 임시 에셋 하나를 새 문서로 엽니다. 남은 옛 파일을 먼저 지워 매번 같은 상태(파일 없이 기본 문서)로 시작합니다. */
            static DevCommandResult runOpenTempAsset( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const expected<AbsolutePath, DevCommandFailure> readAbsolutePath = resolveTempAssetPath( listArgument[0] );
                if ( readAbsolutePath.has_value() == false )
                    return DevCommandFailure::make( readAbsolutePath.error()._reason );
                const AbsolutePath& absolutePath = *readAbsolutePath;
                if ( FileUtil::exists( absolutePath ) && FileUtil::removeFile( absolutePath ).has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "could not remove the old temp asset '%#'", absolutePath.str() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                (void)FileUtil::ensureFolderExists( absolutePath.getParent() ); // 못 만들면 ensure 가 폴더와 이유를 남기고 뒤따르는 쓰기가 실패로 답한다
                if ( EditorAssetCommands::openPath( absolutePath.str() ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "no editor opens '%#'", absolutePath.str() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                getEditorState<TempAssetState>()._lastPath = absolutePath;
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "opening %#", absolutePath.str() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /**
             * @brief 시나리오 사본 폴더(`<Scratch as="scratch/…"/>`)의 에셋 하나를 콘텐츠 브라우저 더블클릭처럼 엽니다.
             * @details Quick Open 은 파일 이름으로 찾아 원본과 사본이 같은 이름이면 둘 중 하나가 걸린다. 그래서 id 로 연다.
             *          `scratch/` 밖의 id 는 받지 않는다 — 시나리오가 추적 중인 원본을 열어 고치는 경로를 형식으로 막는다.
             */
            static DevCommandResult runOpenScratchAsset( const vector<string>& listArgument )
            {
                fixed_string<constant::buffer::kMax64> scratchPrefix;
                scratchPrefix.assignFormatTruncated( "%#/", AutomationScratch::kScratchDomain );
                const bool bBadID = listArgument.size() != 1 || StringUtil::startsWith( listArgument[0], scratchPrefix ) == false || PathText::hasParentComponent( listArgument[0] );
                if ( bBadID )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "asset.openScratch takes one asset id under %#", scratchPrefix );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                const optional<DiskPath> scratchPath  = editor::getSubsystem<AssetPaths>().findLooseFile( PathText::normalizePath( listArgument[0] ).str() );
                const string             absolutePath = scratchPath.has_value() ? scratchPath->str() : string{};
                if ( absolutePath.empty() )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "no scratch asset '%#' (does the scenario declare <Scratch>?)", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                // 콘텐츠 브라우저 · Quick Open 과 같게 에셋 id 로 연다(`openPath` 의 인자는 id 다).
                if ( EditorAssetCommands::openPath( listArgument[0] ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "no editor opens '%#'", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "opening %#", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /**
             * @brief 사본 폴더(`scratch/…`)의 파일 하나의 글을 다른 사본 파일에 덮어씁니다 — 바깥 편집기(텍스트 편집기 · git)의 저장과 같은 길(원자적 쓰기 → 파일 감시)을 시나리오가 밟게 한다.
             * @details 두 id 모두 `scratch/` 아래만 받는다 — 추적 중인 원본을 고치는 길을 형식으로 막는다(`asset.openScratch` 와 같다). 연쇄 리로드 시나리오(assetcascade)가 부모 머티리얼을 바꾼다.
             */
            static DevCommandResult runOverwriteScratchAsset( const vector<string>& listArgument )
            {
                fixed_string<constant::buffer::kMax64> scratchPrefix;
                scratchPrefix.assignFormatTruncated( "%#/", AutomationScratch::kScratchDomain );
                const auto isScratchID = [&scratchPrefix]( const string& id )
                { return StringUtil::startsWith( id, scratchPrefix ) && PathText::hasParentComponent( id ) == false; };
                if ( listArgument.size() != 2 || isScratchID( listArgument[0] ) == false || isScratchID( listArgument[1] ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "asset.overwriteScratch takes two asset ids under %# (source, target)", scratchPrefix );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                const AssetPaths&        assetPaths = editor::getSubsystem<AssetPaths>();
                const optional<DiskPath> sourcePath = assetPaths.findLooseFile( PathText::normalizePath( listArgument[0] ).str() );
                const optional<DiskPath> targetPath = assetPaths.findLooseFile( PathText::normalizePath( listArgument[1] ).str() );
                string                   text;
                if ( sourcePath.has_value() == false || targetPath.has_value() == false || FileUtil::readTextFile( *sourcePath, text ).has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "no scratch asset '%#' or '%#' (does the scenario declare <Scratch>?)", listArgument[0], listArgument[1] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                // 덮어써도 대상의 정체성은 그대로다(편집 저장처럼) — 원본의 GUID 머리까지 옮기면 대상을 GUID 로 가리키던 참조가 끊긴다.
                string      targetText;
                AssetWriter writer;
                if ( writer.readText( *targetPath, targetText ) )
                {
                    const AssetGUIDHeader identity     = AssetGUIDHeader::read( targetText );
                    optional<string>      withIdentity = identity._state == AssetGUIDHeaderState::Found ? AssetGUIDHeader::write( text, *identity._guid ) : optional<string>{ text };
                    if ( withIdentity.has_value() == false )
                    {
                        StringBuilder<constant::buffer::kMax256> replyBuilder;
                        replyBuilder.appendFormat( "'%#' has an unclosed XML declaration - nothing was written", listArgument[0] );
                        return DevCommandFailure::make( replyBuilder.view() );
                    }
                    text = std::move( *withIdentity );
                }
                if ( writer.writeText( *targetPath, text ) != AssetWriteResult::Written )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "could not write '%#'", targetPath->str() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "overwrote %# with %#", listArgument[1], listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief `scratch/` 아래 id 하나를 받아 그 사본 파일의 글을 읽습니다. id 가 틀렸거나 파일이 없으면 그 까닭입니다. */
            [[nodiscard]] static expected<string> readScratchText( const vector<string>& listArgument, const utf8* pCommand )
            {
                fixed_string<constant::buffer::kMax64> scratchPrefix;
                scratchPrefix.assignFormatTruncated( "%#/", AutomationScratch::kScratchDomain );
                const bool bBadID = listArgument.size() != 1 || StringUtil::startsWith( listArgument[0], scratchPrefix ) == false || PathText::hasParentComponent( listArgument[0] );
                if ( bBadID )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the command takes one asset id under the scratch folder", pCommand }.appendDetail( " " ).appendDetail( scratchPrefix ) );
                const optional<DiskPath> scratchPath = editor::getSubsystem<AssetPaths>().findLooseFile( PathText::normalizePath( listArgument[0] ).str() );
                string                   text;
                if ( scratchPath.has_value() == false || FileUtil::readTextFile( *scratchPath, text ).has_value() == false )
                    return unexpected( Error{ ErrorKind::NotFound, "no scratch asset (does the scenario declare <Scratch>?)", listArgument[0] } );
                return text;
            }

            /** @brief 사본 파일 하나의 지금 글을 붙잡습니다 — 저장 왕복의 첫 저장 뒤에 부르고, 다시 읽고 저장한 뒤 `asset.expectScratchUnchanged` 로 견준다. */
            static DevCommandResult runSnapshotScratchAsset( const vector<string>& listArgument )
            {
                expected<string> text = readScratchText( listArgument, "asset.snapshotScratch" );
                if ( text.has_value() == false )
                    return DevCommandFailure::make( AutomationStep::describeReason( text.error() ) );
                getEditorState<ScratchSnapshotState>()._mapTextByID.insert_or_assign( listArgument[0], std::move( *text ) );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "snapshot of %#", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /**
             * @brief 사본 파일의 글이 `asset.snapshotScratch` 때와 같은지 봅니다. 다르면(또는 붙잡은 적이 없으면) 실패입니다.
             * @details 저장 → 다시 읽기 → 저장이 같은 바이트여야 한다 — 다르면 읽기가 저장한 값을 잃었거나(대칭이 아니다) 저장이 결정적이지 않다.
             */
            static DevCommandResult runExpectScratchUnchanged( const vector<string>& listArgument )
            {
                const expected<string> text = readScratchText( listArgument, "asset.expectScratchUnchanged" );
                if ( text.has_value() == false )
                    return DevCommandFailure::make( AutomationStep::describeReason( text.error() ) );
                const unordered_map<string, string>& mapSnapshot = getEditorState<ScratchSnapshotState>()._mapTextByID;
                const auto                           iter        = mapSnapshot.find( listArgument[0] );
                if ( iter == mapSnapshot.end() )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "no snapshot of '%#' - run asset.snapshotScratch first", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                if ( iter->second != *text )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "'%#' changed after save, reload and save again - loading drops or alters what saving wrote", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "%# is unchanged", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /**
             * @brief `asset.select <에셋 id>` — 오브젝트 선택을 비우고 그 에셋 하나를 고릅니다(콘텐츠 브라우저에서 누른 것과 같은 선택). 인스펙터가 임포트 원본의 Import Settings 를 보인다.
             * @details 파일이 없으면 실패다 — 없는 id 를 고르면 인스펙터가 빈 상태라 뒤 단계가 무엇을 보는지 흐려진다.
             */
            static DevCommandResult runSelectAsset( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::make( "asset.select takes one asset id" );
                const optional<DiskPath> diskPath = editor::getSubsystem<AssetPaths>().toDiskPath( listArgument[0] );
                if ( diskPath.has_value() == false || FileUtil::isRegularFile( *diskPath ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "'%#' is not an asset file", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                EditorSelectionSubsystem& selection = editor::getMainSceneSelection();
                selection.clearObjectSelection();
                selection.selectAsset( listArgument[0] );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "selected %#", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief `scratch/` 아래 id 하나를 받아 그 사본 파일이 없으면 성공입니다 — 옮긴 뒤 저장이 옛 자리에 파일을 되살리지 않았는지 본다(감사 P0-4). */
            static DevCommandResult runExpectScratchMissing( const vector<string>& listArgument )
            {
                fixed_string<constant::buffer::kMax64> scratchPrefix;
                scratchPrefix.assignFormatTruncated( "%#/", AutomationScratch::kScratchDomain );
                const bool bBadID = listArgument.size() != 1 || StringUtil::startsWith( listArgument[0], scratchPrefix ) == false || PathText::hasParentComponent( listArgument[0] );
                if ( bBadID )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "asset.expectScratchMissing takes one asset id under %#", scratchPrefix );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                if ( editor::getSubsystem<AssetPaths>().findLooseFile( PathText::normalizePath( listArgument[0] ).str() ).has_value() )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "'%#' exists - a save wrote to the old place", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "%# is missing", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief `asset.expectScratchContains <scratch/… id> <글>` — 사본 파일에 그 글(공백 없는 한 낱말)이 있으면 성공입니다. 옮긴 문서의 편집이 새 자리에 저장됐는지 본다. */
            static DevCommandResult runExpectScratchContains( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 2 )
                    return DevCommandFailure::make( "asset.expectScratchContains takes an asset id under the scratch folder and one word" );
                const expected<string> text = readScratchText( vector<string>{ listArgument[0] }, "asset.expectScratchContains" );
                if ( text.has_value() == false )
                    return DevCommandFailure::make( AutomationStep::describeReason( text.error() ) );
                if ( text->find( listArgument[1] ) == string::npos )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "'%#' does not contain '%#'", listArgument[0], listArgument[1] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "%# contains %#", listArgument[0], listArgument[1] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief `scratch/` 아래 id 둘(원본 · 대상)을 디스크 옮기기 하나로 풉니다. 원본은 있는 파일, 대상은 만들 자리다(`AssetPaths::toDiskPath`). */
            [[nodiscard]] static expected<EditorAssetMove> readScratchMove( const vector<string>& listArgument, size_t argumentCount, const utf8* pCommand )
            {
                fixed_string<constant::buffer::kMax64> scratchPrefix;
                scratchPrefix.assignFormatTruncated( "%#/", AutomationScratch::kScratchDomain );
                const auto isScratchID = [&scratchPrefix]( const string& id )
                { return StringUtil::startsWith( id, scratchPrefix ) && PathText::hasParentComponent( id ) == false; };
                if ( listArgument.size() != argumentCount || isScratchID( listArgument[0] ) == false || isScratchID( listArgument[1] ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "wrong arguments - see the command's usage (two asset ids under the scratch folder first)", pCommand } );
                const optional<AbsolutePath> sourcePath      = EditorAssetFileCommands::findOperationPath( PathText::normalizePath( listArgument[0] ).str() );
                const optional<AbsolutePath> destinationPath = EditorAssetFileCommands::makeOperationPath( PathText::normalizePath( listArgument[1] ).str() );
                if ( sourcePath.has_value() == false )
                    return unexpected( Error{ ErrorKind::NotFound, "no scratch asset (does the scenario declare <Scratch>?)", listArgument[0] } );
                if ( destinationPath.has_value() == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the destination id has no disk place", listArgument[1] } );
                return EditorAssetMove{ *sourcePath, *destinationPath };
            }

            /**
             * @brief 사본 에셋 하나를 콘텐츠 브라우저의 이름 바꾸기 · 옮기기와 같은 길(`EditorAssetFileCommands::applyAssetMoves`)로 옮깁니다 — 이름 칸 입력 없이 시나리오가 부른다.
             * @details 역색인이 마지막 변경을 따라오지 않았으면 옮기지 않는다(시나리오가 `Editor.ReferenceIndexReady` 를 먼저 기다린다). 옮긴 뒤 진행 중인 스캔을 버린다 — 콘텐츠 브라우저와 같다.
             */
            static DevCommandResult runMoveScratchAsset( const vector<string>& listArgument )
            {
                const expected<EditorAssetMove> move = readScratchMove( listArgument, 2, "asset.moveScratch" );
                if ( move.has_value() == false )
                    return DevCommandFailure::make( AutomationStep::describeReason( move.error() ) );
                AssetHotReloadSubsystem& hotReload = editor::getSubsystem<AssetHotReloadSubsystem>();
                EditorAssetIndex* const  pIndex    = hotReload.findCurrentReferenceIndex();
                if ( pIndex == nullptr )
                    return DevCommandFailure::make( "the reference index has not caught up with the last file change - wait for Editor.ReferenceIndexReady first" );
                EditorAssetMovePlan plan;
                const bool          bMoved = EditorAssetFileCommands::applyAssetMoves( vector<EditorAssetMove>{ *move }, *pIndex, plan );
                hotReload.restartPendingReferenceScan();
                if ( bMoved == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "not moved - %#", plan._failure );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "moved %# to %#", listArgument[0], listArgument[1] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /**
             * @brief `asset.expectScratchMoveRefused <원본> <대상> <낱말>` — 옮기기 계획이 거절하고 그 이유에 낱말이 있으면 성공입니다(디스크는 건드리지 않는다).
             * @details 미저장 참조 문서의 "먼저 저장" 거절(감사 P0-4)을 시나리오가 본다. 낱말을 받는 까닭: 다른 이유(대상이 이미 있음)의 거절을 통과로 읽지 않게.
             */
            static DevCommandResult runExpectScratchMoveRefused( const vector<string>& listArgument )
            {
                const expected<EditorAssetMove> move = readScratchMove( listArgument, 3, "asset.expectScratchMoveRefused" );
                if ( move.has_value() == false )
                    return DevCommandFailure::make( AutomationStep::describeReason( move.error() ) );
                const EditorAssetIndex* const pIndex = editor::getSubsystem<AssetHotReloadSubsystem>().findCurrentReferenceIndex();
                if ( pIndex == nullptr )
                    return DevCommandFailure::make( "the reference index has not caught up with the last file change - wait for Editor.ReferenceIndexReady first" );
                EditorAssetMovePlan plan;
                if ( EditorAssetFileCommands::planAssetMoves( vector<EditorAssetMove>{ *move }, *pIndex, plan ) )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "'%#' could move to '%#' - the plan was expected to refuse", listArgument[0], listArgument[1] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                if ( plan._failure.find( listArgument[2] ) == string::npos )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "refused for another reason - %#", plan._failure );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "refused - %#", plan._failure );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /**
             * @brief 임시 폴더(`Saved/Automation/` 아래)를 만듭니다. 이미 있으면 성공입니다.
             * @details 에디터 저장은 없는 폴더를 만들지 않고 오류로 멈춘다(`FileUtil::writeFile`). 패널이 문서를 열지 않고 쓸 곳을 먼저 마련해야 하는 시나리오(타일맵 저장 왕복)가 쓴다.
             */
            static DevCommandResult runMakeTempFolder( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const expected<AbsolutePath, DevCommandFailure> readFolderPath = resolveTempAssetPath( listArgument[0] );
                if ( readFolderPath.has_value() == false )
                    return DevCommandFailure::make( readFolderPath.error()._reason );
                const AbsolutePath& folderPath = *readFolderPath;
                if ( FileUtil::ensureFolderExists( folderPath ).has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "could not create '%#'", folderPath.str() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "ready %#", folderPath.str() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief 시나리오가 끝날 때 임시 에셋 파일을 지웁니다. 파일이 없으면 할 일이 없으므로 성공입니다. */
            static DevCommandResult runRemoveTempAsset( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const expected<AbsolutePath, DevCommandFailure> readAbsolutePath = resolveTempAssetPath( listArgument[0] );
                if ( readAbsolutePath.has_value() == false )
                    return DevCommandFailure::make( readAbsolutePath.error()._reason );
                const AbsolutePath& absolutePath = *readAbsolutePath;
                if ( FileUtil::exists( absolutePath ) && FileUtil::removeFile( absolutePath ).has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "could not remove '%#'", absolutePath.str() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "removed %#", absolutePath.str() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /**
             * @brief 임포트 대상 폴더(에셋 id)를 절대 경로로 바꿉니다. 임시 에셋 폴더(`kImportTempFolder`) 아래일 때만 true 입니다.
             * @details 임포트한 에셋은 에셋 id 가 있어야 씬이 쓸 수 있다 — 작업 도메인의 가져오기 그릇 하나만 받는다.
             *          시나리오가 처음과 끝에 지운다(`asset.removeImportFolder`). 이 검사가 저장소 에셋을 지킨다.
             */
            [[nodiscard]] static expected<AbsolutePath> resolveImportFolder( const string& folderID )
            {
                const PathKey folderKey        = PathText::normalizePath( folderID );
                const bool    bOutsideTempArea = folderKey.isAtOrUnderComponent( kImportTempFolder ) == false || folderKey.view().find( ".." ) != string_view::npos; // 에셋 id 끼리(소문자)
                if ( bOutsideTempArea )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "imports go under the temporary asset folder", kImportTempFolder }.appendDetail( "/: " ).appendDetail( folderID ) );
                // 작업 도메인은 실행 뿌리 아래다(`AssetPaths::getScratchFolderPath`) — 콘텐츠 루트에 id 를 붙이지 않고 도메인 규칙으로 푼다.
                const optional<AbsolutePath> folder = EditorAssetFileCommands::makeOperationPath( folderKey.str() );
                if ( folder.has_value() == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the import folder does not resolve to a disk folder", folderID } );
                return *folder;
            }

            /**
             * @brief 원본 파일 하나를 임시 에셋 폴더로 가져옵니다. 콘텐츠 브라우저 Import 와 같은 경로(`EditorAssetFileCommands::importFiles`)이고
             *        OS 파일 대화상자만 건너뜁니다.
             * @details 원본은 절대 경로나 에셋 id 다(`readSourceFileArgument`). 같은 이름이 있으면 새 이름을 받으므로 시나리오는 먼저 폴더를 지운다.
             */
            static DevCommandResult runImportAsset( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 2 )
                    return DevCommandFailure::invalidArguments();
                const expected<AbsolutePath, DevCommandFailure> readSourcePath = EditorAssetFileCommands::readSourceFileArgument( listArgument[0] );
                if ( readSourcePath.has_value() == false )
                    return DevCommandFailure::make( readSourcePath.error()._reason );
                const AbsolutePath&          sourcePath = *readSourcePath;
                const expected<AbsolutePath> folderPath = resolveImportFolder( listArgument[1] );
                if ( folderPath.has_value() == false )
                    return DevCommandFailure::make( AutomationStep::describeReason( folderPath.error() ) );
                if ( EditorAssetFileCommands::importFiles( *folderPath, { sourcePath } ) != 1 )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "could not import '%#' into '%#'", sourcePath.str(), listArgument[1] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "imported %# into %#", PathText::getFileNamePart( sourcePath.str() ), listArgument[1] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /**
             * @brief 임시 에셋 폴더(`kImportTempFolder`)의 에셋 하나의 내용을 원본 파일로 바꾸고 GUID 가 그대로인지 봅니다 — 에디터 "내용 바꾸기"
             *        (`EditorAssetFileCommands::replaceAssetContent`)와 같은 길이다. 대상은 임시 폴더만 받는다(추적 중인 에셋을 시나리오가 고치지 않게).
             * @details 바꾸기 전에 GUID 가 없으면 실패다 — 가져오기(`asset.import`)가 새 GUID 를 줬는지도 함께 본다.
             */
            static DevCommandResult runReplaceAssetContent( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 2 )
                    return DevCommandFailure::invalidArguments();
                const expected<AbsolutePath, DevCommandFailure> readSourcePath = EditorAssetFileCommands::readSourceFileArgument( listArgument[1] );
                if ( readSourcePath.has_value() == false )
                    return DevCommandFailure::make( readSourcePath.error()._reason );
                const AbsolutePath& sourcePath = *readSourcePath;
                const PathKey       targetKey  = PathText::normalizePath( listArgument[0] );
                const string        targetID   = targetKey.str();
                if ( targetKey.isAtOrUnderComponent( kImportTempFolder ) == false || targetID.find( ".." ) != string::npos )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "asset.replaceContent takes a target under %#/", kImportTempFolder );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                const optional<AbsolutePath> targetPath = EditorAssetFileCommands::findOperationPath( targetID );
                AssetIdentityRules           rules;
                if ( targetPath.has_value() == false || rules.load( ProcessRoots::get()._project ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "no asset '%#' or no asset identity rules", targetID );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                const optional<AssetGUID> before = rules.readIdentity( *targetPath, targetID );
                if ( before.has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "'%#' has no asset GUID - asset.import gives one", targetID );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                if ( EditorAssetFileCommands::replaceAssetContent( *targetPath, sourcePath ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "could not replace '%#'", targetID );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                const optional<AssetGUID> after = rules.readIdentity( *targetPath, targetID );
                if ( after.has_value() == false || *after != *before )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "'%#' lost its asset GUID %#", targetID, before->toString() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replaced %# and kept guid %#", targetID, before->toString() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief 시나리오의 처음과 끝에 임시 에셋 폴더 하나를 통째로 지웁니다. 폴더가 없으면 할 일이 없으므로 성공입니다. */
            static DevCommandResult runRemoveImportFolder( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const expected<AbsolutePath> folderPath = resolveImportFolder( listArgument[0] );
                if ( folderPath.has_value() == false )
                    return DevCommandFailure::make( AutomationStep::describeReason( folderPath.error() ) );
                if ( FileUtil::removeFolder( *folderPath ).has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "could not remove '%#'", folderPath->str() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "removed %#", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief 마지막 `asset.open` 의 파일이 디스크에 있으면 1 입니다. 연 적이 없으면 0 입니다. */
            [[nodiscard]] static bool readTempAssetExists( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const AbsolutePath& path = getEditorState<TempAssetState>()._lastPath;
                outValue                 = ( path.empty() == false && FileUtil::exists( path ) ) ? 1.0 : 0.0;
                return true;
            }

            /**
             * @brief 고른 오브젝트(주 선택)를 임시 프리팹 파일로 저장하고 그 오브젝트를 프리팹 인스턴스로 연결합니다(유니티의 "오브젝트를 Project 로 끌어 프리팹 만들기").
             * @details 경로는 `asset.open` 과 같은 임시 에셋 규칙(작업 폴더의 `Saved/Automation/` 아래, 콘텐츠 트리 밖)이고 확장자(`.prefab.xml` · `.prefab.json`)가
             *          형식을 정한다. 시나리오가 저장소 에셋을 바꾸지 않고 프리팹 만들기, 고치기, 적용을 거치는 경로다. 시나리오를 반복하므로 이미 있는 파일은 덮어쓴다.
             */
            static DevCommandResult runCreatePrefab( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 || editor::isEditorShellActive() == false )
                    return DevCommandFailure::invalidArguments();
                const expected<AbsolutePath, DevCommandFailure> readAbsolutePath = resolveTempAssetPath( listArgument[0] );
                if ( readAbsolutePath.has_value() == false )
                    return DevCommandFailure::make( readAbsolutePath.error()._reason );
                const AbsolutePath& absolutePath = *readAbsolutePath;
                if ( EditorPlaySessionSubsystem::validateSceneEdit( "Create prefab" ) == false ) // 플레이 중인 상태를 프리팹 파일에 쓰지 않는다(Apply to prefab 과 같은 규칙)
                    return DevCommandFailure::make( "scene edits are not allowed now - stop playing first" );
                // 놓인 프리팹 테이블(워크스페이스)이 메인 씬의 것이므로 메인 선택을 쓴다.
                GameObject* pObject = editor::getMainSceneSelection().getPrimaryObject();
                if ( pObject == nullptr )
                    return DevCommandFailure::make( "select the object to turn into a prefab first" );
                const EditorInspectorCommands::AttachResult applied = EditorInspectorCommands::attachChildPrefabInstances( pObject ); // 옮긴 수는 로그가 알린다
                if ( applied.isRejected() )
                    return DevCommandFailure::make( applied._rejectReason );
                PrefabAsset asset;
                asset.setFromGameObject( pObject );
                if ( asset.saveToFile( absolutePath ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "could not write the prefab '%#'", absolutePath.str() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                // 캐시 · 놓인 프리팹 표는 에셋 id 로 찾는다 — 작업 폴더의 `Saved/` 는 시나리오가 붙인 디스크 도메인이다.
                const string prefabID = editor::getSubsystem<AssetPaths>().toAssetID( absolutePath );
                if ( prefabID.empty() )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "'%#' is not under a mounted disk domain - run it from a scenario", absolutePath.str() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                // 같은 경로를 다시 만들면 캐시의 옛 내용으로 스폰하지 않게 다음 로드가 파일을 다시 읽게 한다.
                (void)editor::getSubsystem<AssetManager>().getAssetCache<PrefabCache>().reload( AssetID{ prefabID } ); // 방금 이 명령이 쓴 파일이다 — 못 읽으면 캐시가 오류를 남겼다
                editor::getSubsystem<EditorWorkspaceSubsystem>().setPlacedPrefabPath( *pObject, prefabID );
                editor::getSubsystem<EditorWorkspaceSubsystem>().markSceneUnsaved();
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "created prefab %# from %#", absolutePath.str(), pObject->getName().c_str() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /**
             * @brief 프리팹 인스턴스 하나를 활성 씬 루트에 스폰하고 고릅니다. 콘텐츠 브라우저에서 끌어 놓기와 같은 경로이고 되돌리기를 하나 남깁니다.
             * @details `Saved/` 로 시작하는 경로는 `prefab.create` 가 만든 임시 프리팹(작업 폴더 기준)이라 시나리오가 붙인 `saved` 도메인의 id 로 바꿔 스폰하고, 나머지는 에셋 id 다.
             */
            static DevCommandResult runSpawnPrefab( const vector<string>& listArgument )
            {
                GameObjectManager* pManager = editor::getActiveObjectManager();
                if ( listArgument.size() != 1 || pManager == nullptr )
                    return DevCommandFailure::invalidArguments();
                string path = listArgument[0];
                // 인자는 에셋 경로이거나 절대 디스크 경로다 — 글자(`Saved/`)로 추측하지 않는다. 디스크 경로는 이 경계에서 한 번 에셋 경로로 바꾼다.
                if ( PathText::isAbsolutePath( path ) )
                {
                    const expected<AbsolutePath, DevCommandFailure> readAbsolutePath = resolveTempAssetPath( listArgument[0] );
                    if ( readAbsolutePath.has_value() == false )
                        return DevCommandFailure::make( readAbsolutePath.error()._reason );
                    const AbsolutePath& absolutePath = *readAbsolutePath;
                    path                             = editor::getSubsystem<AssetPaths>().toAssetID( absolutePath ); // 시나리오가 붙인 `saved` 도메인의 id
                    if ( path.empty() )
                    {
                        StringBuilder<constant::buffer::kMax256> replyBuilder;
                        replyBuilder.appendFormat( "'%#' is not under a mounted disk domain - run it from a scenario", absolutePath.str() );
                        return DevCommandFailure::make( replyBuilder.view() );
                    }
                }
                const GameObject* pSpawned = EditorAssetCommands::spawnPrefab( pManager, path.c_str(), EditorPrefabSpawnDesc{} );
                if ( pSpawned == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "could not spawn '%#'", path );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "spawned %#", pSpawned->getName().c_str() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( OpenTempAsset, "asset.open", "asset.open <path>",
                    "Open a new document at a temp path under Saved/Automation/ in its editor panel (an old file there is removed first)",
                    &EditorAutomationAssetCommandsInternal::runOpenTempAsset );
    SW_DEV_COMMAND( OpenScratchAsset, "asset.openScratch", "asset.openScratch <scratch/...asset id>",
                    "Open an asset of a scenario's <Scratch> copy in its editor panel by asset id (Quick Open matches by file name and can pick the original)",
                    &EditorAutomationAssetCommandsInternal::runOpenScratchAsset );
    SW_DEV_COMMAND( OverwriteScratchAsset, "asset.overwriteScratch", "asset.overwriteScratch <scratch/...source id> <scratch/...target id>",
                    "Overwrite a scratch asset with another scratch file's text the way an outside editor saves (atomic write, the file watch reports it)",
                    &EditorAutomationAssetCommandsInternal::runOverwriteScratchAsset );
    SW_DEV_COMMAND( SnapshotScratchAsset, "asset.snapshotScratch", "asset.snapshotScratch <scratch/...asset id>",
                    "Remember the current text of a scratch asset (save round trips compare against it with asset.expectScratchUnchanged)",
                    &EditorAutomationAssetCommandsInternal::runSnapshotScratchAsset );
    SW_DEV_COMMAND( ExpectScratchUnchanged, "asset.expectScratchUnchanged", "asset.expectScratchUnchanged <scratch/...asset id>",
                    "Fail unless a scratch asset still has the text asset.snapshotScratch remembered (save, reload and save again must give the same bytes)",
                    &EditorAutomationAssetCommandsInternal::runExpectScratchUnchanged );
    SW_DEV_COMMAND( SelectAsset, "asset.select", "asset.select <asset id>",
                    "Clear the object selection and select one asset the way the Content Browser does (the inspector shows an import source's Import Settings)",
                    &EditorAutomationAssetCommandsInternal::runSelectAsset );
    SW_DEV_COMMAND( ExpectScratchMissing, "asset.expectScratchMissing", "asset.expectScratchMissing <scratch/...asset id>",
                    "Fail if a scratch asset exists (a save after a move must not bring the old file back)", &EditorAutomationAssetCommandsInternal::runExpectScratchMissing );
    SW_DEV_COMMAND( ExpectScratchContains, "asset.expectScratchContains", "asset.expectScratchContains <scratch/...asset id> <word>",
                    "Fail unless a scratch asset's text contains the word", &EditorAutomationAssetCommandsInternal::runExpectScratchContains );
    SW_DEV_COMMAND( MoveScratchAsset, "asset.moveScratch", "asset.moveScratch <scratch/...source id> <scratch/...destination id>",
                    "Move or rename a scratch asset the way the Content Browser does (fixes references, open documents follow)",
                    &EditorAutomationAssetCommandsInternal::runMoveScratchAsset );
    SW_DEV_COMMAND( ExpectScratchMoveRefused, "asset.expectScratchMoveRefused", "asset.expectScratchMoveRefused <scratch/...source id> <scratch/...destination id> <word>",
                    "Fail unless planning that move is refused for a reason containing the word (nothing changes on disk)",
                    &EditorAutomationAssetCommandsInternal::runExpectScratchMoveRefused );
    SW_DEV_COMMAND( MakeTempFolder, "asset.makeTempFolder", "asset.makeTempFolder <folder>", "Create a temp folder under Saved/Automation/ (editor saves do not create missing folders)",
                    &EditorAutomationAssetCommandsInternal::runMakeTempFolder );
    SW_DEV_COMMAND( RemoveTempAsset, "asset.removeTemp", "asset.removeTemp <path>", "Remove a temp asset file under Saved/Automation/",
                    &EditorAutomationAssetCommandsInternal::runRemoveTempAsset );
    SW_DEV_COMMAND( ImportAsset, "asset.import", "asset.import <source file> <scratch/import/...folder>",
                    "Import a file into a temp asset folder the way Content Browser Import does, without the file dialog",
                    &EditorAutomationAssetCommandsInternal::runImportAsset );
    SW_DEV_COMMAND( ReplaceAssetContent, "asset.replaceContent", "asset.replaceContent <scratch/import/...target id> <source file>",
                    "Replace an imported asset's content with another file the way the editor's Replace Content does - fails unless the asset keeps its GUID",
                    &EditorAutomationAssetCommandsInternal::runReplaceAssetContent );
    SW_DEV_COMMAND( RemoveImportFolder, "asset.removeImportFolder", "asset.removeImportFolder <scratch/import/...folder>",
                    "Remove a temp asset folder that asset.import filled", &EditorAutomationAssetCommandsInternal::runRemoveImportFolder );
    SW_AUTOMATION_WATCH( editorTempAssetExists, "Editor.TempAssetExists", "1 when the file of the last asset.open exists on disk",
                         &EditorAutomationAssetCommandsInternal::readTempAssetExists, Simulation );
    SW_DEV_COMMAND( CreatePrefab, "prefab.create", "prefab.create <Saved/Automation/...prefab.xml>",
                    "Save the selected object as a temp prefab under Saved/Automation/ and link the object to it as an instance", &EditorAutomationAssetCommandsInternal::runCreatePrefab );
    SW_DEV_COMMAND( SpawnPrefab, "prefab.spawn", "prefab.spawn <path.prefab.xml>", "Spawn a prefab instance at the scene root and select it (one undo step)",
                    &EditorAutomationAssetCommandsInternal::runSpawnPrefab );
} // namespace sw::editor
