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
        struct ContentBrowserBreadcrumbInternal
        {
            /** @brief 즐겨찾기 그룹 조각의 이름입니다(누를 수 없다). */
            static constexpr const utf8* kFavoritesLabel = "Favorites";

            /** @brief 끝 슬래시를 뗀 경로입니다. */
            static AbsolutePath makeFolderPath( const AbsolutePath& path ) { return path.empty() ? AbsolutePath{} : path.join( {} ); }
        };
    } // namespace

    void ContentBrowserBreadcrumb::makeFavoriteTrail( string_view label, const AbsolutePath& absolutePath, vector<ContentBrowserBreadcrumb>& outListBreadcrumb )
    {
        outListBreadcrumb.clear();
        outListBreadcrumb.push_back( ContentBrowserBreadcrumb{ string{ ContentBrowserBreadcrumbInternal::kFavoritesLabel }, AbsolutePath{} } );
        outListBreadcrumb.push_back( ContentBrowserBreadcrumb{ string{ label }, ContentBrowserBreadcrumbInternal::makeFolderPath( absolutePath ) } );
    }

    void ContentBrowserBreadcrumb::makeFolderTrail( string_view rootLabel, const AbsolutePath& rootAbs, const AbsolutePath& folderAbs, vector<ContentBrowserBreadcrumb>& outListBreadcrumb )
    {
        outListBreadcrumb.clear();
        const AbsolutePath root       = ContentBrowserBreadcrumbInternal::makeFolderPath( rootAbs );
        const AbsolutePath folder     = ContentBrowserBreadcrumbInternal::makeFolderPath( folderAbs );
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
        const AbsolutePath child = ContentBrowserBreadcrumbInternal::makeFolderPath( childAbs );
        inoutListBreadcrumb.push_back( ContentBrowserBreadcrumb{ string{ PathUtil::getFileNamePart( child.str() ) }, child } );
    }

    ContentBrowserFolderCache::ContentBrowserFolderCache( ContentBrowserFolderScanFunction pfnScan )
        : _mapChildFolder{}
        , _pfnScan{ pfnScan }
        , _keyScratch{}
    {
    }

    const vector<AbsolutePath>& ContentBrowserFolderCache::acquireChildFolders( const AbsolutePath& folderAbs )
    {
        PathUtil::normalizePathInto( PathRules::trimTrailingSlashes( folderAbs.str() ), _keyScratch );
        const auto it = _mapChildFolder.find( _keyScratch );
        if ( it != _mapChildFolder.end() )
            return *it->second;

        unique_ptr<vector<AbsolutePath>> pListChild = make_unique<vector<AbsolutePath>>();
        if ( _pfnScan != nullptr )
            _pfnScan( folderAbs, *pListChild );
        VectorUtil::sort( *pListChild );
        const vector<AbsolutePath>& listChild = *pListChild;
        _mapChildFolder.emplace( _keyScratch, std::move( pListChild ) );
        return listChild;
    }

    ContentBrowserHistory::ContentBrowserHistory()
        : _listEntry{}
        , _currentIndex{ constant::invalid_index::kInt32 }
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
        ContentBrowserHistoryEntry newEntry;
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

    const ContentBrowserHistoryEntry* ContentBrowserHistory::stepBack()
    {
        if ( canNavigateBack() == false )
            return nullptr;
        --_currentIndex;
        return &_listEntry[static_cast<size_t>( _currentIndex )];
    }

    const ContentBrowserHistoryEntry* ContentBrowserHistory::stepForward()
    {
        if ( canNavigateForward() == false )
            return nullptr;
        ++_currentIndex;
        return &_listEntry[static_cast<size_t>( _currentIndex )];
    }
} // namespace sw::editor
