#include "pch.h"

#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Dev/Tools/Asset/AssetImportRules.h"

#include "Editor/Base/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Base/Commands/Asset/EditorAssetFileCommands.h"
#include "Editor/Base/Commands/Asset/EditorAssetSubsystem.h"
#include "Editor/Base/Commands/Asset/EditorFolderListing.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/SourceControl/EditorSourceControlSubsystem.h"
#include "Editor/Base/Workspace/Asset/EditorAssetPathSubsystem.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Asset/IEditorAssetTypeActions.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Base/Workspace/Layout/EditorPanelID.h"
#include "Editor/Base/Workspace/Layout/EditorPanelRequestSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorDragPayload.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSyncSubsystem.h"
#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserFavorite.h"
#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserFileDropRules.h"
#include "Editor/Shell/Backend/Model/FileDialog.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/System/Config/GameConfig.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    void ContentBrowserRequestSubsystem::resetToFreshEditor()
    {
        _listRequest.clear();
        _selection = PublishedSelection{};
    }

    void ContentBrowserViewModel::postRequest( ContentBrowserRequestType type, const AbsolutePath& absolutePath )
    {
        editor::EditorSubsystem::getSubsystem<ContentBrowserRequestSubsystem>().getRequests().push_back( ContentBrowserRequest{ type, absolutePath } );
        EditorPanelRequestSubsystem* const pPanelRequest = editor::EditorSubsystem::findSubsystem<EditorPanelRequestSubsystem>();
        if ( pPanelRequest != nullptr )
            pPanelRequest->requestOpenPanelByID( editorpanel::kContentBrowser.getView() );
    }

    AbsolutePath ContentBrowserViewModel::findPublishedSelection()
    {
        return editor::EditorSubsystem::getSubsystem<ContentBrowserRequestSubsystem>().getSelection()._assetAbs;
    }

    bool ContentBrowserViewModel::isPublishedSelectionFile()
    {
        return editor::EditorSubsystem::getSubsystem<ContentBrowserRequestSubsystem>().getSelection()._bFile;
    }

    bool ContentBrowserViewModel::takeViewRequest( ContentBrowserRequest& outRequest )
    {
        vector<ContentBrowserRequest>& listRequest = editor::EditorSubsystem::getSubsystem<ContentBrowserRequestSubsystem>().getRequests();
        while ( listRequest.empty() == false )
        {
            ContentBrowserRequest request = std::move( listRequest.front() );
            listRequest.erase( listRequest.begin() );
            switch ( request._type )
            {
                case ContentBrowserRequestType::Reveal:
                {
                    // 폴더 목록은 다음 프레임에 온다. 목록에서 찾아 고르지 않고 경로로 고른다(`revealAsset`). 그 사이 파일이 지워졌으면 보일 것이 없다
                    (void)revealAsset( editor::EditorSubsystem::getSubsystem<AssetPaths>().toAssetID( request._absolutePath ) );
                    break;
                }
                case ContentBrowserRequestType::OpenFolder:
                {
                    openFolder( request._absolutePath );
                    break;
                }
                case ContentBrowserRequestType::Duplicate:
                {
                    (void)duplicateAsset( request._absolutePath ); // 실패는 copyFile 이 알린다
                    break;
                }
                default: // 나머지는 창이 다룬다(이름 칸 · 확인 창 · 참조 창)
                {
                    outRequest = std::move( request );
                    return true;
                }
            }
        }
        return false;
    }

    ContentBrowserViewModel::TypeFilter::TypeFilter()
        : _listFilter{}
        , _generation{ 0 }
        , _selectedType{}
        , _bSelectedOther{ SW_FALSE }
        , _bBuilt{ SW_FALSE }
        , _selectedIndex{}
        , _revision{ 1 }
    {
        _selectedIndex.select( 0 ); // 목록이 오기 전에도 All 이다
    }

    void ContentBrowserViewModel::TypeFilter::sync()
    {
        const uint32 generation = EditorAssetTypeRegistry::getGeneration();
        if ( _bBuilt && generation == _generation )
            return;
        _bBuilt     = SW_TRUE;
        _generation = generation;
        ++_revision;
        EditorAssetTypeRegistry::collectBrowserFilters( _listFilter );

        // 고른 필터를 종류로 다시 찾는다. 없으면 All(0) 이다.
        _selectedIndex.select( 0 );
        for ( uint32 index = 0; index < static_cast<uint32>( _listFilter.size() ); ++index )
        {
            const EditorAssetBrowserFilter& filter = _listFilter[index];
            if ( filter._bOther == _bSelectedOther && filter._type == _selectedType )
            {
                _selectedIndex.select( static_cast<int32>( index ) );
                return;
            }
        }
        _selectedType   = EditorAssetType{};
        _bSelectedOther = SW_FALSE;
    }

    const utf8* ContentBrowserViewModel::TypeFilter::getSelectedLabel() const
    {
        return _selectedIndex.isActiveInRange( _listFilter.size() ) ? _listFilter[static_cast<size_t>( _selectedIndex.get() )]._pLabel : "All";
    }

    void ContentBrowserViewModel::TypeFilter::select( uint32 index )
    {
        if ( index >= _listFilter.size() )
            return;
        ++_revision;
        _selectedIndex.select( static_cast<int32>( index ) );
        _selectedType   = _listFilter[index]._type;
        _bSelectedOther = _listFilter[index]._bOther;
    }

    void ContentBrowserViewModel::TypeFilter::selectByLabel( string_view label )
    {
        for ( uint32 index = 0; index < static_cast<uint32>( _listFilter.size() ); ++index )
        {
            if ( label.empty() || label == _listFilter[index]._pLabel )
            {
                select( index ); // All 이 맨 앞이다
                return;
            }
        }
    }

    bool ContentBrowserViewModel::TypeFilter::matches( string_view path ) const
    {
        if ( _bSelectedOther )
            return EditorAssetTypeRegistry::matchesOther( path );
        if ( _selectedType.isUnknown() )
            return true;
        return EditorAssetTypeRegistry::matches( _selectedType, path );
    }

    ContentBrowserViewModel::CollectionBrowser::CollectionBrowser()
        : _store{}
        , _nameInput{}
        , _activeName{}
        , _bActiveShared{ SW_FALSE }
        , _bLoaded{ SW_FALSE }
    {
    }

    void ContentBrowserViewModel::CollectionBrowser::load()
    {
        if ( _bLoaded == SW_TRUE )
            return;
        _store.loadFiles( ContentBrowserCollectionStore::getLocalFilePath(), ContentBrowserCollectionStore::getSharedFilePath() );
        _bLoaded = SW_TRUE;
    }

    const ContentBrowserCollection* ContentBrowserViewModel::CollectionBrowser::findActive() const
    {
        return _activeName.empty() ? nullptr : _store.findCollection( _activeName, _bActiveShared == SW_TRUE );
    }

    bool ContentBrowserViewModel::CollectionBrowser::isActive( const ContentBrowserCollection& collection ) const
    {
        return collection.getName() == _activeName && collection.isShared() == ( _bActiveShared == SW_TRUE );
    }

    void ContentBrowserViewModel::CollectionBrowser::open( const ContentBrowserCollection& collection )
    {
        _activeName    = collection.getName();
        _bActiveShared = collection.isShared() ? SW_TRUE : SW_FALSE;
    }

    void ContentBrowserViewModel::CollectionBrowser::close()
    {
        _activeName.clear();
    }

    void ContentBrowserViewModel::CollectionBrowser::addAsset( string_view name, bool bShared, string_view assetID )
    {
        if ( _store.addToCollection( name, bShared, assetID ) )
            saveFile( bShared );
    }

    void ContentBrowserViewModel::CollectionBrowser::removeAssetFromActive( string_view assetID )
    {
        const bool bShared = _bActiveShared == SW_TRUE;
        if ( _store.removeFromCollection( _activeName, bShared, assetID ) )
            saveFile( bShared );
    }

    void ContentBrowserViewModel::CollectionBrowser::removeActive()
    {
        const bool bShared = _bActiveShared == SW_TRUE;
        if ( _store.removeCollection( _activeName, bShared ) )
            saveFile( bShared );
        close();
    }

    void ContentBrowserViewModel::CollectionBrowser::saveSearch( string_view typeFilterLabel, string_view searchText )
    {
        if ( _store.saveSearch( ContentBrowserCollectionStore::SavedSearch{ _nameInput._name, string{ typeFilterLabel }, string{ searchText }, _nameInput._bShared } ) )
            saveFile( _nameInput._bShared );
    }

    void ContentBrowserViewModel::CollectionBrowser::createCollection( string_view firstAssetID )
    {
        if ( _store.createCollection( _nameInput._name, _nameInput._bShared ) == false )
            return;
        if ( firstAssetID.empty() == false )
            (void)_store.addToCollection( _nameInput._name, _nameInput._bShared, firstAssetID ); // 방금 만든 빈 컬렉션이라 겹치지 않는다
        saveFile( _nameInput._bShared );
    }

    void ContentBrowserViewModel::CollectionBrowser::saveFile( bool bShared )
    {
        (void)_store.saveFile( bShared ? ContentBrowserCollectionStore::getSharedFilePath() : ContentBrowserCollectionStore::getLocalFilePath(), bShared ); // 실패는 saveFile 이 알린다
    }

    ContentBrowserViewModel::PreviewPathCache::PreviewPathCache()
        : _mapPath{}
        , _sourceRevision{ 0 }
        , _registryGeneration{ 0 }
    {
    }

    const string& ContentBrowserViewModel::PreviewPathCache::getOrCreate( const IEditorAssetTypeActions& actions, const string& assetID, uint64 sourceRevision )
    {
        const uint32 registryGeneration = EditorAssetTypeRegistry::getGeneration();
        const bool   bStale             = registryGeneration != _registryGeneration || sourceRevision != _sourceRevision;
        if ( bStale || _mapPath.size() > kMaxCount )
        {
            // 종류가 바뀌면 같은 경로의 미리보기도 바뀐다. 색인이 `Content/` 변경을 따라오면 색인에서 고른 그림(머티리얼의 알베도)도 다시 고른다.
            // 폴더를 오래 돌아다닌 뒤의 부풀음도 같은 길로 비운다.
            _mapPath.clear();
            _registryGeneration = registryGeneration;
            _sourceRevision     = sourceRevision;
        }
        const auto found = _mapPath.find( assetID );
        if ( found != _mapPath.end() )
            return found->second;
        return _mapPath.emplace( assetID, actions.findImagePreviewPath( assetID, getReferenceIndex() ) ).first->second;
    }

    ContentBrowserViewModel::ImportQueue::ImportQueue()
        : _pendingPath{}
    {
    }

    void ContentBrowserViewModel::ImportQueue::openDialog( string_view initialFolderAbs )
    {
        FileDialogParams params{};
        params._type                = FileDialogParams::Type::Open;
        params._title               = "Import to Content Browser";
        params._description         = "Assets";
        params._bEnableMultiselect  = true;
        params._initialFolder       = string{ initialFolderAbs };
        params._listFilterExtension = {};
        EditorAssetTypeRegistry::appendImportExtensions( params._listFilterExtension );

        FileDialog::open( params, SW_DELEGATE_METHOD( FileDialogDelegate, &ImportQueue::onDialogResult, this ) );
    }

    void ContentBrowserViewModel::ImportQueue::onDialogResult( const vector<string>& listPath )
    {
        _pendingPath.pushRange( listPath );
    }

    bool ContentBrowserViewModel::ImportQueue::takePending( vector<string>& outListPath )
    {
        outListPath.clear();
        return _pendingPath.takeAll( outListPath );
    }

    namespace
    {
        struct ContentBrowserViewModelInternal
        {
            /** @brief 에디터가 본 `Content/` 변경 번호입니다. 창은 에디터 범위가 있어야 도므로 컨텍스트와 핫 리로드는 필수입니다. */
            [[nodiscard]] static AssetHotReloadSubsystem& getHotReload() { return editor::EditorSubsystem::getSubsystem<AssetHotReloadSubsystem>(); }
            [[nodiscard]] static uint64                   getContentChangeSerial() { return getHotReload().getContentChangeSerial(); }
        };
    } // namespace

    ContentBrowserViewModel::ContentBrowserViewModel() noexcept
        : _listRoot{}
        , _listEntry{}
        , _selectedFolderAbs{}
        , _listBreadcrumb{}
        , _selectedAssetAbs{}
        , _importFolderAbs{}
        , _history{}
        , _fileActions{}
        , _pendingMoves{}
        , _moveRequest{}
        , _referenceSearch{}
        , _importQueue{}
        , _typeFilter{}
        , _folderJob{}
        , _folderCache{ &EditorFolderListing::collectChildFolders }
        , _seenContentChangeSerial{ 0 }
        , _visibleInputRevision{ 1 }
        , _previewSourceRevision{ 0 }
        , _previewPathCache{}
        , _collectionBrowser{}
        , _visibleCache{}
        , _listExpandedSourceID{}
        , _listGamePackRoot{}
        , _favorites{}
        , _listFavoriteFolder{}
        , _gameRootCount{ 0 }
        , _bRootsDirty{ SW_TRUE }
        , _bFolderDirty{ SW_TRUE }
        , _bListingRecursive{ SW_FALSE }
    {
    }

    void ContentBrowserViewModel::update( bool bSearchActive )
    {
        // 창 구간(`GT.Editor.panel.content_browser`, 보일 때 1.31 ms)에서 이 구간과 썸네일 두 구간(`GT.Editor.thumbnail.*`)을 뺀 것이 View 의 그리기다 — View 는 구간을 열 수 없다.
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.contentBrowser.update" );
        // 대상 없는 에셋 명령(단축키)이 읽는다 — 명령은 창 인스턴스를 모른다. 파일 여부는 글이 바뀐 때만 디스크에 묻는다(대소문자만 바뀐 이름도 새 값이다).
        ContentBrowserRequestSubsystem::PublishedSelection& published = editor::EditorSubsystem::getSubsystem<ContentBrowserRequestSubsystem>().getSelection();
        if ( published._assetAbs.str() != _selectedAssetAbs.str() )
        {
            published._assetAbs = _selectedAssetAbs;
            published._bFile    = _selectedAssetAbs.empty() == false && FileUtil::isFolder( _selectedAssetAbs ) == false;
        }
        if ( bSearchActive != _bListingRecursive )
        {
            _bListingRecursive = bSearchActive;
            _bFolderDirty      = SW_TRUE;
        }

        // 창을 여는 프레임은 루트만 푼다(매니페스트 · 도메인 폴더 읽기) — 컬렉션 파일 둘은 다음 프레임에 읽어 한 프레임에 몰리지 않게 한다.
        if ( _bRootsDirty )
            refreshRoots();
        else
            _collectionBrowser.load();
        _folderCache.applyScans();
        processPendingImports();
        syncWithContentChanges();
        // 색인이 마지막 변경을 따라온 때에만 번호를 바꾼다 — 그때 창이 색인에서 고른 썸네일 이미지를 다시 고른다(스캔 도중에는 지난 그림을 쓴다).
        if ( isReferenceIndexCurrent() )
            _previewSourceRevision = ContentBrowserViewModelInternal::getContentChangeSerial() + 1;
        applyPendingMove();
        if ( _bFolderDirty )
            refreshCurrentFolder();
        vector<EditorFolderListingEntry> listNewEntry;
        if ( _folderJob.take( listNewEntry ) == AsyncLoadState::Ready )
            applyFolderListing( listNewEntry );
    }

    void ContentBrowserViewModel::refreshAll()
    {
        _folderCache.clear();
        _listEntry.clear();
        ++_visibleInputRevision;
        _selectedAssetAbs = {};
        refreshRoots();
        refreshCurrentFolder();
    }

    void ContentBrowserViewModel::refreshRoots()
    {
        _listRoot.clear();
        _gameRootCount = 0;

        const auto addRoot = [this]( string_view name, const AbsolutePath& path )
        {
            if ( path.empty() || FileUtil::isFolder( path ) == false )
                return false;
            Root root;
            root._displayName  = string{ name };
            root._absolutePath = path;
            _listRoot.push_back( std::move( root ) );
            return true;
        };
        const auto addGameRoot = [this, &addRoot]( string_view name, const AbsolutePath& path )
        {
            if ( addRoot( name, path ) )
                ++_gameRootCount;
        };

        // 게임 루트는 활성 게임이 싣는 팩(게임 팩 + 의존 팩, `ContentPackList`)이다. 공용 팩은 아래에서 늘 보이는 루트라 게임 루트로 세지 않는다.
        // 언리얼도 프로젝트 하나만 열고 켜고 끄는 것은 Show Engine Content · Show Plugin Content 뿐이며(게임 기능 플러그인은 플러그인 콘텐츠 루트로 보인다), 여기서는 engine · common · editor 가 늘 보인다.
        // 활성 팩이 없는 에디터는 콘텐츠 뿌리에 있는 게임 · 개발 도메인을 루트로 둔다.
        const bool bHasActiveGame = editor::EditorSubsystem::getSubsystem<const GameConfig>()._packRoot.get().empty() == false;
        _listGamePackRoot         = EditorPaths::collectGamePackRoots();
        _listFavoriteFolder.clear();
        for ( const ContentBrowserFavorite& favorite : _favorites.load() )
        {
            _listFavoriteFolder.push_back( favorite.findFolder( _listGamePackRoot ) );
        }
        const vector<string> listPackDomain = bHasActiveGame ? _listGamePackRoot : AssetPaths::collectProjectDomains( editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath() );
        for ( const string& packDomain : listPackDomain )
        {
            const string packName = PathUtil::normalizePath( packDomain ).str();
            if ( ContentPackList::isSharedPack( packName ) == false )
                addGameRoot( packName, findAssetFile( packDomain ) );
        }
        (void)addRoot( constant::path::kEnginePack, findAssetFile( constant::path::kEnginePack ) );
        (void)addRoot( constant::path::kCommonPack, findAssetFile( constant::path::kCommonPack ) );
        (void)addRoot( constant::path::kEditorPack, findAssetFile( constant::path::kEditorPack ) );
        // 임포트 원본은 도메인마다 루트 하나다(`raw/engine`). 원본을 고르면 인스펙터가 임포트 설정을 보이며 이 트리에 가져온 파일은 원본이 된다.
        // 산출물은 도메인의 배포 폴더 제 자리에 있고, 원본 폴더 목록에서는 원본 아래 하위 에셋으로도 보인다(`EditorFolderListing::attachImportedOutputs`) —
        // 유니티가 모델 아래에 메시 · 머티리얼을 보이는 것과 같다. 원본 폴더를 받지 않은 도메인은 루트가 없다.
        for ( const string& sourceDomain : AssetPaths::collectContentDomains( editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath(), { ContentRootType::Source } ) )
        {
            (void)addRoot( sourceDomain, findAssetFile( sourceDomain ) );
        }

        // 처음이거나 지금 폴더가 숨긴 게임 팩 안에 있으면 첫 루트로 이동한다. 루트가 아닌 다른 도메인(자동화 사본 `scratch/` - `content.open` 이 연다)은 그대로 둔다 -
        // 예전에는 "어느 루트 아래도 아니면" 이동해, 루트를 다시 만드는 순간(시나리오 단계 초기화 뒤) 연 사본 폴더에서 쫓겨났다.
        const ComparableDiskPath selectedFolder       = PathUtil::makeComparableDiskPath( _selectedFolderAbs.str() );
        const string             gamePacksFolder      = findAssetFile( constant::path::kGamePack ).str();
        const bool               bSelectedIsUnderRoot = ContainerUtil::containsIf( _listRoot, [&]( const Root& root )
        { return selectedFolder.isAtOrUnderComponent( PathUtil::makeComparableDiskPath( root._absolutePath.str() ) ); } );
        const bool               bInHiddenGamePack =
            bSelectedIsUnderRoot == false && gamePacksFolder.empty() == false && selectedFolder.isAtOrUnderComponent( PathUtil::makeComparableDiskPath( gamePacksFolder ) );
        const bool bNeedsRoot = selectedFolder.empty() || bInHiddenGamePack;
        if ( bNeedsRoot && _listRoot.empty() == false )
            openFolder( _listRoot.front()._absolutePath );

        _bRootsDirty = SW_FALSE;
    }

    bool ContentBrowserViewModel::hasRoot( string_view displayName ) const
    {
        return ContainerUtil::containsIf( _listRoot, [&]( const Root& root )
        { return PathUtil::isSameAssetID( root._displayName, displayName ); } );
    }

    void ContentBrowserViewModel::refreshCurrentFolder()
    {
        EditorFolderListingInput input;
        input._folder      = _selectedFolderAbs;
        input._pAssetPaths = &editor::EditorSubsystem::getSubsystem<AssetPaths>(); // 워커는 서비스를 찾지 않는다 — 여기서 넘긴다
        input._depth       = _bListingRecursive ? ScanDepth::Recursive : ScanDepth::TopOnly;
        _folderJob.start<&EditorFolderListingInput::collect>( "EditorFolderListing", std::move( input ) );
        _bFolderDirty = SW_FALSE;
    }

    void ContentBrowserViewModel::applyFolderListing( vector<EditorFolderListingEntry>& listEntry )
    {
        _listEntry = std::move( listEntry );
        ++_visibleInputRevision;
        // 폴더 먼저, 그다음 이름 순이다. 하위 에셋은 원본 바로 뒤에 둔다 — 원본의 이름 · id 로 줄을 세우고 같은 원본 안에서는 원본이 먼저다.
        const auto findGroupID = []( const AssetEntry& entry ) -> const string&
        { return entry._ownerSourceID.empty() ? entry._relativePath : entry._ownerSourceID; };
        const auto findGroupName = [&findGroupID]( const AssetEntry& entry ) -> string_view
        { return PathUtil::getFileNamePart( findGroupID( entry ) ); };
        VectorUtil::sort( _listEntry, [&]( const AssetEntry& entryA, const AssetEntry& entryB )
        {
            if ( entryA._bIsFolder != entryB._bIsFolder )
                return entryA._bIsFolder > entryB._bIsFolder;
            const string_view groupA = findGroupName( entryA );
            const string_view groupB = findGroupName( entryB );
            if ( groupA != groupB )
                return groupA < groupB;
            if ( findGroupID( entryA ) != findGroupID( entryB ) )
                return findGroupID( entryA ) < findGroupID( entryB );
            if ( entryA._ownerSourceID.empty() != entryB._ownerSourceID.empty() )
                return entryA._ownerSourceID.empty();
            return entryA._name < entryB._name;
        } );
    }

    void ContentBrowserViewModel::syncWithContentChanges()
    {
        const uint64 serial = ContentBrowserViewModelInternal::getContentChangeSerial();
        if ( serial == _seenContentChangeSerial )
            return;
        _seenContentChangeSerial = serial;
        _bFolderDirty            = SW_TRUE;
        _folderCache.invalidate();
    }

    void ContentBrowserViewModel::startFolderTreeScans()
    {
        const uint32 folderCount = _folderCache.startScans();
        if ( folderCount > 0 )
            editor::EditorSubsystem::getSubsystem<EditorAssetSubsystem>().getFolderScanCount().add( folderCount );
    }

    void ContentBrowserViewModel::openFolder( const AbsolutePath& absolutePath )
    {
        vector<ContentBrowserBreadcrumb> listBreadcrumb;
        makeTrailForFolder( absolutePath, listBreadcrumb );
        selectFolder( absolutePath, listBreadcrumb );
    }

    void ContentBrowserViewModel::selectFolder( const AbsolutePath& absolutePath, const vector<ContentBrowserBreadcrumb>& listBreadcrumb, bool bRecordHistory )
    {
        if ( absolutePath.empty() )
            return; // 못 찾은 즐겨찾기 폴더 — 지금 폴더를 그대로 둔다
        if ( bRecordHistory )
            _history.record( absolutePath, listBreadcrumb );

        // 탐색과 I/O 는 실제 파일 시스템의 대소문자를 쓰고, 새로 만드는 파일 이름은 소문자다(에셋 id 규칙).
        _selectedFolderAbs = absolutePath;
        _listBreadcrumb    = listBreadcrumb;
        _selectedAssetAbs  = {};
        _bFolderDirty      = SW_TRUE;
    }

    void ContentBrowserViewModel::selectBreadcrumb( size_t breadcrumbIndex )
    {
        if ( breadcrumbIndex >= _listBreadcrumb.size() )
            return;
        // 조각까지 잘라 둔 사본을 넘긴다 — selectFolder 가 `_listBreadcrumb` 를 덮어쓴다.
        const vector<ContentBrowserBreadcrumb> listBreadcrumb( _listBreadcrumb.begin(), _listBreadcrumb.begin() + static_cast<std::ptrdiff_t>( breadcrumbIndex + 1 ) );
        selectFolder( listBreadcrumb.back()._absolutePath, listBreadcrumb );
    }

    void ContentBrowserViewModel::makeTrailForFolder( const AbsolutePath& folderAbs, vector<ContentBrowserBreadcrumb>& outListBreadcrumb ) const
    {
        for ( const Root& root : _listRoot )
        {
            if ( PathUtil::isPathUnderRoot( root._absolutePath.str(), folderAbs.str(), RootInclusion::IncludeRoot ) )
            {
                ContentBrowserBreadcrumb::makeFolderTrail( root._displayName, root._absolutePath, folderAbs, outListBreadcrumb );
                return;
            }
        }
        ContentBrowserBreadcrumb::makeFolderTrail( {}, {}, folderAbs, outListBreadcrumb );
    }

    void ContentBrowserViewModel::navigateBack()
    {
        // 이력을 적지 않고 고르므로 항목 포인터는 selectFolder 안에서도 유효하다.
        const ContentBrowserHistory::Entry* pEntry = _history.stepBack();
        if ( pEntry != nullptr )
            selectFolder( pEntry->_folderPathAbs, pEntry->_listBreadcrumb, false );
    }

    void ContentBrowserViewModel::navigateForward()
    {
        const ContentBrowserHistory::Entry* pEntry = _history.stepForward();
        if ( pEntry != nullptr )
            selectFolder( pEntry->_folderPathAbs, pEntry->_listBreadcrumb, false );
    }

    const vector<const EditorFolderListingEntry*>& ContentBrowserViewModel::collectVisibleEntries( string_view searchText )
    {
        VisibleCache& cache              = _visibleCache;
        const uint32  registryGeneration = EditorAssetTypeRegistry::getGeneration();
        const bool    bSameInput         = cache._inputRevision == _visibleInputRevision && cache._typeRevision == _typeFilter.getRevision() && cache._registryGeneration == registryGeneration &&
                                           ( string_view{ cache._searchText } == searchText );
        if ( bSameInput )
            return cache._listVisible;
        cache._inputRevision                      = _visibleInputRevision;
        cache._typeRevision                       = _typeFilter.getRevision();
        cache._registryGeneration                 = registryGeneration;
        cache._searchText                         = string{ searchText };
        vector<const AssetEntry*>& outListVisible = cache._listVisible;
        const EditorListFilter     filter{ searchText };
        outListVisible.clear();
        outListVisible.reserve( _listEntry.size() );
        for ( const AssetEntry& entry : _listEntry )
        {
            const bool bPassesType = entry._bIsFolder || _typeFilter.matches( entry._relativePath ); // 보이는 종류(`findEntryType`)와 같은 입력 — 폴더 자리로 가르는 종류가 있다
            const bool bFolded     = entry._ownerSourceID.empty() == false && filter.isActive() == false && isSourceExpanded( entry._ownerSourceID ) == false;
            const bool bListed     = bPassesType && bFolded == false;
            if ( bListed && filter.matches( entry._name ) )
                outListVisible.push_back( &entry );
        }
        cache._subAssetCount = static_cast<uint32>( ContainerUtil::countIf( outListVisible, []( const AssetEntry* pEntry )
        { return pEntry->_ownerSourceID.empty() == false; } ) );
        return outListVisible;
    }

    void ContentBrowserViewModel::toggleSubAssets( const AbsolutePath& sourceAbs )
    {
        for ( const AssetEntry& entry : _listEntry )
        {
            if ( entry._subAssetCount == 0 || entry._absolutePath.isSamePath( sourceAbs ) == false )
                continue;
            const string key = PathUtil::normalizePath( entry._relativePath ).str();
            ++_visibleInputRevision;
            if ( VectorUtil::removeIf( _listExpandedSourceID, [&key]( const string& expanded )
            { return expanded == key; } ) == 0 )
                _listExpandedSourceID.push_back( key );
            return;
        }
    }

    bool ContentBrowserViewModel::isSubAssetsExpanded( const AssetEntry& entry ) const
    {
        return entry._subAssetCount > 0 && isSourceExpanded( entry._relativePath );
    }

    bool ContentBrowserViewModel::isSourceExpanded( string_view sourceID ) const
    {
        // 펼친 id 는 접은 글로 쥔다 — 견줄 때 글자마다 접어 항목마다 접은 글을 짓지 않는다(보이는 줄을 모으는 반복이 프레임마다 모든 항목에 부른다).
        for ( const string& expanded : _listExpandedSourceID )
        {
            if ( PathUtil::isSameAssetID( sourceID, expanded ) )
                return true;
        }
        return false;
    }

    void ContentBrowserViewModel::expandSubAssets( string_view sourceID )
    {
        ++_visibleInputRevision;
        (void)VectorUtil::addUnique( _listExpandedSourceID, PathUtil::normalizePath( sourceID ).str() );
    }

    AbsolutePath ContentBrowserViewModel::findOwnerSourceFile( string_view assetID )
    {
        if ( AssetPaths::findRootType( assetID ) == ContentRootType::Source )
            return {};
        const string sourceID = AssetImportRules{ ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules() }.findImportedSource( editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath(), assetID );
        return sourceID.empty() ? AbsolutePath{} : findAssetFile( sourceID );
    }

    void ContentBrowserViewModel::selectAsset( const AssetEntry& entry )
    {
        _selectedAssetAbs = entry._absolutePath;
        if ( entry._bIsFolder )
            return;
        editor::EditorSubsystem::getSubsystem<EditorAssetPathSubsystem>().setFocusedAssetPath( entry._relativePath.c_str() );
    }

    AbsolutePath ContentBrowserViewModel::findAssetFile( string_view assetID )
    {
        return EditorAssetFileCommands::findOperationPath( assetID ).value_or( AbsolutePath{} );
    }

    AbsolutePath ContentBrowserViewModel::findPayloadAssetFile( uint64 payloadID )
    {
        string assetID;
        if ( EditorDragPayload::tryGetAssetID( payloadID, assetID ) == false )
            return {};
        return findAssetFile( assetID );
    }

    bool ContentBrowserViewModel::revealAsset( string_view assetID )
    {
        const optional<AbsolutePath> filePath = EditorAssetFileCommands::findOperationPath( PathUtil::normalizePath( assetID ).str() ); // 디스크 파일(없으면 비어 있다)
        if ( filePath.has_value() == false )
            return false; // 쿠킹 묶음에만 있는 애셋 — 보일 폴더가 없다
        const AbsolutePath ownerAbs = findOwnerSourceFile( assetID );
        if ( ownerAbs.empty() )
        {
            openFolder( filePath->getParent() );
        }
        else
        {
            // 산출물은 원본 폴더 목록에서 원본 아래 하위 에셋으로 보인다(유니티 Ping 이 모델을 펼치는 것과 같다)
            openFolder( ownerAbs.getParent() );
            expandSubAssets( editor::EditorSubsystem::getSubsystem<AssetPaths>().toAssetID( ownerAbs ) );
        }
        // 폴더를 고르면 선택이 비므로 그 뒤에 고른다 — 목록이 새로 와도 경로로 고르므로 그 타일이 고른 채 선다.
        _selectedAssetAbs = *filePath;
        editor::EditorSubsystem::getSubsystem<EditorAssetPathSubsystem>().setFocusedAssetPath( string{ assetID }.c_str() );
        return true;
    }

    void ContentBrowserViewModel::selectAssetPath( const AbsolutePath& absolutePath )
    {
        for ( const AssetEntry& entry : _listEntry )
        {
            if ( entry._absolutePath.isSamePath( absolutePath ) )
            {
                selectAsset( entry );
                return;
            }
        }
    }

    void ContentBrowserViewModel::openAsset( const AssetEntry& entry )
    {
        if ( entry._bIsFolder )
        {
            vector<ContentBrowserBreadcrumb> listBreadcrumb = _listBreadcrumb;
            ContentBrowserBreadcrumb::appendChildBreadcrumb( entry._absolutePath, listBreadcrumb );
            selectFolder( entry._absolutePath, listBreadcrumb );
            return;
        }

        selectAsset( entry );
        SW_LOG_TRACE_ID( "ContentBrowserViewModel.Open", "Open: %#", entry._relativePath.c_str() );
        (void)EditorAssetCommands::openPath( entry._relativePath ); // 실패는 openPath 가 알린다
    }

    bool ContentBrowserViewModel::isSelected( const AssetEntry& entry, bool bFolderToo ) const
    {
        if ( entry._absolutePath.isSamePath( _selectedAssetAbs ) )
            return true;
        return bFolderToo && entry._bIsFolder && entry._absolutePath.isSamePath( _selectedFolderAbs );
    }

    void ContentBrowserViewModel::applySavedSearch( const ContentBrowserCollectionStore::SavedSearch& search )
    {
        _typeFilter.selectByLabel( search._typeFilterLabel );
        _collectionBrowser.close();
    }

    void ContentBrowserViewModel::saveSearch( string_view searchText )
    {
        _collectionBrowser.saveSearch( _typeFilter.getSelectedIndex() == 0 ? string_view{} : string_view{ _typeFilter.getSelectedLabel() }, searchText );
    }

    void ContentBrowserViewModel::createCollection()
    {
        const bool bFileSelected = _selectedAssetAbs.empty() == false && FileUtil::isFolder( _selectedAssetAbs ) == false;
        _collectionBrowser.createCollection( bFileSelected ? editor::EditorSubsystem::getSubsystem<AssetPaths>().toAssetID( _selectedAssetAbs ) : string{} );
    }

    void ContentBrowserViewModel::selectAfterFileChange( const AbsolutePath& absolutePath )
    {
        // 감시도 같은 변경을 알리지만 한두 프레임 늦다. 결과를 아는 위치에서 바로 다시 읽는다.
        _selectedAssetAbs = absolutePath;
        _bFolderDirty     = SW_TRUE;
        _folderCache.invalidate();
        // 이 변경 전에 시작한 스캔은 이동이 고친 색인을 오래된 결과로 덮어쓴다. 그 결과를 버리고 새로 스캔한다.
        ContentBrowserViewModelInternal::getHotReload().restartPendingReferenceScan();
    }

    bool ContentBrowserViewModel::createNewFolder()
    {
        AbsolutePath folderAbs;
        if ( EditorAssetFileCommands::createFolder( _selectedFolderAbs, folderAbs ) == false )
            return false;
        selectAfterFileChange( folderAbs );
        return true;
    }

    bool ContentBrowserViewModel::createNewAsset( const EditorNewAssetTemplate& assetTemplate )
    {
        AbsolutePath assetAbs;
        if ( EditorAssetFileCommands::createAsset( _selectedFolderAbs, assetTemplate, assetAbs ) == false )
            return false;
        selectAfterFileChange( assetAbs );
        return true;
    }

    bool ContentBrowserViewModel::duplicateAsset( const AbsolutePath& absolutePath )
    {
        AbsolutePath assetAbs;
        if ( EditorAssetFileCommands::duplicateAsset( absolutePath, assetAbs ) == false )
            return false;
        selectAfterFileChange( assetAbs );
        return true;
    }

    bool ContentBrowserViewModel::beginRename( const AbsolutePath& absolutePath, string& outStem )
    {
        const bool bStarted = _fileActions.beginRename( absolutePath, outStem );
        if ( bStarted )
            _pendingMoves.discardRename();
        return bStarted;
    }

    void ContentBrowserViewModel::cancelRename()
    {
        _fileActions.cancelRename();
        _pendingMoves.discardRename();
    }

    EditorAssetIndex* ContentBrowserViewModel::findCurrentReferenceIndex()
    {
        return ContentBrowserViewModelInternal::getHotReload().findCurrentReferenceIndex();
    }

    void ContentBrowserViewModel::applyPendingMove()
    {
        // 옮기기 하나가 역색인을 다시 읽게 하므로 다음 옮기기는 역색인이 다시 따라온 뒤에 돈다.
        ContentBrowserMoveQueue::Move move;
        const bool                    bMoveTaken = _pendingMoves.isEmpty() == false && findCurrentReferenceIndex() != nullptr && _pendingMoves.takeNext( move );
        if ( bMoveTaken == false )
            return;
        if ( move._bRename )
            (void)commitRename( move._newName ); // 실패(이름 규칙 · 이미 있음)는 moveAsset 이 알린다
        else
            (void)moveAssetToFolder( move._sourceAbs, move._folderAbs );
    }

    bool ContentBrowserViewModel::commitRename( string_view newName )
    {
        EditorAssetIndex* pIndex = findCurrentReferenceIndex();
        if ( pIndex == nullptr )
        {
            _pendingMoves.addRename( newName );
            SW_LOG_INFO_ID( "ContentBrowserViewModel.MoveWaitsForReferenceIndex", "Rename waits for the reference index to catch up with the last file change" );
            return true;
        }
        AbsolutePath destinationAbs;
        if ( _fileActions.commitRename( newName, *pIndex, destinationAbs ) == false )
            return false;
        selectAfterFileChange( destinationAbs );
        return true;
    }

    bool ContentBrowserViewModel::isRenaming( const AssetEntry& entry ) const
    {
        const AbsolutePath& renamingAbs = _fileActions.getRenamingPath();
        return renamingAbs.empty() == false && entry._absolutePath.isSamePath( renamingAbs );
    }

    bool ContentBrowserViewModel::moveAssetToFolder( const AbsolutePath& sourceAbs, const AbsolutePath& folderAbs )
    {
        EditorAssetIndex* pIndex = findCurrentReferenceIndex();
        if ( pIndex == nullptr )
        {
            _pendingMoves.addMove( sourceAbs, folderAbs );
            SW_LOG_INFO_ID( "ContentBrowserViewModel.MoveWaitsForReferenceIndex", "Move waits for the reference index to catch up with the last file change" );
            return true;
        }
        AbsolutePath destinationAbs;
        if ( ContentBrowserFileActions::moveAssetToFolder( sourceAbs, folderAbs, *pIndex, destinationAbs ) == false )
            return false;
        selectAfterFileChange( destinationAbs );
        return true;
    }

    void ContentBrowserViewModel::requestMoveToFolder( const AbsolutePath& sourceAbs, const AbsolutePath& folderAbs )
    {
        _moveRequest.request( sourceAbs, folderAbs );
    }

    bool ContentBrowserViewModel::updateMoveRequest()
    {
        return _moveRequest.isActive() && _moveRequest.update( findCurrentReferenceIndex() );
    }

    bool ContentBrowserViewModel::confirmMoveRequest()
    {
        AbsolutePath sourceAbs;
        AbsolutePath folderAbs;
        return _moveRequest.take( sourceAbs, folderAbs ) && moveAssetToFolder( sourceAbs, folderAbs ); // 적용 때 계획을 다시 세운다(확인을 기다리는 사이 파일이 바뀌었을 수 있다)
    }

    void ContentBrowserViewModel::cancelMoveRequest()
    {
        _moveRequest.cancel();
    }

    bool ContentBrowserViewModel::confirmDeleteAsset()
    {
        if ( _fileActions.confirmDelete() == false )
            return false;
        // 지운 파일이 목록과 선택에 남지 않도록 지금 폴더를 다시 읽는다. 파일 감시도 같은 변경을 알리지만 한두 프레임 늦다.
        _selectedAssetAbs = {};
        _bFolderDirty     = SW_TRUE;
        _folderCache.invalidate();
        return true;
    }

    void ContentBrowserViewModel::importFilesFromDialog()
    {
        if ( _selectedFolderAbs.empty() )
        {
            SW_LOG_WARNING_ID( "ContentBrowserViewModel.SelectDestinationFolderBefore", "Select a destination folder before importing." );
            return;
        }
        _importFolderAbs = _selectedFolderAbs;
        _importQueue.openDialog( _importFolderAbs.str() );
    }

    uint32 ContentBrowserViewModel::importDroppedFiles( const vector<string>& listPath, const AbsolutePath& destinationFolderAbs )
    {
        if ( destinationFolderAbs.empty() )
        {
            SW_LOG_WARNING_ID( "ContentBrowserViewModel.ImportCancelledNoDestination", "Import cancelled — no destination folder." );
            return 0;
        }
        const EditorToolDefaults&   defaults = editor::EditorSubsystem::getSubsystem<EditorToolDefaults>();
        ContentBrowserFileDropRules rules{};
        EditorAssetTypeRegistry::appendImportExtensions( rules._listExtension );
        rules._maxBytes = static_cast<uint64>( defaults._fileDropMaxMegabytes ) * constant::memory::kBytesPerMegabyte;
        rules._maxCount = defaults._fileDropMaxCount;

        vector<ContentBrowserFileDropPlan::DroppedFile> listFile;
        ContentBrowserFileDropPlan::collectDroppedFiles( listPath, listFile );
        ContentBrowserFileDropPlan plan;
        ContentBrowserFileDropPlan::make( listFile, rules, plan );
        for ( const ContentBrowserFileDropPlan::RejectedFile& rejected : plan._listRejected )
        {
            SW_LOG_WARNING_ID( "ContentBrowser.FileDropRejected", "Dropped file not imported (%#): %#", EnumNameCache::getEnumText( rejected._reason ), rejected._path.c_str() );
        }
        const uint32 imported = plan._listImport.empty() ? 0u : EditorAssetFileCommands::importFiles( destinationFolderAbs, plan._listImport );
        if ( imported > 0 )
            _bFolderDirty = SW_TRUE;
        SW_LOG_INFO_ID( "ContentBrowser.FileDropImported", "Imported %# of %# dropped file(s) into %#", imported, static_cast<uint64>( listPath.size() ), destinationFolderAbs.str() );
        return imported;
    }

    void ContentBrowserViewModel::processPendingImports()
    {
        vector<string> listPath;
        if ( _importQueue.takePending( listPath ) == false )
            return;
        if ( _importFolderAbs.empty() )
        {
            SW_LOG_WARNING_ID( "ContentBrowserViewModel.ImportCancelledNoDestination", "Import cancelled — no destination folder." );
            return;
        }
        vector<AbsolutePath> listSourcePath;
        for ( const string& pickedPath : listPath )
        {
            listSourcePath.push_back( FileUtil::toDiskPath( pickedPath ) ); // 파일 대화상자가 고른 글이다
        }
        if ( EditorAssetFileCommands::importFiles( _importFolderAbs, listSourcePath ) > 0 )
            _bFolderDirty = SW_TRUE;
    }

    bool ContentBrowserViewModel::isReferenceIndexCurrent() const
    {
        return ContentBrowserViewModelInternal::getHotReload().isReferenceIndexCurrent();
    }

    void ContentBrowserViewModel::showReferences( const AbsolutePath& absolutePath, bool bDependencies )
    {
        _referenceSearch.query( getReferenceIndex(), absolutePath, bDependencies );
    }

    const EditorAssetIndex& ContentBrowserViewModel::getReferenceIndex()
    {
        return ContentBrowserViewModelInternal::getHotReload().getReferenceIndex();
    }

    bool ContentBrowserViewModel::isImportBusy()
    {
        return ContentBrowserViewModelInternal::getHotReload().isImportBusy();
    }

    bool ContentBrowserViewModel::isReferenceScanPending()
    {
        return ContentBrowserViewModelInternal::getHotReload().isReferenceScanPending();
    }

    string ContentBrowserViewModel::describeSourceControlStatus( const AssetEntry& entry )
    {
        if ( entry._bIsFolder )
            return {};
        return EditorSubsystem::getInEditorScope<EditorSourceControlSubsystem>().describeStatus( entry._absolutePath, entry._bReadOnly );
    }

    ContentBrowserViewModel::SourceControlBadge ContentBrowserViewModel::getSourceControlBadge( const AssetEntry& entry )
    {
        if ( entry._bIsFolder )
            return SourceControlBadge::None;
        if ( EditorSubsystem::getInEditorScope<EditorSourceControlSubsystem>().findLock( entry._absolutePath ) != nullptr )
            return SourceControlBadge::Locked;
        return entry._bReadOnly ? SourceControlBadge::ReadOnly : SourceControlBadge::None;
    }

    bool ContentBrowserViewModel::openAsset( string_view assetPath )
    {
        return EditorAssetCommands::openPath( assetPath ); // 실패는 openPath 가 알린다
    }

    void ContentBrowserViewModel::showInFileExplorer( string_view absolutePath )
    {
        (void)EditorAssetFileCommands::showInFileExplorer( absolutePath ); // 실패는 그 함수가 로그에 남긴다
    }

    string ContentBrowserViewModel::findMainSelectionAssetID()
    {
        // 선택 동기화: 메인 씬 칸만 따른다 — 미리보기 창(프리팹 창)에서 고른 부품은 콘텐츠 브라우저를 움직이지 않는다(`EditorSelectionSyncSubsystem`).
        const EditorSelectionSyncSubsystem* pSync = editor::EditorSubsystem::findSubsystem<EditorSelectionSyncSubsystem>();
        return pSync != nullptr ? pSync->getEntry( EditorSelectionContext::MainScene )._assetPath : string{};
    }

    bool ContentBrowserViewModel::tryGetReferenceIndexCurrent( bool& outbCurrent )
    {
        const AssetHotReloadSubsystem* const pHotReload = editor::EditorSubsystem::findSubsystem<AssetHotReloadSubsystem>();
        if ( pHotReload == nullptr )
            return false;
        outbCurrent = pHotReload->isReferenceIndexCurrent();
        return true;
    }

    ContentBrowserViewModel::MoveRequest::MoveRequest()
        : _sourceAbs{}
        , _folderAbs{}
        , _plan{}
        , _bPlanned{ SW_FALSE }
    {
    }

    void ContentBrowserViewModel::MoveRequest::request( const AbsolutePath& sourceAbs, const AbsolutePath& folderAbs )
    {
        _sourceAbs = sourceAbs;
        _folderAbs = folderAbs;
        _plan      = EditorAssetMovePlan{};
        _bPlanned  = SW_FALSE;
    }

    bool ContentBrowserViewModel::MoveRequest::update( const EditorAssetIndex* pIndex )
    {
        if ( _bPlanned == SW_TRUE )
            return true;
        if ( pIndex == nullptr )
            return false;                                                                            // 낡은 색인으로 세운 계획은 고칠 참조를 빠뜨린다
        (void)ContentBrowserFileActions::planMoveToFolder( _sourceAbs, _folderAbs, *pIndex, _plan ); // 옮길 수 없으면 `_failure` 를 창이 보인다
        _bPlanned = SW_TRUE;
        return true;
    }

    bool ContentBrowserViewModel::MoveRequest::take( AbsolutePath& outSourceAbs, AbsolutePath& outFolderAbs )
    {
        if ( isActive() == false )
            return false;
        outSourceAbs = _sourceAbs;
        outFolderAbs = _folderAbs;
        cancel();
        return true;
    }

    void ContentBrowserViewModel::MoveRequest::cancel()
    {
        request( {}, {} );
    }

    ContentBrowserViewModel::ReferenceSearch::ReferenceSearch()
        : _queryID{}
        , _listResult{}
        , _bDependencyQuery{ SW_FALSE }
    {
    }

    void ContentBrowserViewModel::ReferenceSearch::query( const EditorAssetIndex& index, const AbsolutePath& absolutePath, bool bDependencies )
    {
        const AssetPaths& assetPaths = editor::EditorSubsystem::getSubsystem<AssetPaths>();
        _queryID                     = assetPaths.toAssetID( absolutePath );
        _bDependencyQuery            = bDependencies ? SW_TRUE : SW_FALSE;
        // 원본은 그 산출물까지 함께 묻는다 — 씬 · 프리팹은 원본이 아니라 산출물(메시 · 머티리얼)을 가리키므로 원본만 물으면 늘 빈 결과다(유니티도 모델의 참조에 하위 에셋을 넣는다).
        vector<string> listTarget{ _queryID };
        AssetImportRules{ ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules() }.collectImportedOutputs( assetPaths.getRootFolderPath(), _queryID, listTarget );
        _listResult.clear();
        vector<EditorAssetReference> listFound;
        for ( const string& target : listTarget )
        {
            if ( bDependencies )
                index.findDependencies( target, listFound );
            else
                index.findReferrers( target, listFound );
            for ( EditorAssetReference& found : listFound )
            {
                _listResult.push_back( std::move( found ) );
            }
        }
    }

    SW_EDITOR_SUBSYSTEM( ContentBrowserRequestSubsystem );
} // namespace sw::editor
