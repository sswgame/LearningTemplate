/**
 * @file ContentBrowserPanel.h
 * @brief 활성 게임 팩과 Engine / Common / Editor 애셋 트리를 탐색하고 참조를 찾는 콘텐츠 브라우저 창입니다.
 */
#pragma once
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Workspace/Layout/EditorPanelID.h"
#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserCollectionStore.h"
#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserViewModel.h"
#include "Editor/Shell/GUI/EditorThumbnailCache.h"
#include "Editor/Shell/GUI/Model/EditorRenderedThumbnailCache.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/Input/EditorInputGUI.h"

#include "Foundation/Reflection/ReflectionMacros.h"

struct ImDrawList;

namespace sw::editor
{
    class IEditorAssetTypeActions;

    /** @brief 이번 프레임에 그린 폴더 타일 · 줄 하나의 화면 사각형입니다 — OS 에서 놓은 파일이 그 위에 떨어지면 그 폴더로 임포트한다. */
    struct ContentBrowserFolderDropRect
    {
        float2       _min{};
        float2       _max{};
        AbsolutePath _folderAbs{};
    };

    /**
     * @brief 콘텐츠 루트를 탐색하고 애셋을 선택하거나 여는 창입니다.
     * @details 창은 그리기(뷰)만 한다. 루트 · 목록 · 이력 · 선택 · 파일 관리 · 참조 역색인은 모델(`ContentBrowserViewModel`)이 가지고, 아래 공개 함수는 모델로 넘긴다.
     *          창이 가진 것은 화면 상태뿐이다(입력란 글, 타일 크기, 보기 모드, 팝업을 열 표시, 썸네일 캐시).
     */
    class ContentBrowserPanel : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = editorpanel::kContentBrowser.c_str();
        /** @brief 창 제목입니다(ImGui 창 이름 — 자체 테스트가 창을 찾을 때 이 상수를 쓴다). */
        static constexpr const utf8* kPanelTitle = "Content Browser";

        /** @brief 콘텐츠 브라우저 창을 만듭니다. */
        ContentBrowserPanel() noexcept;

        // ------------------------------------------------------------------------------
        // 1) EditorPanel: 제목과 그리기
        // ------------------------------------------------------------------------------
        /** @brief 창 제목을 반환합니다. */
        const utf8*    getPanelTitle() const override { return kPanelTitle; }
        EditorDockSlot getDefaultDockSlot() const override { return EditorDockSlot::Bottom; }
        /** @brief 썸네일 캐시가 가진 텍스처와 ImGui 등록을 해제합니다. */
        void shutdown() override;

        // ------------------------------------------------------------------------------
        // 1-1) 삭제와 테스트용 함수. 우클릭 Delete 는 requestDeleteAsset, 확인 모달, confirmDeleteAsset 순서로 진행한다. 자체 테스트도 같은 경로를 부른다
        // ------------------------------------------------------------------------------
        /** @brief 폴더로 이동합니다. 그 폴더가 속한 콘텐츠 루트에서 브레드크럼 경로도 함께 만듭니다. */
        void openFolder( const AbsolutePath& absolutePath ) { _model.openFolder( absolutePath ); }
        /** @brief 에셋 id @p assetID 의 폴더로 가서 그 애셋을 고르고 작업 공간 포커스(인스펙터)를 옮깁니다(`ContentBrowserViewModel::revealAsset`). 디스크에 없는 애셋이면 false 입니다. */
        [[nodiscard]] bool revealAsset( string_view assetID ) { return _model.revealAsset( assetID ); }
        /** @brief 현재 폴더 목록의 항목 수를 반환합니다. 필터를 적용하기 전의 수입니다. */
        uint32 getEntryCount() const { return static_cast<uint32>( _model.getEntries().size() ); }
        /** @brief 폴더 목록을 다시 읽도록 예약했거나 읽는 중이면 true 입니다. */
        bool isFolderRefreshPending() const { return _model.isFolderRefreshPending(); }
        /** @brief 에셋 삭제 확인 모달을 엽니다. 실제 삭제는 사용자가 확인한 뒤 `confirmDeleteAsset` 이 합니다. */
        void requestDeleteAsset( const AbsolutePath& absolutePath );
        /**
         * @brief 확인을 기다리던 에셋을 OS 휴지통으로 보냅니다. 성공하면 선택을 비우고 폴더 목록을 다시 읽게 합니다.
         * @return 휴지통으로 보냈으면 true 입니다. 기다리던 에셋이 없거나 보내지 못했으면 false 이며, 실패는 `EditorAssetFileCommands::deleteAsset` 이 알립니다.
         */
        bool confirmDeleteAsset() { return _model.confirmDeleteAsset(); }
        /** @brief 폴더 트리가 캐시한 하위 폴더를 비웁니다. 다음 그리기에서 디스크를 다시 읽으며, Refresh 와 같은 효과입니다. */
        void clearFolderTreeCache() { _model.clearFolderTreeCache(); }

        // ------------------------------------------------------------------------------
        // 1-2) 게임 팩 루트와 참조 찾기. 우클릭 Find References, Show Dependencies 가 부르는 함수와 같다
        // ------------------------------------------------------------------------------
        /** @brief `game/` 아래 루트의 수를 반환합니다. 활성 게임이 있으면 그 게임이 싣는 팩(`ContentPackList`) 가운데 공용 팩 밖의 수입니다. */
        uint32 getGameRootCount() const { return _model.getGameRootCount(); }
        /** @brief 루트 목록에 그 표시 이름(`game`, `engine`)을 가진 루트가 있으면 true 입니다. */
        bool hasRoot( string_view displayName ) const { return _model.hasRoot( displayName ); }
        /**
         * @brief 참조 역색인이 에디터가 본 마지막 `Content/` 변경까지 반영했으면 true 입니다(`AssetReferenceTracker::isCurrent`).
         * @details 자동화 감시 값(`Editor.ReferenceIndexReady` · `Editor.ReferenceCount`)과 이름 바꾸기 · 옮기기가 본다. 한 번 만든 색인이 있어도 스캔이 돌면 false 다.
         */
        bool isReferenceIndexCurrent() const { return _model.isReferenceIndexCurrent(); }
        /**
         * @brief 내용이 화면에 보이는데 참조 역색인이 아직 마지막 변경을 반영하지 않았으면 true 입니다. 자동화 시계 잡기 조건(`ContentBrowserReferenceIndex`)입니다.
         * @details 색인은 에디터 프레임마다 따라온다(`AssetHotReloadSubsystem::update`). 시계는 내용이 보일 때만 잡는다 — 가려진 탭 · 접힌 창 · 닫힌 패널이면 감시 값은 값을 내지 않고,
         *          시나리오는 패널을 앞에 두고(`panel.focus content_browser`) 기다린다.
         */
        bool isWaitingForReferenceIndex() const;
        /** @brief 참조 역색인을 반환합니다. */
        const EditorAssetIndex& getReferenceIndex() const { return ContentBrowserViewModel::getReferenceIndex(); }
        /**
         * @brief 에셋의 참조를 찾아 결과 창을 엽니다.
         * @param bDependencies false 면 그 에셋을 사용하는 쪽(Find References)을, true 면 그 에셋이 사용하는 쪽(Show Dependencies)을 찾습니다.
         */
        void showReferences( const AbsolutePath& absolutePath, bool bDependencies );
        /** @brief 마지막 참조 찾기의 결과 행 수를 반환합니다. */
        uint32 getReferenceResultCount() const { return static_cast<uint32>( _model.getReferenceSearch().getResultList().size() ); }
        // ------------------------------------------------------------------------------
        // 1-3) 에셋 관리. 툴바 Add, `asset.*` 명령(맥락 메뉴 · 단축키), 폴더로 드래그 앤 드롭이 부르는 함수다
        // ------------------------------------------------------------------------------
        /** @brief 지금 고른 에셋의 절대 경로입니다. 없으면 빈 문자열입니다. */
        const string& getSelectedAssetPath() const { return _model.getSelectedAssetPath().str(); }
        /** @brief 지금 목록에 있는 @p absolutePath 항목을 고릅니다. 목록에 없으면 아무 일도 없습니다. */
        void selectAssetPath( const AbsolutePath& absolutePath ) { _model.selectAssetPath( absolutePath ); }
        /** @brief 에셋을 같은 폴더에 복제하고 사본을 선택합니다. */
        bool duplicateAsset( const AbsolutePath& absolutePath ) { return _model.duplicateAsset( absolutePath ); }
        /** @brief 에셋 이름을 제자리에서 바꾸는 입력을 시작합니다. 입력란에는 확장자를 뺀 이름이 들어갑니다. 폴더는 받지 않습니다. */
        void beginRename( const AbsolutePath& absolutePath );
        /** @brief 이름을 바꾸는 중인 에셋의 경로를 반환합니다. 없으면 빈 문자열입니다. */
        const AbsolutePath& getRenamingPath() const { return _model.getRenamingPath(); }
        /** @brief 이름 바꾸기를 @p newName 으로 끝냅니다. 확장자는 생략해도 됩니다. 참조를 고치고 새 이름을 선택합니다. */
        bool commitRename( string_view newName ) { return _model.commitRename( newName ); }
        /** @brief 썸네일 캐시가 보관한 텍스처 썸네일 수를 반환합니다. */
        uint32 getThumbnailCacheCount() const { return _thumbnailCache.getCachedCount(); }
        /** @brief 지난 그리기에서 종류 아이콘으로 그린 타일 수를 반환합니다. 이미지 썸네일이 없는 종류가 해당합니다. */
        uint32 getFallbackGlyphCount() const { return _lastFallbackGlyphCount; }
        /** @brief 지난 그리기에서 공 모양 이미지(그 에셋이 적은 색 텍스처 — 머티리얼)로 그린 타일 수입니다(감시 값 `Editor.ThumbnailRoundImageCount`). */
        uint32 getRoundImageCount() const { return _lastRoundImageCount; }
        /** @brief 지난 그리기에서 3D 로 렌더한 그림(머티리얼 · 메시 · 프리팹)으로 그린 타일 수입니다(감시 값 `Editor.ThumbnailRenderedImageCount`). */
        uint32 getRenderedImageCount() const { return _lastRenderedImageCount; }
        /** @brief 지난 그리기에서 원본 아래에 보인 하위 에셋(임포트 산출물) 수입니다(감시 값 `Editor.ContentVisibleSubAssetCount`). */
        uint32 getVisibleSubAssetCount() const { return _model.getVisibleSubAssetCount(); }
        /** @brief 원본 @p sourceAbs 의 하위 에셋을 펼치거나 접습니다(타일 · 줄의 화살표와 같다). */
        void toggleSubAssets( const AbsolutePath& sourceAbs ) { _model.toggleSubAssets( sourceAbs ); }
        /** @brief 저장 검색 수입니다(로컬 · 공유 합 — 감시 값 `Editor.ContentSavedSearchCount`). */
        uint32 getSavedSearchCount() const { return static_cast<uint32>( _collections.getSavedSearches().size() ); }
        /** @brief 펼친 컬렉션의 에셋 수입니다. 펼친 컬렉션이 없으면 -1 입니다(감시 값 `Editor.ContentCollectionItemCount`). */
        int32 getActiveCollectionItemCount() const;

    protected:
        /** @brief 소스 트리, 브레드크럼, 애셋 타일/리스트를 그립니다. */
        void drawContent() override;

        /** @brief 탭이 가려지거나 창이 접혀 내용을 그리지 않는 프레임입니다. 색인을 기다리지 않게 표시합니다. */
        void onPanelCollapsed() override;

        /** @brief 패널을 닫았습니다. 색인을 기다리지 않게 표시합니다. */
        void onPanelClosed() override;

    private:
        // ------------------------------------------------------------------------------
        // 2) 필터, 뷰 모드, 항목
        // ------------------------------------------------------------------------------
        /** @brief 애셋 뷰의 레이아웃입니다. */
        ENUM()
        enum class ViewMode : int32
        {
            Tiles = 0,
            List,
        };

        using AssetEntry = ContentBrowserViewModel::AssetEntry;

        // ------------------------------------------------------------------------------
        // 3) 패널 그리기: 툴바, 소스 트리, 타일과 리스트
        // ------------------------------------------------------------------------------
        /** @brief 검색, 필터, 뷰 모드 툴바를 그립니다. */
        void drawToolbar();
        /** @brief 툴바의 이동 단추(뒤로 · 앞으로), 추가 메뉴, 검색창입니다. */
        void drawNavigationControls();
        /** @brief 툴바의 형식 필터, 타일 · 목록 전환, 타일 크기입니다. */
        void drawViewControls();
        /** @brief 툴바의 가져오기, 새로 고침, 모든 팩 보기입니다. */
        void drawFileControls();
        /** @brief 왼쪽 루트와 폴더 트리를 그립니다. */
        void drawSourcesSection();
        /** @brief 폴더 트리 노드 하나를 재귀로 그립니다. */
        void drawFolderTreeNode( const AbsolutePath& folderPath, string_view label, int32 depth );
        /** @brief 오른쪽 애셋 타일 또는 리스트를 그립니다. */
        void drawAssetView();
        /**
         * @brief OS 파일 끌어 놓기(`EditorFileDrop`)를 받습니다 — 끄는 동안 에셋 영역 위면 놓을 자리를 보이고(R11), 놓으면 그 아래 폴더(없으면 지금 폴더)로 임포트한다.
         * @details 놓은 자리가 이 창 밖이면 꺼내지 않는다(다른 받는 쪽 몫 — 받는 쪽이 없으면 `EditorFileDrop` 이 다음 놓기 때 버렸다고 알린다).
         */
        void handleOSFileDrop();
        /** @brief 직전 항목(폴더 타일 · 줄)을 OS 파일 놓기 대상으로 적습니다. */
        void recordFolderDropRect( const AssetEntry& entry );
        /** @brief 현재 폴더의 브레드크럼 경로를 그립니다. */
        void drawBreadcrumbs();
        /** @brief 빈 폴더의 다음 행동입니다 — 무엇을 할 수 있는지 한 줄과 Import 단추. 임포트할 폴더를 골랐고 목록을 다 읽었을 때만 그린다. */
        void drawEmptyFolder();
        /** @brief 보이는 항목의 타일 그리드를 그립니다. */
        void drawTilesView( const vector<const AssetEntry*>& listVisible );
        /** @brief 보이는 항목의 리스트 행을 그립니다. */
        void drawListView( const vector<const AssetEntry*>& listVisible );
        /** @brief 원본 항목이면 하위 에셋 펼침 화살표를 그리고 같은 줄로 잇습니다. 쓴 폭을 돌려줍니다(원본이 아니면 0). */
        float32 drawSubAssetToggle( const AssetEntry& entry );
        /** @brief 애셋 항목을 우클릭했을 때의 컨텍스트 메뉴를 그립니다. */
        void drawAssetContextMenu( const AssetEntry& entry );
        /**
         * @brief 방금 그린 항목(타일 · 줄)의 상호작용입니다: 누르면 고르기, 두 번 누르면 열기, 자동화 표지, 맥락 메뉴, 끌기 원본, 폴더면 놓을 자리.
         * @param dragItemID 타일은 그룹 안 단추라 끌기 원본의 항목 id 가 없을 수 있다(`Optional`).
         */
        void handleEntryInteraction( const AssetEntry& entry, bool bPressed, Requirement dragItemID );
        /** @brief 에셋 명령이 쌓은 창 요청(`ContentBrowserViewModel::takeViewRequest`)을 엽니다 — 이름 칸 · 지우기 확인 · 참조 결과 창. */
        void applyViewRequests();
        /** @brief 삭제 확인 모달을 그립니다. `requestDeleteAsset` 이 이 모달을 엽니다. */
        void drawDeleteConfirmModal();
        /** @brief 끌어 놓은 옮기기의 확인 모달입니다 — 옮길 파일 수 · 고칠 참조 · 바깥 도메인 · 고칠 수 없는 참조를 보이고 확인을 받는다. */
        void drawMoveConfirmModal();
        /** @brief 왼쪽의 저장 검색 · 컬렉션 구역입니다. 저장 검색을 누르면 검색 글 · 종류 필터를 다시 걸고, 컬렉션을 누르면 오른쪽에 펼친다. 컬렉션에 에셋을 놓으면 더한다. */
        void drawCollectionsSection();
        /** @brief 펼친 컬렉션의 에셋 줄입니다(폴더와 상관없다). 두 번 누르면 열고, Remove 는 컬렉션에서만 뺀다. */
        void drawCollectionView( const ContentBrowserCollection& collection );
        /** @brief 저장 검색 · 새 컬렉션 이름 창입니다(이름 · 공유 여부). */
        void drawCollectionNamePopups();
        /** @brief 바뀐 범위의 파일을 씁니다. */
        void saveCollections( bool bShared );
        /** @brief 참조 찾기 결과 창을 그립니다. `showReferences` 가 이 창을 엽니다. */
        void drawReferenceResults();
        /** @brief 툴바 Add 팝업을 그립니다. 새 폴더, 머티리얼, 씬, 프리팹을 만들 수 있습니다. */
        void drawAddMenu();
        /** @brief 이름을 바꾸는 중인 항목의 입력란을 그립니다. Enter 를 누르거나 다른 곳을 클릭하면 확정하고, Escape 를 누르면 취소합니다. */
        void drawRenameField( float32 width );
        /** @brief 바로 앞 위젯을 에셋 드롭 대상으로 만듭니다. 에셋을 놓으면 @p folderAbs 로 옮깁니다. */
        void acceptMoveDrop( const AbsolutePath& folderAbs );
        /** @brief 애셋 항목의 썸네일이나 아이콘을 그립니다. */
        void drawAssetThumbnail( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition,
                                 const AssetEntry& entry );
        /** @brief 항목의 이미지 미리보기 경로입니다. 종류 동작이 지은 값을 캐시에서 돌려주고(없는 종류 · 미리보기 없음은 빈 문자열), 캐시는 종류 등록이 바뀌면 비웁니다. */
        const string& getOrCreatePreviewPath( const IEditorAssetTypeActions& actions, const AssetEntry& entry );

        /** @brief 폴더 카드 아이콘을 그립니다. */
        void drawFolderThumbnail( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition );
        /** @brief 잠긴 파일이나 읽기 전용 파일이면 타일 오른쪽 위에 자물쇠를 그립니다. 이유는 항목 툴팁(`drawEntryTooltip`)이 보인다. */
        static void drawSourceControlBadge( ImDrawList* pDrawList, const float2& topRight, const AssetEntry& entry );
        /**
         * @brief 직전 항목(타일 · 줄) 위에 포인터가 머물면 그 에셋의 카드를 툴팁으로 보입니다 — 큰 미리보기 이미지(있는 종류만), 이름, 종류(아이콘 · 종류 색), 에셋 id, 버전 관리 표지의 이유.
         * @details 언리얼 콘텐츠 브라우저의 에셋 툴팁 · Godot 파일 독의 미리보기 자리다. 타일의 잘린 이름과 작은 그림을 다시 보려고 에셋을 열지 않는다. 끄는 동안은 띄우지 않는다.
         */
        void drawEntryTooltip( const AssetEntry& entry );

    private:
        ContentBrowserViewModel      _model; /**< 루트 · 목록 · 이력 · 선택 · 파일 관리 · 참조 역색인 · 종류 필터 */
        EditorThumbnailCache         _thumbnailCache;
        EditorRenderedThumbnailCache _renderedThumbnailCache; /**< 머티리얼 · 메시 · 프리팹을 렌더한 그림 */
        /** @brief 항목 상대 경로 → 그 종류의 이미지 미리보기 경로(`IEditorAssetTypeActions::findImagePreviewPath`). 카드마다 프레임마다 경로 문자열을 짓지 않게 한다. 종류 등록 세대나 색인 번호(`ContentBrowserViewModel::getPreviewSourceRevision`)가 바뀌면 비운다. */
        unordered_map<string, string>           _mapPreviewPath;
        fixed_string<constant::buffer::kMax128> _searchBuffer;
        string                                  _renameBuffer;          ///< 칸을 떠나기만 해도 확정하므로 이름 전체를 담는다(길이 상한 없음)
        uint64                                  _previewSourceRevision; /**< `_mapPreviewPath` 를 채운 때의 `ContentBrowserViewModel::getPreviewSourceRevision` */
        float32                                 _tileSize;
        uint32                                  _previewPathGeneration;  /**< `_mapPreviewPath` 를 채운 종류 등록의 세대 */
        uint32                                  _fallbackGlyphCount;     /**< 이번 그리기에서 종류 아이콘으로 그린 타일 수 */
        uint32                                  _lastFallbackGlyphCount; /**< 지난 그리기의 값. 감시 값이 읽는다 */
        uint32                                  _roundImageCount;        /**< 이번 그리기에서 공 모양 이미지로 그린 타일 수 */
        uint32                                  _lastRoundImageCount;    /**< 지난 그리기의 값. 감시 값이 읽는다 */
        uint32                                  _renderedImageCount;     /**< 이번 그리기에서 3D 로 렌더한 그림으로 그린 타일 수 */
        uint32                                  _lastRenderedImageCount; /**< 지난 그리기의 값. 감시 값이 읽는다 */
        ViewMode                                _viewMode;
        EditorDeferredPopup                     _openDeleteConfirm;           /**< 다음 그리기에서 삭제 확인 모달을 연다. 우클릭 메뉴 안에서는 창 단위 팝업을 열 수 없기 때문이다 */
        EditorDeferredPopup                     _openReferenceResults;        /**< 다음 그리기에서 참조 결과 창을 연다 */
        EditorDeferredPopup                     _openMoveConfirm;             /**< 다음 그리기에서 옮기기 확인 모달을 연다(끌어 놓기 대상 위에서는 창 단위 팝업을 열 수 없다) */
        EditorDeferredPopup                     _openSaveSearch;              /**< 다음 그리기에서 저장 검색 이름 창을 연다 */
        EditorDeferredPopup                     _openNewCollection;           /**< 다음 그리기에서 새 컬렉션 이름 창을 연다 */
        uint8                                   _bFocusRenameInput       : 1; /**< 다음 그리기에서 이름 입력란에 포커스를 준다 */
        uint8                                   _bContentVisible         : 1; /**< 마지막 그리기에서 내용을 그렸다(가려진 탭 · 접힌 창 · 닫힌 패널이 아니다) */
        uint8                                   _bCollectionsLoaded      : 1; /**< 저장 검색 · 컬렉션 파일을 읽었다(첫 그리기) */
        uint8                                   _bActiveCollectionShared : 1; /**< 보고 있는 컬렉션이 공유 범위다 */
        uint8                                   _bNewEntryShared         : 1; /**< 이름 창에서 공유 범위를 골랐다(`Config/Editor` 의 프로젝트 파일) */
        [[maybe_unused]] uint8                  _reservedFlags2          : 3;
        ContentBrowserCollectionStore           _collections;          /**< 저장 검색 · 컬렉션(로컬 · 공유) */
        string                                  _activeCollectionName; /**< 오른쪽에 펼친 컬렉션. 비었으면 폴더 보기다 */
        string                                  _collectionNameBuffer; /**< 저장 검색 · 새 컬렉션 이름 입력 */
        string                                  _syncedAssetID;        /**< 메인 씬에서 고른 오브젝트의 애셋(선택 동기화 채널의 메인 씬 칸) — 타일에 테두리로 보인다. 미리보기 창의 선택은 따르지 않는다 */
        vector<ContentBrowserFolderDropRect>    _listFolderDropRect;   /**< 이번 프레임의 폴더 타일 · 줄 사각형(OS 파일 놓기 대상) */
        float2                                  _assetViewMin;         /**< 이번 프레임의 에셋 영역(OS 파일 놓기를 받는 곳) */
        float2                                  _assetViewMax;
    };
} // namespace sw::editor
