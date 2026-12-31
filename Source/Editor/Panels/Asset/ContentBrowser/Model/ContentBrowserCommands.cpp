/**
 * @file ContentBrowserCommands.cpp
 * @brief 에셋 맥락 메뉴 · 단축키 명령(`asset.*`)과 `content.open` 입니다. 메뉴 · 키 · 팔레트가 같은 명령을 부른다(R4).
 * @details 명령은 모델을 바꾸므로 View 가 아니라 여기(Model)에 있다. 버전 관리 · 탐색기 · 클립보드는 바로 부르고, 창이 열어야 하는 것(이름 칸 · 지우기 확인 ·
 *          참조 결과 창 · 폴더 이동)은 ViewModel 요청(`ContentBrowserViewModel::postRequest`)으로 넣는다 — 창이 닫혀 있으면 열고 꺼낸다(언리얼 Sync to Content Browser).
 *          대상 id 는 에셋 id 를 올린 에셋 페이로드 id 다(`EditorDragPayload::registerAssetID` — 끌기와 같은 한 형식). 대상이 없으면(단축키) 창이 내건 지금 선택이다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Asset/EditorAssetIndex.h"
#include "Editor/Base/Commands/EditorCommandIDs.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/SourceControl/EditorSourceControlSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserViewModel.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/UI/Input/UIClipboardSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct ContentBrowserCommandsInternal
        {
            /** @brief 누른 항목, 없으면 선택 스냅숏의 첫 항목 id 입니다. 둘 다 없으면 0 입니다(창의 지금 선택을 쓴다). */
            static uint64 findTargetID( const EditorCommandTarget& target )
            {
                return target._hoveredID != 0 ? target._hoveredID : ( target._listSelectedID.empty() ? 0 : target._listSelectedID.front() );
            }

            /** @brief 대상 에셋의 절대 경로입니다. 누른 항목 → 선택 스냅숏 → 창의 지금 선택 순서로 고릅니다. 없으면 빈 문자열입니다. */
            static AbsolutePath findTargetPath( const EditorCommandTarget& target )
            {
                const uint64 targetID = findTargetID( target );
                if ( targetID != 0 )
                    return ContentBrowserViewModel::findPayloadAssetFile( targetID ); // 모르는 id · 디스크에 없는 에셋이면 빈 경로 — 명령이 꺼진다
                return ContentBrowserViewModel::findPublishedSelection();
            }

            static bool hasTarget( const EditorCommandTarget& target ) { return findTargetPath( target ).empty() == false; }

            /** @brief 대상 경로 @p path(`findTargetPath( target )`)가 폴더가 아닌 파일이면 true 입니다. 창의 선택은 창이 적어 둔 값을 읽습니다. */
            static bool isFileTargetPath( const EditorCommandTarget& target, const AbsolutePath& path )
            {
                if ( findTargetID( target ) == 0 )
                    return ContentBrowserViewModel::isPublishedSelectionFile();
                return path.empty() == false && FileUtil::isFolder( path ) == false;
            }

            /** @brief 대상이 폴더가 아닌 파일이면 true 입니다(이름 바꾸기 · 복제 · 지우기 · 참조 · 잠금). */
            static bool hasFileTarget( const EditorCommandTarget& target ) { return isFileTargetPath( target, findTargetPath( target ) ); }

            static bool hasTextAssetTarget( const EditorCommandTarget& target )
            {
                const string path = findTargetPath( target ).str();
                return path.empty() == false && EditorAssetIndex::isTextAsset( path );
            }

            /** @brief 대상 파일의 잠금 상태가 @p bLocked 이고 공급자가 잠금을 다루면 true 입니다(대상 경로 · 폴더 검사는 한 번만 한다). */
            static bool isFileLockState( const EditorCommandTarget& target, bool bLocked )
            {
                const AbsolutePath path = findTargetPath( target );
                if ( isFileTargetPath( target, path ) == false )
                    return false;
                const EditorSourceControlSubsystem& sourceControl = EditorSubsystem::getInEditorScope<EditorSourceControlSubsystem>();
                return sourceControl.getProvider().canLock() && ( sourceControl.findLock( path ) != nullptr ) == bLocked;
            }

            static bool canLock( const EditorCommandTarget& target ) { return isFileLockState( target, false ); }

            static bool canUnlock( const EditorCommandTarget& target ) { return isFileLockState( target, true ); }

            static bool canRefreshSourceControl( const EditorCommandTarget& target ) { return hasFileTarget( target ) && EditorSubsystem::getInEditorScope<EditorSourceControlSubsystem>().getProvider().canLock(); }

            static void lockAsset( const EditorCommandTarget& target ) { (void)EditorSubsystem::getInEditorScope<EditorSourceControlSubsystem>().requestLock( findTargetPath( target ) ); } // 결과는 공급자가 알린다

            static void unlockAsset( const EditorCommandTarget& target ) { (void)EditorSubsystem::getInEditorScope<EditorSourceControlSubsystem>().requestUnlock( findTargetPath( target ) ); } // 결과는 공급자가 알린다

            static void refreshSourceControl( const EditorCommandTarget& /*target*/ ) { EditorSubsystem::getInEditorScope<EditorSourceControlSubsystem>().requestRefresh(); }

            static void showInExplorer( const EditorCommandTarget& target ) { ContentBrowserViewModel::showInFileExplorer( findTargetPath( target ).str() ); }

            /** @brief 운영체제 클립보드에 씁니다. 엔진 클립보드를 그대로 써서(언리얼 에디터도 `FPlatformApplicationMisc::ClipboardCopy` 하나) ImGui 를 거치지 않는다. */
            static void copyText( string_view text )
            {
                if ( EditorSubsystem::getSubsystem<UIClipboardSubsystem>().setText( text ) == false )
                    SW_LOG_WARNING_ID( "ContentBrowserCommands.ClipboardWriteFailed", "Could not write the path to the clipboard" );
            }

            static void copyRelativePath( const EditorCommandTarget& target ) { copyText( EditorPaths::getAssetPaths().toAssetID( findTargetPath( target ) ) ); }

            static void copyAbsolutePath( const EditorCommandTarget& target ) { copyText( findTargetPath( target ).str() ); }

            /** @brief 창 요청 @p type 를 대상 에셋으로 넣습니다. 대상이 없으면 아무것도 하지 않습니다. */
            static void postForTarget( ContentBrowserRequestType type, const EditorCommandTarget& target )
            {
                const AbsolutePath path = findTargetPath( target );
                if ( path.empty() == false )
                    ContentBrowserViewModel::postRequest( type, path );
            }

            /** @brief 대상 에셋의 폴더를 열고 그 에셋을 고릅니다(언리얼 Browse to Asset — 인스펙터 에셋 칸의 행 메뉴가 부른다). */
            static void revealAsset( const EditorCommandTarget& target ) { postForTarget( ContentBrowserRequestType::Reveal, target ); }

            static void findReferences( const EditorCommandTarget& target ) { postForTarget( ContentBrowserRequestType::ShowReferences, target ); }

            static void showDependencies( const EditorCommandTarget& target ) { postForTarget( ContentBrowserRequestType::ShowDependencies, target ); }

            static void renameAsset( const EditorCommandTarget& target ) { postForTarget( ContentBrowserRequestType::Rename, target ); }

            static void duplicateAsset( const EditorCommandTarget& target ) { postForTarget( ContentBrowserRequestType::Duplicate, target ); }

            /** @brief 지우기 전에 확인한다(파일은 휴지통으로). 모달은 창이 메뉴 밖의 창 단위에서 연다. */
            static void deleteAsset( const EditorCommandTarget& target ) { postForTarget( ContentBrowserRequestType::Delete, target ); }

            /** @brief `content.open <에셋 폴더>` 명령입니다. 콘텐츠 브라우저를 열고 그 폴더로 이동합니다. 언리얼의 Sync to Content Browser 와 같습니다. */
            static DevCommandResult runContentOpen( const vector<string>& listArgument )
            {
                const AbsolutePath folderAbs = ContentBrowserViewModel::findAssetFile( PathUtil::normalizePath( listArgument[0] ).str() );
                if ( FileUtil::isFolder( folderAbs ) == false )
                    return DevCommandFailure::invalidArguments();
                ContentBrowserViewModel::postRequest( ContentBrowserRequestType::OpenFolder, folderAbs );
                return DevCommandReply::okFormat( "content browser at %#", listArgument[0] );
            }
        };
    } // namespace

    SW_DEV_COMMAND( ContentOpen, "content.open", "content.open <asset folder>", "Show an asset folder in the Content Browser (e.g. dev/editor/models)",
                    &ContentBrowserCommandsInternal::runContentOpen );
    // 맥락 메뉴 차례: 100 탐색기 · 경로, 200 참조, 300 버전 관리, 900 파일 편집.
    SW_EDITOR_COMMAND( AssetShowInExplorer, "asset.showInExplorer", "Show in Explorer", "Opens the folder of this asset in the file explorer",
                       EditorCommandInfo( "Asset", SW_EDITOR_ICON_NAME( "FolderOpen" ) ).inContextMenu( EditorCommandTargetType::Asset, 100 ),
                       &ContentBrowserCommandsInternal::showInExplorer, &ContentBrowserCommandsInternal::hasTarget, NoScene, nullptr );
    SW_EDITOR_COMMAND( AssetCopyRelativePath, "asset.copyRelativePath", "Copy Relative Path", "Copies the asset path below the content folder to the clipboard",
                       EditorCommandInfo( "Asset" ).inContextMenu( EditorCommandTargetType::Asset, 110 ).inScope( EditorKeyScope::panel( editorpanel::kContentBrowser ) ).withKey( Key::C, ModifierKey::Ctrl ),
                       &ContentBrowserCommandsInternal::copyRelativePath, &ContentBrowserCommandsInternal::hasTarget, NoScene, nullptr );
    SW_EDITOR_COMMAND( AssetCopyAbsolutePath, "asset.copyAbsolutePath", "Copy Absolute Path", "Copies the full disk path of this asset to the clipboard",
                       EditorCommandInfo( "Asset" ).inContextMenu( EditorCommandTargetType::Asset, 120 ),
                       &ContentBrowserCommandsInternal::copyAbsolutePath, &ContentBrowserCommandsInternal::hasTarget, NoScene, nullptr );
    SW_EDITOR_COMMAND( AssetBrowseTo, EditorCommandIDs::kAssetBrowseTo, "Browse to Asset", "Show the asset in the Content Browser",
                       EditorCommandInfo( "Asset", SW_EDITOR_ICON_NAME( "FolderOpen" ) ).hiddenInPalette(),
                       &ContentBrowserCommandsInternal::revealAsset, &ContentBrowserCommandsInternal::hasFileTarget, NoScene, nullptr );
    SW_EDITOR_COMMAND( AssetFindReferences, EditorCommandIDs::kAssetFindReferences, "Find References", "Lists the assets and scenes that use this asset",
                       EditorCommandInfo( "Asset" ).inContextMenu( EditorCommandTargetType::Asset, 200 ),
                       &ContentBrowserCommandsInternal::findReferences, &ContentBrowserCommandsInternal::hasFileTarget, NoScene, nullptr );
    SW_EDITOR_COMMAND( AssetShowDependencies, "asset.showDependencies", "Show Dependencies", "Lists the assets that this asset uses",
                       EditorCommandInfo( "Asset" ).inContextMenu( EditorCommandTargetType::Asset, 210 ),
                       &ContentBrowserCommandsInternal::showDependencies, &ContentBrowserCommandsInternal::hasTextAssetTarget, NoScene, nullptr );
    SW_EDITOR_COMMAND( AssetLock, "asset.lock", "Check Out (Lock)", "Locks this file in source control so that others cannot change it",
                       EditorCommandInfo( "Asset", SW_EDITOR_ICON_NAME( "Lock" ) ).inContextMenu( EditorCommandTargetType::Asset, 300 ),
                       &ContentBrowserCommandsInternal::lockAsset, &ContentBrowserCommandsInternal::canLock, NoScene, nullptr );
    SW_EDITOR_COMMAND( AssetUnlock, "asset.unlock", "Release Lock", "Releases your source control lock on this file",
                       EditorCommandInfo( "Asset", SW_EDITOR_ICON_NAME( "Unlock" ) ).inContextMenu( EditorCommandTargetType::Asset, 310 ),
                       &ContentBrowserCommandsInternal::unlockAsset, &ContentBrowserCommandsInternal::canUnlock, NoScene, nullptr );
    SW_EDITOR_COMMAND( AssetRefreshSourceControl, "asset.refreshSourceControl", "Refresh Source Control", "Reads the source control state of the files again",
                       EditorCommandInfo( "Asset" ).inContextMenu( EditorCommandTargetType::Asset, 320 ),
                       &ContentBrowserCommandsInternal::refreshSourceControl, &ContentBrowserCommandsInternal::canRefreshSourceControl, NoScene, nullptr );
    SW_EDITOR_COMMAND( AssetRename, "asset.rename", "Rename", "Renames this asset and updates the references to it",
                       EditorCommandInfo( "Asset" ).inContextMenu( EditorCommandTargetType::Asset, 900 ).inScope( EditorKeyScope::panel( editorpanel::kContentBrowser ) ).withKey( Key::F2 ),
                       &ContentBrowserCommandsInternal::renameAsset, &ContentBrowserCommandsInternal::hasFileTarget, NoScene, nullptr );
    SW_EDITOR_COMMAND( AssetDuplicate, "asset.duplicate", "Duplicate", "Makes a copy of this asset in the same folder",
                       EditorCommandInfo( "Asset" ).inContextMenu( EditorCommandTargetType::Asset, 910 ).inScope( EditorKeyScope::panel( editorpanel::kContentBrowser ) ).withKey( Key::D, ModifierKey::Ctrl ),
                       &ContentBrowserCommandsInternal::duplicateAsset, &ContentBrowserCommandsInternal::hasFileTarget, NoScene, nullptr );
    SW_EDITOR_COMMAND( AssetDelete, "asset.delete", "Delete...", "Deletes this asset after asking for confirmation",
                       EditorCommandInfo( "Asset", SW_EDITOR_ICON_NAME( "Trash" ) ).inContextMenu( EditorCommandTargetType::Asset, 920 ).inScope( EditorKeyScope::panel( editorpanel::kContentBrowser ) ).withKey( Key::Delete ),
                       &ContentBrowserCommandsInternal::deleteAsset, &ContentBrowserCommandsInternal::hasFileTarget, NoScene, nullptr );
} // namespace sw::editor
