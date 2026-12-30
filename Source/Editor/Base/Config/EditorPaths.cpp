#include "pch.h"

#include "Editor/Base/Config/EditorPaths.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/DevToolsVariables.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/System/Config/GameConfig.h"

#include "sw/config/ConfigConstants.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 실행 뿌리 아래 에디터 상태 폴더 이름입니다(`<실행 뿌리>/editor`). */
        constexpr string_view kRunStateFolder = "editor";

        /**
         * @brief 상태 폴더 @p folder 를 만들고 돌려줍니다. 경로를 묻는 함수라 폴더를 못 만들어도 경로는 돌려준다 — 이유는 ensure 가 남기고, 이 폴더에 쓰는 쪽이 쓰기 실패로 다시 알린다.
         * @details 자동화 실행(`-unattended` · `-scenario` — `CommandLine::isAutomatedRun`)은 실행 뿌리 아래 `editor` 를 쓴다. 시나리오가 닫은 패널 · 바꾼 설정이
         *          사용자의 State/Editor 에 남아 다음 실행(사람 · 다른 시나리오)이 그 상태로 시작했다. 실행 뿌리(`ProcessRoots::_run`)가 실행마다 새 폴더라 비우지 않고,
         *          동시에 도는 App 끼리 겹치지 않는다. 리로드 · 백엔드 교체로 다시 선 인스턴스는 같은 폴더를 이어 쓴다(자동 저장 세션 폴더 · 레이아웃).
         */
        AbsolutePath getOrCreateStateFolder( AbsolutePath folder )
        {
            (void)FileUtil::ensureFolderExists( folder );
            return folder;
        }
    } // namespace

    DiskPath EditorPaths::findContentFolder( string_view folderID )
    {
        const optional<DiskPath> folder = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( folderID );
        return folder.has_value() && FileUtil::isFolder( *folder ) ? *folder : DiskPath{};
    }

    optional<AbsolutePath> EditorPaths::findContentRootOf( const AbsolutePath& diskPath )
    {
        const AbsolutePath& scratchFolder = AssetPaths::getScratchFolderPath();
        if ( diskPath.empty() )
            return nullopt;
        if ( scratchFolder.empty() == false && PathUtil::isPathUnderRoot( scratchFolder.str(), diskPath.str(), RootInclusion::ExcludeRoot ) )
            return scratchFolder.getParent();
        for ( AbsolutePath folder = diskPath.getParent(); folder.empty() == false; )
        {
            if ( PathUtil::isSameDiskPath( PathUtil::getFileNamePart( folder.str() ), constant::path::kContentFolder ) )
                return folder;
            AbsolutePath parent = folder.getParent();
            if ( parent.str().size() >= folder.str().size() )
                break;
            folder = std::move( parent );
        }
        return nullopt;
    }

    string EditorPaths::getSceneDialogFolderPath()
    {
        return findContentFolder( PathUtil::joinPath( editor::EditorSubsystem::getSubsystem<const GameConfig>()._packRoot.get(), constant::path::kMapsFolder ) ).str();
    }

    vector<string> EditorPaths::collectGamePackRoots()
    {
        const DataPath& gamePackRoot = editor::EditorSubsystem::getSubsystem<const GameConfig>()._packRoot;
        if ( gamePackRoot.isSet() == false )
            return {};
        const expected<shared_ptr<const ContentPackList>> packs = ContentPackList::loadCached( gamePackRoot.get() );
        if ( packs.has_value() == false )
        {
            SW_LOG_ERROR_ID( "EditorPaths.PackListUnreadable", "The packs of game '%#' could not be listed - %#", gamePackRoot.c_str(), packs.error() );
            return {};
        }
        vector<string> listPackRoot;
        for ( const ContentPackList::Entry& pack : ( *packs )->getPacks() )
        {
            listPackRoot.push_back( pack._packRoot );
        }
        return listPackRoot;
    }

    vector<DiskPath> EditorPaths::collectGamePackFolders( string_view folder )
    {
        vector<DiskPath> listFolder;
        for ( const string& packRoot : collectGamePackRoots() )
        {
            DiskPath found = findContentFolder( PathUtil::joinPath( packRoot, folder ) );
            if ( found.empty() == false )
                listFolder.push_back( std::move( found ) );
        }
        return listFolder;
    }

    AbsolutePath EditorPaths::getEditorStateFolder()
    {
        // 자동화 실행은 빈 폴더를 쓴다 — 사용자의 레이아웃 · 테마 · 최근 씬과 무관하게 시작하고, 사용자 상태에 쓰지 않는다.
        // `gv_editorStateDir` 는 디스크 경로 변수라 값을 받을 때 이미 절대로 풀었다(R5) — 여기서 다시 풀지 않는다.
        const AbsolutePath variableDir = gv_editorStateDir.getPath();
        if ( variableDir.empty() == false )
            return getOrCreateStateFolder( variableDir );
        const ProcessRoots& roots = ProcessRoots::get();
        return getOrCreateStateFolder( editor::EditorSubsystem::getSubsystem<CommandLine>().isAutomatedRun() ? roots._run.join( kRunStateFolder )
                                                                                                             : roots._state.join( config::kDirEditorState ) );
    }

    AbsolutePath EditorPaths::resolveEditorStateFile( const utf8* pFileName )
    {
        // 이름이 없으면 빈 경로다(그 경로의 I/O 는 없는 파일처럼 실패한다).
        if ( StringUtil::isNullOrEmpty( pFileName ) )
            return {};
        return getEditorStateFolder().join( pFileName );
    }

    const AssetPaths& EditorPaths::getAssetPaths()
    {
        return editor::EditorSubsystem::getSubsystem<AssetPaths>();
    }

    optional<DiskPath> EditorPaths::resolveReadPath( string_view pathOrAssetID )
    {
        if ( AbsolutePath::isStrictAbsolute( pathOrAssetID ) )
            return FileUtil::toDiskPath( pathOrAssetID );
        return getAssetPaths().findLooseFile( pathOrAssetID );
    }

    optional<DiskPath> EditorPaths::resolveWritePath( string_view pathOrAssetID )
    {
        if ( AbsolutePath::isStrictAbsolute( pathOrAssetID ) )
            return FileUtil::toDiskPath( pathOrAssetID );
        return getAssetPaths().toDiskPath( pathOrAssetID );
    }
} // namespace sw::editor
