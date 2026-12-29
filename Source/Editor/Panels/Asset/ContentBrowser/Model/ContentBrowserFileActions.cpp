#include "pch.h"

#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserFileActions.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/EditorAssetIndex.h"
#include "Editor/Base/Commands/Asset/EditorAssetFileCommands.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 이름 바꾸기의 대상 경로를 만듭니다. @p newName 에 확장자가 없으면 원래 확장자를 붙입니다.
         * @return 이름이 비었거나 대상이 원래 경로와 같으면 false 입니다.
         */
        bool tryMakeRenameDestination( const AbsolutePath& sourceAbs, string_view newName, AbsolutePath& outDestinationAbs )
        {
            if ( newName.empty() )
                return false;
            string stem;
            string suffix;
            EditorAssetFileCommands::splitAssetName( PathUtil::getFileNamePart( sourceAbs.str() ), stem, suffix );
            // 확장자는 그대로 둔다. 확장자까지 입력했으면 그것을 쓴다.
            string fileName = PathUtil::normalizePath( newName ).str();
            if ( suffix.empty() == false && StringUtil::endsWith( fileName, suffix ) == false )
                fileName += suffix;
            outDestinationAbs = sourceAbs.getParent().join( fileName );
            return outDestinationAbs.isSamePath( sourceAbs ) == false;
        }
    } // namespace

    ContentBrowserMoveQueue::ContentBrowserMoveQueue()
        : _listMove{}
    {
    }

    void ContentBrowserMoveQueue::addRename( string_view newName )
    {
        discardRename();
        Move move;
        move._bRename = true;
        move._newName = string( newName );
        _listMove.push_back( std::move( move ) );
    }

    void ContentBrowserMoveQueue::addMove( const AbsolutePath& sourceAbs, const AbsolutePath& folderAbs )
    {
        for ( Move& move : _listMove )
        {
            if ( move._bRename == false && move._sourceAbs.isSamePath( sourceAbs ) )
            {
                move._folderAbs = folderAbs;
                return;
            }
        }
        Move move;
        move._sourceAbs = sourceAbs;
        move._folderAbs = folderAbs;
        _listMove.push_back( std::move( move ) );
    }

    void ContentBrowserMoveQueue::discardRename()
    {
        VectorUtil::removeIf( _listMove, []( const Move& move )
        { return move._bRename; } );
    }

    bool ContentBrowserMoveQueue::takeNext( Move& outMove )
    {
        if ( _listMove.empty() )
            return false;
        outMove = std::move( _listMove.front() );
        VectorUtil::removeAt( _listMove, 0 );
        return true;
    }

    ContentBrowserFileActions::ContentBrowserFileActions()
        : _renamingAbs{}
        , _pendingDeleteAbs{}
    {
    }

    expected<vector<EditorAssetMove>> ContentBrowserFileActions::collectMovesToFolder( const AbsolutePath& sourceAbs, const AbsolutePath& folderAbs )
    {
        // 인자 차례가 맞다 — `folderAbs` 는 옮겨 갈 부모 폴더다. 검사기는 그 이름이 첫 인자 `sourceFolderAbs` 와 닮았다고 짚는다.
        if ( FileUtil::isFolder( sourceAbs ) )
            return EditorAssetFileCommands::collectFolderMoves( sourceAbs, folderAbs );
        const AbsolutePath destinationAbs = folderAbs.join( PathUtil::getFileNamePart( sourceAbs.str() ) );
        if ( destinationAbs.isSamePath( sourceAbs ) )
            return unexpected( Error{ Error::Type::InvalidArgument, "it is already in that folder", PathUtil::getFileNamePart( sourceAbs.str() ) } );
        return vector<EditorAssetMove>{
            EditorAssetMove{ sourceAbs, destinationAbs }
        };
    }

    bool ContentBrowserFileActions::planMoveToFolder( const AbsolutePath& sourceAbs, const AbsolutePath& folderAbs, const EditorAssetIndex& index, EditorAssetMovePlan& outPlan )
    {
        const expected<vector<EditorAssetMove>> listMove = collectMovesToFolder( sourceAbs, folderAbs );
        if ( listMove.has_value() == false )
        {
            outPlan          = EditorAssetMovePlan{};
            outPlan._failure = StringUtil::toString( listMove.error() );
            return false;
        }
        return EditorAssetFileCommands::planAssetMoves( *listMove, index, outPlan );
    }

    bool ContentBrowserFileActions::moveAssetToFolder( const AbsolutePath& sourceAbs, const AbsolutePath& folderAbs, EditorAssetIndex& inoutIndex, AbsolutePath& outDestinationAbs )
    {
        const expected<vector<EditorAssetMove>> collected = collectMovesToFolder( sourceAbs, folderAbs );
        if ( collected.has_value() == false )
        {
            SW_LOG_WARNING_ID( "ContentBrowserFileActions.NothingMoved", "Nothing was moved - %#", collected.error() );
            return false;
        }
        const vector<EditorAssetMove>& listMove = *collected;
        const bool                     bFolder  = FileUtil::isFolder( sourceAbs );
        EditorAssetMovePlan            plan;
        if ( EditorAssetFileCommands::applyAssetMoves( listMove, inoutIndex, plan ) == false )
            return false; // 이유와 되돌림은 applyAssetMoves 가 알렸다
        outDestinationAbs = bFolder ? folderAbs.join( PathUtil::getFileNamePart( sourceAbs.str() ) ) : listMove.front()._destinationAbs;
        if ( bFolder )
        {
            // 파일은 모두 옮겼다 — 빈 폴더 나무만 남았을 때만 지운다(`removeFolder` 는 재귀라, 그 사이 누가 넣은 파일이 있으면 지우지 않고 둔다)
            vector<AbsolutePath> listLeftFile;
            const bool           bListed  = FileUtil::collectFiles( sourceAbs, "", listLeftFile, ScanDepth::Recursive );
            const bool           bRemoved = bListed && listLeftFile.empty() && FileUtil::removeFolder( sourceAbs ).has_value();
            if ( bRemoved == false )
            {
                SW_LOG_WARNING_ID( "ContentBrowserFileActions.SourceFolderKept", "Moved every file of '%#' but kept the folder (not empty or could not be removed)",
                                   PathUtil::getFileNamePart( sourceAbs.str() ) );
            }
        }
        return true;
    }

    bool ContentBrowserFileActions::beginRename( const AbsolutePath& absolutePath, string& outStem )
    {
        if ( absolutePath.empty() || FileUtil::isFolder( absolutePath ) )
            return false;
        string suffix;
        EditorAssetFileCommands::splitAssetName( PathUtil::getFileNamePart( absolutePath.str() ), outStem, suffix );
        _renamingAbs = absolutePath;
        return true;
    }

    bool ContentBrowserFileActions::commitRename( string_view newName, EditorAssetIndex& inoutIndex, AbsolutePath& outDestinationAbs )
    {
        const AbsolutePath renamingAbs = _renamingAbs;
        _renamingAbs                   = {};
        if ( renamingAbs.empty() )
            return false;
        AbsolutePath destinationAbs;
        if ( tryMakeRenameDestination( renamingAbs, newName, destinationAbs ) == false )
            return false;
        uint32 fixedFileCount{ 0 };
        if ( EditorAssetFileCommands::moveAsset( renamingAbs, destinationAbs, inoutIndex, fixedFileCount ) == false )
            return false;
        outDestinationAbs = std::move( destinationAbs );
        return true;
    }

    bool ContentBrowserFileActions::confirmDelete()
    {
        if ( _pendingDeleteAbs.empty() )
            return false;
        const bool bDeleted = EditorAssetFileCommands::deleteAsset( _pendingDeleteAbs, AssetDeleteMode::RecycleBin );
        _pendingDeleteAbs   = {};
        return bDeleted;
    }
} // namespace sw::editor
