/**
 * @file ContentBrowserViewModel.h
 * @brief 콘텐츠 브라우저의 상태와 동작입니다 — 루트, 지금 폴더와 목록, 이력, 선택, 이름 바꾸기 · 삭제 대기, 임포트, 참조 역색인, 종류 필터(ImGui 없음).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/Queue/LockedSwapQueue.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Asset/EditorAssetIndex.h"
#include "Editor/Base/Commands/Asset/EditorAssetIndexJob.h"
#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Selection/ListSelection.h"
#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserBreadcrumb.h"
#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserCollectionStore.h"
#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserFavorite.h"
#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserFileActions.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

// 콘텐츠 브라우저의 참조 찾기입니다. Find References 와 Show Dependencies 의 결과를 가집니다. 색인은 에디터 전역(`AssetReferenceTracker`)의 것을 읽습니다.
namespace sw::editor
{
    class IEditorAssetTypeActions;
    struct EditorNewAssetTemplate;

    /** @brief 에셋 명령(`Model/ContentBrowserCommands.cpp`)이 창에 넣는 요청의 종류입니다. 팝업 · 이름 칸은 창(View)이 연다. */
    ENUM()
    enum class ContentBrowserRequestType : uint8
    {
        Reveal,           ///< 그 에셋의 폴더를 열고 고른다(Browse to Asset)
        OpenFolder,       ///< 그 폴더를 연다(`content.open`)
        ShowReferences,   ///< 참조 찾기 결과 창
        ShowDependencies, ///< 의존 결과 창
        Rename,           ///< 이름 칸을 연다
        Duplicate,        ///< 복제한다
        Delete,           ///< 지우기 확인 대화상자
    };

    /** @brief 콘텐츠 브라우저 요청 하나입니다(값만). */
    struct ContentBrowserRequest
    {
        ContentBrowserRequestType _type{ ContentBrowserRequestType::Reveal };
        AbsolutePath              _absolutePath;
    };

    /**
     * @class ContentBrowserRequestSubsystem
     * @brief 에셋 명령과 콘텐츠 브라우저 창 사이에 오가는 값(명령이 쌓은 요청 · 창이 내건 선택)의 주인입니다. 에디터 범위 서브시스템이고 UI 스레드에서만 쓴다.
     * @details 명령은 Model 에 있어 창 인스턴스를 모르고, 창이 닫혀 있어도 요청을 쌓아 둔다.
     */
    class ContentBrowserRequestSubsystem final : public EditorSubsystem
    {
    public:
        /** @brief 창이 내건 지금 선택입니다. 대상 없이 부른 명령(단축키)이 읽는다. */
        struct PublishedSelection
        {
            AbsolutePath _assetAbs;
            bool         _bFile{ false }; ///< 폴더가 아닌 파일이다. 선택이 바뀐 프레임에 한 번 디스크에서 본다
        };

        SW_SUBSYSTEM_NAME( "ContentBrowserRequestSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override;

        vector<ContentBrowserRequest>& getRequests() { return _listRequest; }
        PublishedSelection&            getSelection() { return _selection; }

    private:
        vector<ContentBrowserRequest> _listRequest{};
        PublishedSelection            _selection{};
    };

    /**
     * @class ContentBrowserViewModel
     * @brief 콘텐츠 브라우저 창(`ContentBrowserPanel`)의 모델입니다. 창은 이것을 들고 그리기만 하고, 디스크 · 선택 · 색인을 바꾸는 일은 모두 여기를 지납니다.
     * @details 언리얼 Content Browser 의 `SContentBrowser`(뷰)와 에셋 레지스트리 · 경로 상태(모델)를 나눈 것과 같은 선이다. 인스펙터의 `Model/` 처럼
     *          ImGui 를 include 하지 않아 화면 없이 부를 수 있다. 창 상태(입력란 글, 타일 크기, 팝업을 열 표시)는 창이 가진다.
     */
    class ContentBrowserViewModel
    {
    public:
        /**
         * @class ReferenceSearch
         * @brief 마지막 질의의 결과입니다. 언리얼 Content Browser 의 Reference Viewer 를 테이블 하나로 줄인 것입니다.
         * @details 역색인을 최신으로 두는 일은 `AssetHotReloadSubsystem` 가 가진 `AssetReferenceTracker` 가 한다 — 핫 리로드의 연쇄도 같은 색인을 읽는다. 질의와 결과는 UI 스레드에서만 다룬다.
         */
        class ReferenceSearch
        {
        public:
            ReferenceSearch();

            /**
             * @brief 에셋의 참조를 찾아 결과를 바꿉니다.
             * @param bDependencies false 면 그 에셋을 사용하는 쪽(Find References)을, true 면 그 에셋이 사용하는 쪽(Show Dependencies)을 찾습니다.
             * @details 임포트 원본이면 그 산출물(`AssetImportRules::collectImportedOutputs`)의 결과를 함께 낸다.
             */
            void query( const EditorAssetIndex& index, const AbsolutePath& absolutePath, bool bDependencies );

            /** @brief 마지막 질의의 대상 에셋 id 를 반환합니다. */
            const string& getQueryID() const { return _queryID; }
            /** @brief 마지막 질의가 Show Dependencies 였으면 true 입니다. */
            bool isDependencyQuery() const { return _bDependencyQuery == SW_TRUE; }
            /** @brief 마지막 질의의 결과 행을 반환합니다. */
            const vector<EditorAssetReference>& getResultList() const { return _listResult; }

        private:
            string                       _queryID; ///< 마지막 질의의 대상 에셋 id
            vector<EditorAssetReference> _listResult;
            uint8                        _bDependencyQuery : 1; ///< 마지막 질의가 Show Dependencies 였다
        };

        /**
         * @class TypeFilter
         * @brief 종류 필터 목록을 종류 등록에서 만들고, 고른 필터로 항목을 거릅니다.
         * @details 종류는 플러그인 모듈이 올라오고 내려갈 때 바뀐다. 목록을 세대(`EditorAssetTypeRegistry::getGeneration`)가 바뀔 때 다시 만들고,
         *          고른 필터는 순번이 아니라 종류로 기억한다 — 앞에 종류가 끼어도 고른 필터가 다른 종류로 바뀌지 않는다. 고른 종류가 사라지면 All 로 돌아간다.
         */
        class TypeFilter
        {
        public:
            TypeFilter();

            /** @brief 종류 등록이 바뀌었으면 목록을 다시 만듭니다. 그리기 전에 부릅니다. */
            void sync();

            /** @brief 필터 목록입니다(`sync` 뒤). 맨 앞이 All, 맨 뒤가 Other 입니다. */
            const vector<EditorAssetBrowserFilter>& getFilters() const { return _listFilter; }
            /** @brief 고른 필터의 순번입니다. */
            uint32 getSelectedIndex() const { return static_cast<uint32>( _selectedIndex.get() ); }
            /** @brief 고른 필터의 라벨입니다. 목록이 아직 없으면 "All" 입니다. */
            const utf8* getSelectedLabel() const;
            /** @brief 순번 @p index 의 필터를 고릅니다. 범위 밖이면 무시합니다. */
            void select( uint32 index );
            /** @brief 라벨 @p label 의 필터를 고릅니다. 빈 라벨은 All 이고, 없는 라벨이면 지금 필터를 그대로 둡니다. */
            void selectByLabel( string_view label );
            /** @brief 목록이나 고른 필터가 바뀔 때마다 오르는 번호입니다(1 부터). 같으면 `matches` 의 판정도 같습니다(종류 등록 세대는 따로 본다). */
            uint64 getRevision() const { return _revision; }

            /** @brief 파일 @p path 가 고른 필터를 지나면 true 입니다. 폴더는 부르는 쪽이 거르지 않습니다. */
            bool matches( string_view path ) const;

        private:
            vector<EditorAssetBrowserFilter> _listFilter;
            uint32                           _generation;         ///< 목록을 만든 종류 등록의 세대
            EditorAssetType                  _selectedType;       ///< 고른 종류. All · Other 는 빈 값이다
            uint8                            _bSelectedOther : 1; ///< Other 를 골랐다
            uint8                            _bBuilt         : 1; ///< 목록을 한 번이라도 만들었다
            ListSelection                    _selectedIndex;      ///< `_listFilter` 안의 순번
            uint64                           _revision;           ///< `getRevision`
        };

        /**
         * @class CollectionBrowser
         * @brief 저장 검색 · 컬렉션(`ContentBrowserCollectionStore`)과 그 화면 상태(펼친 컬렉션 · 이름 창의 입력)입니다. 바꾼 범위의 파일은 바꾼 함수가 바로 씁니다.
         */
        class CollectionBrowser
        {
        public:
            /** @brief 저장 검색 · 새 컬렉션 이름 창의 입력입니다. */
            struct NameInput
            {
                string _name;
                bool   _bShared{ false }; ///< 공유 범위를 골랐다(`Config/Editor` 의 프로젝트 파일)
            };

            CollectionBrowser();

            /** @brief 두 파일을 처음 한 번 읽습니다. 그리기 전에 부릅니다. */
            void load();

            const ContentBrowserCollectionStore& getStore() const { return _store; }
            /** @brief 이름 창이 고치는 입력입니다. */
            NameInput& editNameInput() { return _nameInput; }

            /** @brief 펼친 컬렉션입니다. 폴더 보기이거나 그 컬렉션이 없어졌으면 nullptr 입니다. */
            const ContentBrowserCollection* findActive() const;
            bool                            isActive( const ContentBrowserCollection& collection ) const;
            /** @brief 컬렉션을 폴더 대신 펼칩니다. */
            void open( const ContentBrowserCollection& collection );
            /** @brief 폴더 보기로 돌아갑니다. */
            void close();

            /** @brief 컬렉션에 에셋을 더합니다. */
            void addAsset( string_view name, bool bShared, string_view assetID );
            /** @brief 펼친 컬렉션에서 에셋을 뺍니다(에셋 파일은 그대로). */
            void removeAssetFromActive( string_view assetID );
            /** @brief 펼친 컬렉션을 지우고 폴더 보기로 돌아갑니다(에셋 파일은 그대로). */
            void removeActive();
            /** @brief 이름 창의 이름으로 검색을 저장합니다. @p typeFilterLabel 이 비면 All 입니다. */
            void saveSearch( string_view typeFilterLabel, string_view searchText );
            /** @brief 이름 창의 이름으로 컬렉션을 만들고 @p firstAssetID 가 있으면 넣습니다. */
            void createCollection( string_view firstAssetID );

        private:
            /** @brief 바뀐 범위의 파일을 씁니다. */
            void saveFile( bool bShared );

        private:
            ContentBrowserCollectionStore _store;
            NameInput                     _nameInput;
            string                        _activeName;        ///< 펼친 컬렉션의 이름. 비었으면 폴더 보기다
            uint8                         _bActiveShared : 1; ///< 펼친 컬렉션이 공유 범위다
            uint8                         _bLoaded       : 1; ///< 두 파일을 읽었다
        };

        /** @brief 이름이 있는 콘텐츠 루트입니다. 표시 이름과 절대 경로를 가집니다. */
        struct Root
        {
            string       _displayName;
            AbsolutePath _absolutePath;
        };

        using AssetEntry = EditorFolderListingEntry;

        ContentBrowserViewModel() noexcept;

        // ------------------------------------------------------------------------------
        // 0) 에디터 창구 — MVVM View(`ContentBrowserPanel`)가 작업 공간 · 명령 헤더를 보지 않게 서비스 접근을 여기 모은다(`docs/agents/EditorUI.md`)
        // ------------------------------------------------------------------------------
        /** @brief 에셋 @p assetPath(에셋 id 또는 디스크 경로)를 그 종류의 도구로 엽니다. 열지 못하면 false 이고 이유는 알림 · 로그에 남는다. */
        static bool openAsset( string_view assetPath );
        /** @brief 에셋 id 가 가리키는 있는 파일 · 폴더의 자리입니다(`EditorAssetFileCommands::findOperationPath`). 없으면 빈 경로입니다. */
        [[nodiscard]] static AbsolutePath findAssetFile( string_view assetID );
        /** @brief 끌기 페이로드 id(`EditorDragPayload`)가 실은 에셋의 디스크 자리입니다. 모르는 id 이거나 디스크에 없으면 빈 경로입니다. */
        [[nodiscard]] static AbsolutePath findPayloadAssetFile( uint64 payloadID );
        /** @brief OS 파일 탐색기에서 @p absolutePath 를 보입니다. */
        static void showInFileExplorer( string_view absolutePath );
        /** @brief 메인 씬 선택이 가리키는 에셋의 에셋 id 입니다(선택 동기화 — 미리보기 창의 선택은 따르지 않는다). 없으면 빈 글입니다. */
        [[nodiscard]] static string findMainSelectionAssetID();
        /** @brief 참조 역색인이 마지막 `Content/` 변경을 반영했으면 @p outbCurrent 가 true 입니다. 에디터 범위가 없으면 false 를 돌려줍니다(감시 값). */
        [[nodiscard]] static bool tryGetReferenceIndexCurrent( bool& outbCurrent );
        /** @brief 에셋 명령의 요청을 쌓고 창 열기를 요청합니다(창이 닫혀 있으면 다음 프레임에 열려 꺼낸다 — 언리얼 Sync to Content Browser). */
        static void postRequest( ContentBrowserRequestType type, const AbsolutePath& absolutePath );
        /** @brief 창의 지금 선택(절대 경로)입니다 — 대상 없이 부른 명령(단축키)이 쓴다. 창이 한 번도 그려지지 않았으면 비어 있다. */
        [[nodiscard]] static AbsolutePath findPublishedSelection();
        /** @brief `findPublishedSelection` 이 폴더가 아닌 파일이면 true 입니다. 선택이 바뀐 프레임에 한 번 보고 적어 둔 값이라 명령 조건이 매번 디스크를 묻지 않는다. */
        [[nodiscard]] static bool isPublishedSelectionFile();

        // ------------------------------------------------------------------------------
        // 1) 프레임 — 창이 내용을 그리기 전에 한 번 부른다
        // ------------------------------------------------------------------------------
        /**
         * @brief 루트 · 임포트 · `Content/` 변경 · 참조 역색인 · 폴더 목록을 맞춥니다.
         * @param bSearchActive 검색어가 있으면 하위 폴더의 파일까지 본다(언리얼과 유니티의 프로젝트 검색과 같다).
         */
        void update( bool bSearchActive );
        /**
         * @brief 쌓인 요청을 꺼냅니다. 모델만 바꾸는 요청(폴더 열기 · 고르기 · 복제)은 여기서 적용하고, 창이 열 팝업 · 이름 칸의 요청만 @p outRequest 로 돌려준다.
         * @return 창이 처리할 요청을 꺼냈으면 true 입니다(없으면 false — 루프의 끝).
         */
        [[nodiscard]] bool takeViewRequest( ContentBrowserRequest& outRequest );

        // ------------------------------------------------------------------------------
        // 2) 루트와 폴더
        // ------------------------------------------------------------------------------
        const vector<Root>&                     getRoots() const { return _listRoot; }
        const vector<AssetEntry>&               getEntries() const { return _listEntry; }
        const AbsolutePath&                     getSelectedFolderPath() const { return _selectedFolderAbs; }
        const vector<ContentBrowserBreadcrumb>& getBreadcrumbs() const { return _listBreadcrumb; }
        /** @brief 폴더 트리 노드의 값입니다. 처음 보는 폴더면 하위 폴더 읽기를 청하고 빈 목록을 돌려준다. 참조는 재귀 중에도 유효하다. */
        ContentBrowserFolder& requestFolder( const AbsolutePath& folderAbs ) { return _folderCache.requestFolder( folderAbs ); }
        /** @brief 이번 그리기가 청한 폴더의 읽기를 워커에 냅니다. 트리를 다 그린 뒤 부릅니다. */
        void startFolderTreeScans();
        /** @brief 폴더 트리에 읽는 중인 폴더가 있으면 true 입니다. 그동안 창은 연속 프레임을 청한다(워커가 끝내도 창 메시지는 오지 않는다). */
        bool isFolderTreePending() const { return _folderCache.isPending(); }
        /** @brief 폴더 트리 캐시를 비웁니다. 다음 그리기가 다시 읽기를 청한다. */
        void clearFolderTreeCache() { _folderCache.clear(); }
        /** @brief 폴더 목록을 다시 읽도록 예약했거나 읽는 중이면 true 입니다. */
        bool isFolderRefreshPending() const { return _bFolderDirty || _folderJob.isPending(); }
        /** @brief 루트 · 폴더 트리 · 목록 · 선택을 비우고 다시 읽습니다(툴바 Refresh). */
        void refreshAll();

        /** @brief 폴더로 이동합니다. 그 폴더가 속한 콘텐츠 루트에서 브레드크럼 경로도 함께 만듭니다. */
        void openFolder( const AbsolutePath& absolutePath );
        /** @brief 폴더를 고르고 목록을 다시 읽게 합니다. @p listBreadcrumb 는 그 폴더의 브레드크럼 경로입니다. */
        void selectFolder( const AbsolutePath& absolutePath, const vector<ContentBrowserBreadcrumb>& listBreadcrumb, bool bRecordHistory = true );
        /** @brief 지금 브레드크럼 경로의 @p breadcrumbIndex 번째 조각까지로 이동합니다. */
        void selectBreadcrumb( size_t breadcrumbIndex );
        bool canNavigateBack() const { return _history.canNavigateBack(); }
        bool canNavigateForward() const { return _history.canNavigateForward(); }
        void navigateBack();
        void navigateForward();

        /** @brief 게임 팩 루트의 수입니다. 활성 게임이 있으면 그 게임이 싣는 팩 가운데 공용 팩 밖의 수입니다. */
        uint32 getGameRootCount() const { return _gameRootCount; }
        /** @brief 즐겨찾기 표입니다(보이는 순서, 이름은 지금 언어). */
        const vector<ContentBrowserFavorite>& loadFavorites() { return _favorites.load(); }
        /** @brief 즐겨찾기(`loadFavorites`)마다 푼 디스크 폴더입니다(같은 차례, 못 찾으면 빈 경로). 루트를 다시 읽을 때(`refreshRoots`) 바뀐다. */
        const vector<AbsolutePath>& getFavoriteFolders() const { return _listFavoriteFolder; }
        /** @brief 그 표시 이름(`game`, `engine`)을 가진 루트가 있으면 true 입니다. */
        bool hasRoot( string_view displayName ) const;

        // ------------------------------------------------------------------------------
        // 3) 필터와 선택
        // ------------------------------------------------------------------------------
        TypeFilter& getTypeFilter() { return _typeFilter; }
        /**
         * @brief 종류 필터와 검색어 @p searchText 를 지나는 항목을 @p outListVisible 에 씁니다. 항목을 복사하지 않고 가리키기만 합니다.
         * @details 하위 에셋(임포트 산출물)은 그 원본을 펼쳤을 때만 보인다. 검색 중에는 펼침과 상관없이 맞는 하위 에셋도 보인다.
         *          결과는 항목 목록 · 펼침 · 종류 필터 · 검색어가 같으면 지난 프레임의 것을 그대로 돌려준다(검색 중에는 하위 폴더 전체 목록을 프레임마다 거르지 않는다).
         *          돌려준 목록은 다음 `update` 나 위 입력이 바뀌는 호출 전까지만 유효하다.
         */
        const vector<const AssetEntry*>& collectVisibleEntries( string_view searchText );
        /** @brief 마지막 `collectVisibleEntries` 결과 가운데 하위 에셋(임포트 산출물)의 수입니다. */
        uint32 getVisibleSubAssetCount() const { return _visibleCache._subAssetCount; }
        /** @brief 원본 @p sourceAbs 의 하위 에셋을 펼치거나 접습니다. 보기만 바꾸므로 되돌리기에 적지 않는다. */
        void toggleSubAssets( const AbsolutePath& sourceAbs );
        /** @brief 원본 항목 @p entry 의 하위 에셋을 펼쳤으면 true 입니다. */
        bool isSubAssetsExpanded( const AssetEntry& entry ) const;

        const AbsolutePath& getSelectedAssetPath() const { return _selectedAssetAbs; }
        /** @brief 항목을 고릅니다. 파일이면 에셋 포커스도 그 에셋으로 옮긴다. */
        void selectAsset( const AssetEntry& entry );
        /** @brief 지금 목록에 있는 @p absolutePath 항목을 고릅니다. 목록에 없으면 아무 일도 없습니다. */
        void selectAssetPath( const AbsolutePath& absolutePath );
        /**
         * @brief 에셋 id @p assetID 의 폴더로 가서 그 애셋을 고릅니다(언리얼 "Browse to Asset" · Ctrl+B). 메인 씬에서 고른 오브젝트의 애셋(`EditorSelectionSyncSubsystem`)을 찾아갈 때 쓴다.
         * @return 디스크에 없는 애셋(쿠킹 묶음에만 있다)이면 false 이고 아무것도 바꾸지 않는다.
         */
        [[nodiscard]] bool revealAsset( string_view assetID );
        /** @brief 폴더면 들어가고, 파일이면 고르고 엽니다(`EditorAssetCommands::openPath`). */
        void openAsset( const AssetEntry& entry );
        /** @brief 항목이 고른 것이면 true 입니다. @p bFolderToo 면 지금 폴더인 폴더 항목도 고른 것으로 칩니다(타일 보기). */
        bool isSelected( const AssetEntry& entry, bool bFolderToo ) const;

        CollectionBrowser& getCollectionBrowser() { return _collectionBrowser; }
        /** @brief `getCollectionBrowser` 의 읽기 짝입니다(감시 값). */
        const CollectionBrowser& getCollectionBrowser() const { return _collectionBrowser; }
        /** @brief 저장 검색의 종류 필터를 다시 걸고 폴더 보기로 돌아갑니다. 검색 글은 창의 입력란이 받습니다. */
        void applySavedSearch( const ContentBrowserCollectionStore::SavedSearch& search );
        /** @brief 지금 종류 필터와 검색 글 @p searchText 를 이름 창의 이름으로 저장합니다. */
        void saveSearch( string_view searchText );
        /** @brief 이름 창의 이름으로 컬렉션을 만듭니다. 고른 에셋이 있으면 바로 넣습니다(언리얼의 "Add to new collection"). */
        void createCollection();

        // ------------------------------------------------------------------------------
        // 4) 파일 관리 — 성공하면 결과를 고르고 목록을 다시 읽게 한다
        // ------------------------------------------------------------------------------
        [[nodiscard]] bool createNewFolder();
        [[nodiscard]] bool createNewAsset( const EditorNewAssetTemplate& assetTemplate );
        /** @brief 이름 바꾸기를 시작합니다. 시작했으면 true 이고 @p outStem 에 확장자를 뺀 이름을 씁니다. 폴더는 받지 않습니다. */
        [[nodiscard]] bool beginRename( const AbsolutePath& absolutePath, string& outStem );
        /**
         * @brief 이름 바꾸기를 @p newName 으로 끝냅니다. 참조 역색인이 마지막 파일 변경을 따라오기 전이면 그때까지 미뤘다가 `update` 이 실행한다(입력은 그동안 열려 있다).
         * @details 언리얼이 에셋 레지스트리 스캔이 끝날 때까지 이름 바꾸기를 미루는 것과 같다 — 거절하면 늦게 닿은 파일 변경 알림 하나가 사용자의 Enter 를 버린다.
         */
        bool commitRename( string_view newName );
        /** @brief 이름 바꾸기를 끝냅니다. 역색인을 기다리던 이름도 버립니다. */
        void cancelRename();
        bool isRenaming( const AssetEntry& entry ) const;
        /**
         * @brief 끌어 놓은 에셋 · 폴더의 옮기기를 확인 대기로 둡니다. 창이 미리보기(옮길 파일 수 · 고칠 참조 · 바깥 도메인 · 고칠 수 없는 참조)를 보이고 확인을 받는다.
         * @details 언리얼 콘텐츠 브라우저가 놓을 때 Move Here 를 묻는 자리다. 계획은 역색인이 따라온 뒤에 세운다(`updateMoveRequest`).
         */
        void requestMoveToFolder( const AbsolutePath& sourceAbs, const AbsolutePath& folderAbs );
        /** @brief 확인을 기다리는 옮기기가 있으면 true 입니다. */
        bool hasMoveRequest() const { return _moveRequest.isActive(); }
        /** @brief 역색인이 따라왔고 아직 계획하지 않았으면 계획합니다. 확인 대화상자가 그릴 때마다 부른다. 계획했으면 true 입니다. */
        bool updateMoveRequest();
        /** @brief 계획한 옮기기의 미리보기입니다(`updateMoveRequest` 가 true 일 때만 뜻이 있다). */
        const EditorAssetMovePlan& getMoveRequestPlan() const { return _moveRequest.getPlan(); }
        /** @brief 확인을 기다리는 옮기기의 대상 폴더(디스크 경로)입니다. */
        const AbsolutePath& getMoveRequestFolderPath() const { return _moveRequest.getFolderPath(); }
        /** @brief 계획한 옮기기를 적용합니다(트랜잭션 — 지면 되돌린다). */
        bool confirmMoveRequest();
        /** @brief 기다리던 옮기기를 버립니다. */
        void cancelMoveRequest();
        /** @brief 지울 에셋을 정합니다. 확인은 창이 받는다. */
        void                requestDeleteAsset( const AbsolutePath& absolutePath ) { _fileActions.requestDelete( absolutePath ); }
        const AbsolutePath& getPendingDeletePath() const { return _fileActions.getPendingDeletePath(); }
        /** @brief 기다리던 에셋을 휴지통으로 보냅니다. 성공하면 선택을 비우고 목록을 다시 읽게 합니다. */
        bool confirmDeleteAsset();
        void cancelDeleteAsset() { _fileActions.cancelDelete(); }
        /** @brief 대화상자로 지금 폴더에 파일을 임포트합니다. 고른 경로는 뒤따르는 `update` 이 처리하고, 대화상자를 연 동안 폴더를 옮겨도 연 때의 폴더로 들어간다. */
        void importFilesFromDialog();
        /** @brief 임포트할 폴더가 있으면 true 입니다. */
        bool canImport() const { return _selectedFolderAbs.empty() == false; }
        /**
         * @brief OS 에서 놓은 파일 @p listPath(믿지 않는 경로)를 폴더 @p destinationFolderAbs 로 임포트합니다 — 규칙(`ContentBrowserFileDropPlan`)으로 거른 뒤 대화상자 임포트와 같은 길을 탄다.
         * @details 규칙의 한도는 설정(`EditorToolDefaults::_fileDropMaxMegabytes` · `_fileDropMaxCount`), 확장자는 임포트 종류 표다. 거른 파일은 사유와 함께 경고(`ContentBrowser.FileDropRejected`)로,
         *          받은 수는 `ContentBrowser.FileDropImported` 로 남긴다. 임포트한 파일 수를 돌려준다.
         */
        uint32 importDroppedFiles( const vector<string>& listPath, const AbsolutePath& destinationFolderAbs );

        // ------------------------------------------------------------------------------
        // 5) 참조 찾기
        // ------------------------------------------------------------------------------
        /** @brief 참조 역색인이 에디터가 본 마지막 `Content/` 변경까지 반영했으면 true 입니다. */
        bool                   isReferenceIndexCurrent() const;
        const ReferenceSearch& getReferenceSearch() const { return _referenceSearch; }
        /** @brief 에셋의 참조(@p bDependencies 면 의존)를 찾습니다. 결과는 `getReferenceSearch` 입니다. */
        void showReferences( const AbsolutePath& absolutePath, bool bDependencies );
        /** @brief 에디터 전역의 참조 역색인입니다(`AssetHotReloadSubsystem::getReferenceIndex`). */
        static const EditorAssetIndex& getReferenceIndex();
        /** @brief 임포트가 기다리거나 돌고 있으면 true 입니다(`AssetHotReloadSubsystem::isImportBusy`). */
        static bool isImportBusy();
        /** @brief 역색인 스캔이 워커에서 진행 중이면 true 입니다. */
        static bool isReferenceScanPending();
        /**
         * @brief 색인에서 고르는 썸네일 이미지(머티리얼의 알베도 …)가 바뀔 수 있을 때마다 바뀌는 번호입니다. 이 번호가 바뀌면 미리보기 경로(`getOrCreatePreviewPath`)와 렌더한 썸네일을 다시 고른다.
         * @details 색인이 마지막 `Content/` 변경을 반영한 프레임(`update`)에 그 변경 번호로 바뀐다. 한 번도 반영하지 못했으면 0 이고, 스캔 도중에는 그대로라 지난 색인으로 고른 그림을 계속 쓴다.
         */
        uint64 getPreviewSourceRevision() const { return _previewSourceRevision; }
        /** @brief 항목의 이미지 미리보기 경로입니다(종류 동작 @p actions 가 짓는다). 미리보기가 없으면 빈 글입니다. */
        const string& getOrCreatePreviewPath( const IEditorAssetTypeActions& actions, const AssetEntry& entry ) { return _previewPathCache.getOrCreate( actions, entry._relativePath, _previewSourceRevision ); }

        /** @brief 항목 옆에 그릴 버전 관리 표지입니다. 잠금(누가 걸었든)이 읽기 전용보다 먼저다. */
        ENUM()
        enum class SourceControlBadge : uint8
        {
            None,
            ReadOnly,
            Locked,
        };
        /** @brief 항목의 표지를 돌려줍니다. 글을 짓지 않아 보이는 카드마다 프레임마다 불러도 된다(폴더는 `None`). */
        static SourceControlBadge getSourceControlBadge( const AssetEntry& entry );
        /** @brief 표지의 이유 글입니다. 문자열을 지으니 툴팁이 뜰 때만 부른다. 표지가 `None` 이면 빈 문자열입니다. */
        static string describeSourceControlStatus( const AssetEntry& entry );

    private:
        /** @brief `ContentBrowserViewModel::collectVisibleEntries` 의 지난 입력과 결과입니다. 입력이 모두 같으면 결과를 다시 짓지 않습니다. */
        struct VisibleCache
        {
            string                                  _searchText;
            uint64                                  _inputRevision{ 0 };      ///< `ContentBrowserViewModel::_visibleInputRevision`. 0 은 아직 짓지 않음
            uint64                                  _typeRevision{ 0 };       ///< `TypeFilter::getRevision`
            uint32                                  _registryGeneration{ 0 }; ///< `EditorAssetTypeRegistry::getGeneration`(종류 판정이 바뀐다)
            uint32                                  _subAssetCount{ 0 };
            vector<const EditorFolderListingEntry*> _listVisible;
        };

        /**
         * @class PreviewPathCache
         * @brief 에셋 id → 그 종류의 이미지 미리보기 경로(`IEditorAssetTypeActions::findImagePreviewPath`)입니다. 카드마다 프레임마다 경로 글을 짓지 않게 합니다.
         */
        class PreviewPathCache
        {
        public:
            PreviewPathCache();

            /** @brief 경로를 찾고 없으면 짓습니다. 종류 등록의 세대나 @p sourceRevision(`getPreviewSourceRevision`)이 바뀌었으면 모두 비우고 다시 짓습니다. */
            const string& getOrCreate( const IEditorAssetTypeActions& actions, const string& assetID, uint64 sourceRevision );

        private:
            static constexpr size_t kMaxCount = 4096; ///< 넘으면 비우고 보이는 카드부터 다시 채운다

            unordered_map<string, string> _mapPath;
            uint64                        _sourceRevision;     ///< `_mapPath` 를 채운 때의 `getPreviewSourceRevision`
            uint32                        _registryGeneration; ///< `_mapPath` 를 채운 때의 `EditorAssetTypeRegistry::getGeneration`
        };

        /**
         * @class ImportQueue
         * @brief 임포트할 원본 경로를 스레드 사이로 넘기는 대기열입니다.
         * @details 파일 대화상자는 백그라운드에서 열리고 결과도 그 스레드에서 온다(`onDialogResult`). 임포트는 에셋 파일을 쓰고 목록을 다시 읽게 하므로
         *          메인 스레드에서 `takePending` 으로 꺼내 실행한다. 받는 쪽과 꺼내는 쪽이 다른 스레드라 뮤텍스 하나로 지킨다.
         */
        class ImportQueue
        {
        public:
            /** @brief 빈 대기열을 만듭니다. */
            ImportQueue();

            /**
             * @brief 임포트할 파일을 고르는 대화상자를 엽니다. 고른 경로는 `onDialogResult` 로 들어옵니다.
             * @param initialFolderAbs 대화상자가 처음 보일 폴더입니다. 임포트 대상 폴더를 넘깁니다.
             * @warning 대화상자가 닫힐 때 이 객체의 주소로 결과를 넘깁니다. 대화상자가 열려 있는 동안 객체를 옮기거나 지우지 않습니다.
             */
            void openDialog( string_view initialFolderAbs );
            /** @brief 쌓인 경로를 모두 꺼내 @p outListPath 에 둡니다. 꺼낼 것이 없으면 false 이고 @p outListPath 는 비웁니다. */
            bool takePending( vector<string>& outListPath );

        private:
            /** @brief 파일 대화상자에서 고른 경로가 들어왔습니다. 어느 스레드에서 불러도 됩니다. */
            void onDialogResult( const vector<string>& listPath );

        private:
            LockedSwapQueue<string> _pendingPath;
        };

        /**
         * @class MoveRequest
         * @brief 끌어 놓은 옮기기 하나의 확인 대기입니다. 원본이 비었으면 기다리는 것이 없고, 계획은 역색인이 따라온 뒤 한 번 세운다.
         */
        class MoveRequest
        {
        public:
            MoveRequest();

            bool                       isActive() const { return _sourceAbs.empty() == false; }
            const EditorAssetMovePlan& getPlan() const { return _plan; }
            const AbsolutePath&        getFolderPath() const { return _folderAbs; }

            /** @brief 새 옮기기를 기다리게 합니다(앞 것은 버린다). */
            void request( const AbsolutePath& sourceAbs, const AbsolutePath& folderAbs );
            /** @brief 아직 계획하지 않았으면 @p pIndex 로 계획합니다. 역색인이 따라오기 전(nullptr)이면 미룬다. 계획했으면 true 입니다. */
            bool update( const EditorAssetIndex* pIndex );
            /** @brief 기다리던 옮기기의 원본 · 대상 폴더를 꺼내고 비웁니다. 기다리는 것이 없으면 false 입니다. */
            bool take( AbsolutePath& outSourceAbs, AbsolutePath& outFolderAbs );
            void cancel();

        private:
            AbsolutePath        _sourceAbs; ///< 원본(파일 · 폴더)
            AbsolutePath        _folderAbs; ///< 대상 폴더
            EditorAssetMovePlan _plan;      ///< 미리보기(`_bPlanned` 일 때만 뜻이 있다)
            uint8               _bPlanned : 1;
        };

        /** @brief 루트 목록을 다시 구성합니다. 지금 폴더가 숨긴 팩 안이면 첫 루트로 옮긴다. */
        void refreshRoots();
        /** @brief 지금 폴더의 목록을 워커에 청합니다. */
        void refreshCurrentFolder();
        /** @brief 워커가 읽어 온 목록을 폴더 먼저, 이름 순으로 적용합니다. */
        void applyFolderListing( vector<EditorFolderListingEntry>& listEntry );
        /** @brief `Content/` 가 바뀌었으면 목록과 폴더 트리를 다시 읽게 합니다. 에디터 밖에서 바꾼 경우도 포함합니다. */
        void syncWithContentChanges();
        /** @brief 원본 에셋 id @p sourceID 의 하위 에셋을 펼쳤으면 true 입니다(글을 짓지 않고 견준다). */
        [[nodiscard]] bool isSourceExpanded( string_view sourceID ) const;
        /** @brief 임포트 대화상자가 고른 경로를 대화상자를 연 때의 폴더로 임포트합니다. */
        void processPendingImports();
        /** @brief 목록과 폴더 트리를 다시 읽게 하고 @p absolutePath 를 고릅니다. 이 변경 전에 시작한 색인 스캔은 버린다. */
        void selectAfterFileChange( const AbsolutePath& absolutePath );
        /** @brief 옮기기가 고칠 역색인입니다. 마지막 변경을 아직 반영하지 않았으면 nullptr 입니다. */
        EditorAssetIndex* findCurrentReferenceIndex();
        /** @brief 역색인이 따라왔으면 미뤄 둔 옮기기를 실행합니다(`update`). */
        void applyPendingMove();
        /**
         * @brief 임포트 산출물 @p assetID(`Content/`)의 원본 파일 자리입니다. 산출물이 아니거나 원본이 디스크에 없으면 빈 경로입니다.
         * @details 산출물은 원본 아래 하위 에셋으로 보이므로 "에셋 찾아가기" 는 원본 폴더를 열고 원본을 펼친다(유니티 Ping 이 모델을 펼치는 것과 같다).
         */
        static AbsolutePath findOwnerSourceFile( string_view assetID );
        /** @brief 원본 에셋 id @p sourceID 의 하위 에셋을 펼친 채로 둡니다. */
        void expandSubAssets( string_view sourceID );
        /** @brief 폴더가 속한 콘텐츠 루트에서 그 폴더까지의 브레드크럼 경로를 만듭니다. */
        void makeTrailForFolder( const AbsolutePath& folderAbs, vector<ContentBrowserBreadcrumb>& outListBreadcrumb ) const;
        bool duplicateAsset( const AbsolutePath& absolutePath );
        /** @brief 에셋을 @p folderAbs 로 옮기고 참조를 고칩니다. 역색인이 따라오기 전이면 `commitRename` 처럼 미룬다. */
        [[nodiscard]] bool moveAssetToFolder( const AbsolutePath& sourceAbs, const AbsolutePath& folderAbs );

    private:
        vector<Root>                                                                    _listRoot;
        vector<AssetEntry>                                                              _listEntry;
        AbsolutePath                                                                    _selectedFolderAbs;
        vector<ContentBrowserBreadcrumb>                                                _listBreadcrumb; /**< 지금 폴더의 브레드크럼 경로. 예: "Favorites / Shaders / bin" */
        AbsolutePath                                                                    _selectedAssetAbs;
        AbsolutePath                                                                    _importFolderAbs;         /**< 임포트 대화상자를 연 때의 폴더 */
        ContentBrowserHistory                                                           _history;                 /**< 뒤로 가기 · 앞으로 가기 이력 */
        ContentBrowserFileActions                                                       _fileActions;             /**< 이름 바꾸기와 삭제 확인을 기다리는 상태, 디스크를 바꾸는 작업 */
        ContentBrowserMoveQueue                                                         _pendingMoves;            /**< 역색인이 따라오기를 기다리는 옮기기(`commitRename` · `moveAssetToFolder`) */
        MoveRequest                                                                     _moveRequest;             /**< 확인을 기다리는 끌어 놓기 */
        ReferenceSearch                                                                 _referenceSearch;         /**< 마지막 참조 찾기의 결과(색인은 `AssetHotReloadSubsystem` 의 것) */
        ImportQueue                                                                     _importQueue;             /**< 파일 대화상자가 고른 임포트 경로. 메인 스레드가 꺼내 임포트한다 */
        TypeFilter                                                                      _typeFilter;              /**< 종류 필터 목록과 고른 필터. 종류 등록이 바뀌면 다시 만든다 */
        EditorBackgroundJob<EditorFolderListingInput, vector<EditorFolderListingEntry>> _folderJob;               /**< 고른 폴더의 항목 읽기(워커, `EditorFolderListingInput::collect`) */
        ContentBrowserFolderCache                                                       _folderCache;             /**< 폴더 트리의 하위 폴더. 워커가 읽고 그리기는 캐시만 본다 */
        uint64                                                                          _seenContentChangeSerial; /**< 마지막으로 반영한 `AssetHotReloadSubsystem::getContentChangeSerial` */
        uint64                                                                          _visibleInputRevision;    /**< `_listEntry` 나 `_listExpandedSourceID` 가 바뀔 때마다 오른다(1 부터). 둘을 바꾸는 곳(`refreshAll` · `applyFolderListing` · `toggleSubAssets` · `expandSubAssets`)이 올린다 */
        uint64                                                                          _previewSourceRevision;   /**< `getPreviewSourceRevision` — 색인이 따라온 마지막 `Content/` 변경 번호 + 1(0 = 아직 색인 없음) */
        PreviewPathCache                                                                _previewPathCache;
        CollectionBrowser                                                               _collectionBrowser;
        VisibleCache                                                                    _visibleCache;         /**< 마지막 `collectVisibleEntries` 의 입력과 결과 */
        vector<string>                                                                  _listExpandedSourceID; /**< 하위 에셋을 펼친 원본의 에셋 id(정규화). 폴더를 옮겨도 남는다(유니티 프로젝트 창과 같다) */
        vector<string>                                                                  _listGamePackRoot;     /**< 활성 게임이 싣는 팩(`EditorPaths::collectGamePackRoots`, `refreshRoots` 가 읽는다 — 그릴 때마다 매니페스트를 읽지 않는다) */
        ContentBrowserFavoriteList                                                      _favorites;            /**< 즐겨찾기 표와 지금 언어로 푼 이름 */
        vector<AbsolutePath>                                                            _listFavoriteFolder;   /**< 즐겨찾기마다 푼 디스크 폴더(`loadFavorites` 와 같은 차례, 못 찾으면 빈 경로). `refreshRoots` 가 푼다 — 그릴 때마다 디스크를 찾지 않는다 */
        uint32                                                                          _gameRootCount;        /**< `_listRoot` 가운데 게임 팩 루트의 수(`refreshRoots` 가 센다) */
        uint8                                                                           _bRootsDirty       : 1;
        uint8                                                                           _bFolderDirty      : 1;
        uint8                                                                           _bListingRecursive : 1; /**< 지금 목록에 하위 폴더의 파일까지 포함한다(검색 중) */
    };
} // namespace sw::editor
