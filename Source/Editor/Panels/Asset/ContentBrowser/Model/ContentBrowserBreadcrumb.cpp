#include "pch.h"

#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserBreadcrumb.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringUtil.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 즐겨찾기 그룹 조각의 이름입니다(누를 수 없다). */
        constexpr const utf8* kFavoritesLabel = "Favorites";

        /** @brief 끝 슬래시를 뗀 경로입니다. */
        AbsolutePath makeBreadcrumbFolderPath( const AbsolutePath& path )
        {
            return path.empty() ? AbsolutePath{} : path.join( {} );
        }
    } // namespace

    void ContentBrowserBreadcrumb::makeFavoriteTrail( string_view label, const AbsolutePath& absolutePath, vector<ContentBrowserBreadcrumb>& outListBreadcrumb )
    {
        outListBreadcrumb.clear();
        outListBreadcrumb.push_back( ContentBrowserBreadcrumb{ string{ kFavoritesLabel }, AbsolutePath{} } );
        outListBreadcrumb.push_back( ContentBrowserBreadcrumb{ string{ label }, makeBreadcrumbFolderPath( absolutePath ) } );
    }

    void ContentBrowserBreadcrumb::makeFolderTrail( string_view rootLabel, const AbsolutePath& rootAbs, const AbsolutePath& folderAbs, vector<ContentBrowserBreadcrumb>& outListBreadcrumb )
    {
        outListBreadcrumb.clear();
        const AbsolutePath root       = makeBreadcrumbFolderPath( rootAbs );
        const AbsolutePath folder     = makeBreadcrumbFolderPath( folderAbs );
        const bool         bUnderRoot = root.empty() == false && PathUtil::isPathUnderRoot( root.str(), folder.str(), RootInclusion::IncludeRoot );
        if ( bUnderRoot == false )
        {
            outListBreadcrumb.push_back( ContentBrowserBreadcrumb{ string{ PathUtil::getFileNamePart( folder.str() ) }, folder } );
            return;
        }

        outListBreadcrumb.push_back( ContentBrowserBreadcrumb{ string{ rootLabel }, root } );
        // 루트 뒤의 폴더마다 한 조각 — 조각의 경로는 원래 경로의 그 위치까지다(대소문자 · 구분자 그대로).
        const string_view folderView{ folder.str() };
        const size_t      rootSize = root.str().size();
        if ( folderView.size() <= rootSize + 1 )
            return;
        for ( const string_view segment : StringUtil::split( folderView.substr( rootSize + 1 ), "/", StringUtil::kSplitDropEmpty ) )
        {
            const size_t segmentEnd = static_cast<size_t>( segment.data() - folderView.data() ) + segment.size();
            outListBreadcrumb.push_back( ContentBrowserBreadcrumb{ string{ segment }, root.join( folderView.substr( rootSize, segmentEnd - rootSize ) ) } );
        }
    }

    void ContentBrowserBreadcrumb::appendChildBreadcrumb( const AbsolutePath& childAbs, vector<ContentBrowserBreadcrumb>& inoutListBreadcrumb )
    {
        const AbsolutePath child = makeBreadcrumbFolderPath( childAbs );
        inoutListBreadcrumb.push_back( ContentBrowserBreadcrumb{ string{ PathUtil::getFileNamePart( child.str() ) }, child } );
    }

    optional<vector<ContentBrowserFolderScan>> ContentBrowserFolderScanInput::scan( const ContentBrowserFolderScanInput& input, const StopToken& stopToken )
    {
        vector<ContentBrowserFolderScan> listScan;
        listScan.reserve( input._listFolder.size() );
        for ( const AbsolutePath& folderAbs : input._listFolder )
        {
            if ( stopToken.isStopRequested() )
                return nullopt;
            ContentBrowserFolderScan scanned{ folderAbs, {} };
            if ( input._pfnScan != nullptr )
                input._pfnScan( folderAbs, scanned._listChild );
            VectorUtil::sort( scanned._listChild );
            listScan.push_back( std::move( scanned ) );
        }
        return listScan;
    }

    ContentBrowserFolderCache::ContentBrowserFolderCache( ContentBrowserFolderScanFunction pfnScan )
        : _mapFolder{}
        , _listRequest{}
        , _scanJob{}
        , _pfnScan{ pfnScan }
        , _keyScratch{}
        , _bScanning{ SW_FALSE }
    {
    }

    ContentBrowserFolder& ContentBrowserFolderCache::requestFolder( const AbsolutePath& folderAbs )
    {
        makeKey( folderAbs );
        auto it = _mapFolder.find( _keyScratch );
        if ( it == _mapFolder.end() )
            it = _mapFolder.emplace( _keyScratch, make_unique<ContentBrowserFolder>() ).first;
        ContentBrowserFolder& folder = *it->second;
        if ( folder._bCurrent == false && folder._bScanWaiting == false )
        {
            folder._bScanWaiting = true;
            _listRequest.push_back( folderAbs );
        }
        return folder;
    }

    uint32 ContentBrowserFolderCache::startScans()
    {
        if ( _bScanning == SW_TRUE || _listRequest.empty() )
            return 0;
        const uint32                  folderCount = static_cast<uint32>( _listRequest.size() );
        ContentBrowserFolderScanInput input{ std::move( _listRequest ), _pfnScan };
        _listRequest.clear();
        _bScanning = SW_TRUE;
        _scanJob.start<&ContentBrowserFolderScanInput::scan>( "ContentBrowserFolderTree", std::move( input ) );
        return folderCount;
    }

    void ContentBrowserFolderCache::applyScans()
    {
        vector<ContentBrowserFolderScan> listScan;
        if ( _scanJob.take( listScan ) != AsyncLoadState::Ready )
            return;
        _bScanning = SW_FALSE;
        for ( ContentBrowserFolderScan& scanned : listScan )
        {
            makeKey( scanned._folderAbs );
            const auto it = _mapFolder.find( _keyScratch );
            if ( it == _mapFolder.end() )
                continue;
            ContentBrowserFolder& folder = *it->second;
            folder._listChild            = std::move( scanned._listChild );
            folder._bCurrent             = true;
            folder._bScanWaiting         = false;
        }
    }

    void ContentBrowserFolderCache::invalidate()
    {
        discardScans(); // 변경 전에 낸 읽기는 옛 목록일 수 있다
        for ( auto& [key, pFolder] : _mapFolder )
        {
            pFolder->_bCurrent     = false;
            pFolder->_bScanWaiting = false;
        }
    }

    void ContentBrowserFolderCache::clear()
    {
        discardScans();
        _mapFolder.clear();
    }

    void ContentBrowserFolderCache::discardScans()
    {
        _scanJob.discard();
        _listRequest.clear();
        _bScanning = SW_FALSE;
    }

    void ContentBrowserFolderCache::makeKey( const AbsolutePath& folderAbs )
    {
        PathUtil::normalizePathInto( PathRules::trimTrailingSlashes( folderAbs.str() ), _keyScratch );
    }

    ContentBrowserHistory::ContentBrowserHistory()
        : _listEntry{}
        , _currentIndex{ constant::InvalidIndex::kInt32 }
    {
    }

    void ContentBrowserHistory::record( const AbsolutePath& folderAbs, const vector<ContentBrowserBreadcrumb>& listBreadcrumb )
    {
        const bool bSameAsCurrent = VectorUtil::isValidIndex( _listEntry, _currentIndex ) &&
                                    _listEntry[static_cast<size_t>( _currentIndex )]._folderPathAbs.isSamePath( folderAbs );
        if ( bSameAsCurrent )
            return;

        if ( canNavigateForward() )
            _listEntry.erase( _listEntry.begin() + ( _currentIndex + 1 ), _listEntry.end() );
        Entry newEntry;
        newEntry._folderPathAbs  = folderAbs;
        newEntry._listBreadcrumb = listBreadcrumb;
        _listEntry.push_back( std::move( newEntry ) );

        if ( _listEntry.size() > kMaxEntryCount )
        {
            const size_t dropCount = _listEntry.size() - kMaxEntryCount;
            _listEntry.erase( _listEntry.begin(), _listEntry.begin() + static_cast<std::ptrdiff_t>( dropCount ) );
        }
        _currentIndex = static_cast<int32>( _listEntry.size() ) - 1;
    }

    const ContentBrowserHistory::Entry* ContentBrowserHistory::stepBack()
    {
        if ( canNavigateBack() == false )
            return nullptr;
        --_currentIndex;
        return &_listEntry[static_cast<size_t>( _currentIndex )];
    }

    const ContentBrowserHistory::Entry* ContentBrowserHistory::stepForward()
    {
        if ( canNavigateForward() == false )
            return nullptr;
        ++_currentIndex;
        return &_listEntry[static_cast<size_t>( _currentIndex )];
    }
} // namespace sw::editor
