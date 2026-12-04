#include "pch.h"

#include "Editor/Panels/ContentBrowser/ContentBrowserPanel.h"

#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorFileDrop.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Input/Model/EditorInputActionNames.h"
#include "Editor/Common/SourceControl/EditorSourceControlSubsystem.h"
#include "Editor/Common/Widgets/EditorVirtualList.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Common/Workspace/Asset/IEditorAssetTypeActions.h"
#include "Editor/Common/Workspace/EditorDragPayload.h"
#include "Editor/Panels/ContentBrowser/Model/ContentBrowserFavorite.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_editorWatchAsset, "", "감시 값 Editor.ReferenceCount 가 볼 에셋 id (시나리오용)" );

    namespace
    {
        struct ContentBrowserPanelInternal
        {
            static constexpr Color kThumbnailBg{ Color::fromBytes( 22, 24, 30, 255 ) };
            static constexpr Color kThumbnailBorder{ Color::fromBytes( 50, 55, 65, 200 ) };
            /** @brief OS 파일 놓기 미리보기 테두리 두께(96 DPI 픽셀) — 계층의 놓을 위치 표시와 같다. */
            static constexpr float32 kDropOutlineThickness = 2.0f;
            static constexpr Color   kFolderCardBorder{ Color::fromBytes( 40, 48, 62, 160 ) };
            static constexpr Color   kFolderPocketBorder{ Color::fromBytes( 15, 25, 45, 120 ) };
            static constexpr Color   kLockBadgeLocked{ Color::fromBytes( 255, 160, 40, 255 ) };
            static constexpr Color   kLockBadgeReadOnly{ Color::fromBytes( 170, 170, 170, 255 ) };

            /** @brief 타일 이름의 줄 수입니다. 넘치면 마지막 줄을 말줄임표로 줄입니다(`EditorWidgets::drawClampedLabel`). */
            static constexpr uint32 kTileLabelLineCount = 2;

            /** @brief 삭제 확인 모달의 팝업 이름입니다. OpenPopup 과 BeginPopupModal 이 같은 문자열을 써야 합니다. */
            static constexpr const utf8* kDeleteConfirmPopupName = "Delete Asset##ConfirmDeleteAsset";
            /** @brief 옮기기 확인 모달의 팝업 이름입니다. */
            static constexpr const utf8* kMoveConfirmPopupName = "Move Assets##ConfirmMoveAssets";

            /** @brief 참조 삭제 경고 문구와 참조 조회 ID 문구의 색입니다. */
            static constexpr Color kReferrerWarningText{ 1.0f, 0.7f, 0.25f, 1.0f };
            static constexpr Color kReferenceQueryText{ 0.55f, 0.8f, 1.0f, 1.0f };

            static ImVec4 colorForAsset( string_view path, bool bIsFolder = false )
            {
                return EditorColorUtil::toImVec4( EditorThemeUtil::getAssetColorForPath( path, bIsFolder ) );
            }

            static const utf8* typeLabel( string_view path, bool bIsFolder )
            {
                if ( bIsFolder )
                    return "Folder";
                const EditorAssetTypeRegistration* pInfo = EditorAssetTypeRegistry::findKindInfoForPath( path );
                return pInfo != nullptr ? pInfo->_pBrowserLabel : "File";
            }

            /** @brief 참조 찾기 결과 창의 팝업 이름입니다. */
            static constexpr const utf8* kReferenceResultsPopupName = "References##ContentBrowserReferences";
            /** @brief 이미지 썸네일이 없는 종류의 아이콘 크기입니다. 썸네일 짧은 변에 대한 비율입니다. */
            static constexpr float32 kFallbackGlyphSizeRatio = 0.5f;
            /** @brief 참조 결과 테이블이 스크롤 없이 보이는 최대 행 수입니다. */
            static constexpr size_t kReferenceVisibleRowCount = 12;

            [[nodiscard]] static bool readGameRootCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ContentBrowserPanel* pPanel = EditorPanelRegistrySubsystem::findPanelInEditorScope<ContentBrowserPanel>();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getGameRootCount() );
                return true;
            }

            /** @brief 감시 값 `Editor.ReferenceIndexReady` — 색인은 에디터 전역(`AssetHotReloadSubsystem`)이라 패널이 닫혀 있어도 값을 낸다. 에디터 범위가 없으면 값이 없다. */
            [[nodiscard]] static bool readReferenceIndexReady( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                bool bCurrent = false;
                if ( ContentBrowserViewModel::readReferenceIndexCurrent( bCurrent ) == false )
                    return false;
                outValue = bCurrent ? 1.0 : 0.0;
                return true;
            }

            /**
             * @brief 시계 잡기 조건 — 콘텐츠 브라우저의 내용이 보이는데 참조 역색인이 마지막 `Content/` 변경을 아직 반영하지 않았으면 참입니다.
             * @details 스캔은 수 초(Debug 는 수십 초)가 걸린다. 시계가 그동안 가면 고정 프레임의 단언과 이름 바꾸기가 스캔 전의 색인(시나리오의 `<Scratch>` 복사 전 트리)을 쓴다.
             *          언리얼 자동화가 에셋 레지스트리의 스캔이 끝나기를 기다리는 것과 같다.
             */
            static AutomationReadiness readReferenceIndexReadiness()
            {
                const ContentBrowserPanel* pPanel = EditorPanelRegistrySubsystem::findPanelInEditorScope<ContentBrowserPanel>();
                if ( pPanel == nullptr )
                    return AutomationReadiness::notApplicable();
                return pPanel->isWaitingForReferenceIndex() ? AutomationReadiness::waiting( 0, "the reference index has not caught up with the last Content/ change" ) : AutomationReadiness::ready();
            }

            [[nodiscard]] static bool readThumbnailCacheCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ContentBrowserPanel* pPanel = EditorPanelRegistrySubsystem::findPanelInEditorScope<ContentBrowserPanel>();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getThumbnailCacheCount() );
                return true;
            }

            [[nodiscard]] static bool readFallbackGlyphCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ContentBrowserPanel* pPanel = EditorPanelRegistrySubsystem::findPanelInEditorScope<ContentBrowserPanel>();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getFallbackGlyphCount() );
                return true;
            }

            /** @brief `-gv_editorWatchAsset` 을 참조하는 텍스트 에셋 파일 수입니다. 역색인이 마지막 변경을 반영하지 않았으면(스캔 중 · 아직 없음 · 패널이 가려짐) 낡은 값 대신 값을 내지 않습니다. */
            [[nodiscard]] static bool readReferenceCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ContentBrowserPanel* pPanel = EditorPanelRegistrySubsystem::findPanelInEditorScope<ContentBrowserPanel>();
                if ( pPanel == nullptr || pPanel->isReferenceIndexCurrent() == false )
                    return false;
                outValue = static_cast<float64>( pPanel->getReferenceIndex().countReferrerFiles( gv_editorWatchAsset.get() ) );
                return true;
            }

            [[nodiscard]] static bool readReferenceResultCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ContentBrowserPanel* pPanel = EditorPanelRegistrySubsystem::findPanelInEditorScope<ContentBrowserPanel>();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getReferenceResultCount() );
                return true;
            }

            static ContentBrowserPanel* findWritablePanel()
            {
                return EditorPanelRegistrySubsystem::findPanelInEditorScope<ContentBrowserPanel>();
            }

            /** @brief 에셋 페이로드 id 의 디스크 자리(절대 경로)입니다. 모르는 id 이거나 디스크에 없으면 빈 경로입니다. */
            static AbsolutePath findAssetDiskPath( uint64 payloadID )
            {
                string assetID;
                if ( EditorDragPayload::findAssetID( payloadID, assetID ) == false )
                    return {};
                return ContentBrowserViewModel::findAssetFile( assetID );
            }

            [[nodiscard]] static bool readSavedSearchCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ContentBrowserPanel* pPanel = EditorPanelRegistrySubsystem::findPanelInEditorScope<ContentBrowserPanel>();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getSavedSearchCount() );
                return true;
            }

            /** @brief 펼친 컬렉션의 에셋 수입니다. 펼친 컬렉션이 없으면 -1 입니다. */
            [[nodiscard]] static bool readCollectionItemCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ContentBrowserPanel* pPanel = EditorPanelRegistrySubsystem::findPanelInEditorScope<ContentBrowserPanel>();
                if ( pPanel == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanel->getActiveCollectionItemCount() );
                return true;
            }

            /** @brief 선택 밖 항목에서 메뉴를 열면 그 항목만 고릅니다(R2). */
            static void selectOnlyAsset( uint64 assetID )
            {
                ContentBrowserPanel* pPanel = findWritablePanel();
                const AbsolutePath   path   = findAssetDiskPath( assetID );
                if ( pPanel != nullptr && path.empty() == false )
                    pPanel->selectAssetPath( path );
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    SW_EDITOR_PANEL( ContentBrowserPanel, ContentBrowserPanel::kPanelID, EditorPanelCategory::Core, 600 );
    SW_AUTOMATION_WATCH( editorContentGameRootCount, "Editor.ContentGameRootCount", "Game pack roots the Content Browser lists (1 = active pack only)",
                         &ContentBrowserPanelInternal::readGameRootCount, Simulation );
    // 활동 수 없음: 역색인 스캔은 워커 잡 하나(`EditorAssetIndexScanJob`)가 다 읽은 색인을 끝에 넘긴다 — 읽은 파일 수(`getScannedFileCount`)도 그때에야 보인다.
    SW_AUTOMATION_WALL_WATCH( editorReferenceIndexReady, "Editor.ReferenceIndexReady",
                              "1 when the editor reference index reflects the last Content/ change the editor saw (built, no scan in flight)",
                              &ContentBrowserPanelInternal::readReferenceIndexReady, nullptr, Simulation );
    SW_AUTOMATION_CLOCK_HOLDER( contentBrowserReferenceIndex, "ContentBrowserReferenceIndex", &ContentBrowserPanelInternal::readReferenceIndexReadiness );
    SW_AUTOMATION_WATCH( editorReferenceResultCount, "Editor.ReferenceResultCount", "Rows of the last Find References or Show Dependencies query",
                         &ContentBrowserPanelInternal::readReferenceResultCount, Simulation );
    SW_AUTOMATION_WATCH( editorThumbnailCacheCount, "Editor.ThumbnailCacheCount", "Texture thumbnails the Content Browser holds as ImGui textures",
                         &ContentBrowserPanelInternal::readThumbnailCacheCount, Render );
    SW_AUTOMATION_WATCH( editorThumbnailFallbackGlyphCount, "Editor.ThumbnailFallbackGlyphCount",
                         "Content Browser tiles drawn last frame with the kind icon (kinds without a drawn thumbnail)", &ContentBrowserPanelInternal::readFallbackGlyphCount, Render );
    SW_AUTOMATION_WATCH( editorContentSavedSearchCount, "Editor.ContentSavedSearchCount", "Content Browser saved searches (local and shared)",
                         &ContentBrowserPanelInternal::readSavedSearchCount, Simulation );
    SW_AUTOMATION_WATCH( editorContentCollectionItemCount, "Editor.ContentCollectionItemCount", "Assets of the collection the Content Browser shows (-1 when it shows a folder)",
                         &ContentBrowserPanelInternal::readCollectionItemCount, Simulation );
    SW_AUTOMATION_WATCH( editorReferenceCount, "Editor.ReferenceCount", "Text assets that name gv_editorWatchAsset (the reference index)",
                         &ContentBrowserPanelInternal::readReferenceCount, Simulation );

    void ContentBrowserPanel::drawAssetThumbnail( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition,
                                                  const AssetEntry& entry )
    {
        if ( pDrawList == nullptr )
            return;

        const ImVec2 minVector{ minPosition._x, minPosition._y };
        const ImVec2 maxVector{ maxPosition._x, maxPosition._y };

        // 카드 썸네일 배경
        pDrawList->AddRectFilled( minVector, maxVector, EditorColorUtil::toImU32( ContentBrowserPanelInternal::kThumbnailBg ), 4.0f );

        const utf8* pPath = entry._absolutePath.empty() ? entry._name.c_str() : entry._absolutePath.c_str();
        if ( entry._bIsFolder )
        {
            drawFolderThumbnail( pDrawList, minPosition, maxPosition );
        }
        else
        {
            // 종류별 그림은 그 종류의 동작(`IEditorAssetTypeActions`)이 그린다. 이미지 미리보기가 있는 종류(텍스처)는 썸네일 캐시의 이미지가 우선한다.
            // 둘 다 없으면 종류 아이콘을 종류 색으로 가운데에 그린다.
            const IEditorAssetTypeActions* pActions = EditorAssetTypeRegistry::findActionsForPath( pPath );
            bool                           bDrawn   = false;
            if ( pActions != nullptr && pActions->hasImagePreview() )
            {
                const string previewPath = pActions->findImagePreviewPath( entry._relativePath );
                void*        pTextureID  = previewPath.empty() ? nullptr : _thumbnailCache.findTexture( previewPath );
                if ( pTextureID != nullptr )
                {
                    // 정사각형으로 가운데에 그린다. 썸네일 영역은 가로가 길다. 텍스처 비율은 보지 않으며, 정사각형이 아니면 늘어난 채 보인다.
                    const float32 side    = MathUtil::min( maxPosition._x - minPosition._x, maxPosition._y - minPosition._y );
                    const float32 centerX = ( minPosition._x + maxPosition._x ) * 0.5f;
                    const float32 centerY = ( minPosition._y + maxPosition._y ) * 0.5f;
                    pDrawList->AddImage( reinterpret_cast<ImTextureID>( pTextureID ), ImVec2( centerX - side * 0.5f, centerY - side * 0.5f ),
                                         ImVec2( centerX + side * 0.5f, centerY + side * 0.5f ) );
                    bDrawn = true;
                }
            }
            if ( bDrawn == false && pActions != nullptr )
                bDrawn = pActions->drawThumbnail( pDrawList, minPosition, maxPosition );
            if ( bDrawn == false )
            {
                EditorThemeUtil::drawCenteredGlyph( pDrawList, minPosition, maxPosition, EditorThemeUtil::getAssetIconForPath( entry._name ),
                                                    EditorThemeUtil::getAssetColorForPath( entry._name ), ContentBrowserPanelInternal::kFallbackGlyphSizeRatio );
                ++_fallbackGlyphCount;
            }
        }

        // 안쪽 테두리
        pDrawList->AddRect( minVector, maxVector, EditorColorUtil::toImU32( ContentBrowserPanelInternal::kThumbnailBorder ), 4.0f );
    }

    void ContentBrowserPanel::drawFolderThumbnail( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition )
    {
        const ImVec2  minVector{ minPosition._x, minPosition._y };
        const ImVec2  maxVector{ maxPosition._x, maxPosition._y };
        const float32 w = maxPosition._x - minPosition._x;
        const float32 h = maxPosition._y - minPosition._y;

        const Color folderColor = EditorThemeUtil::getFolderColor();

        // 카드의 옅은 테두리
        pDrawList->AddRect( minVector, maxVector, EditorColorUtil::toImU32( ContentBrowserPanelInternal::kFolderCardBorder ), 4.0f );

        // UE5 스타일의 겹친 폴더 아이콘
        // 1) 뒤쪽 탭과 뒤판(짙은 슬레이트)
        const uint32 colorBack = IM_COL32(
            static_cast<int32>( folderColor._r * 110 + 15 ),
            static_cast<int32>( folderColor._g * 125 + 20 ),
            static_cast<int32>( folderColor._b * 165 + 30 ),
            255 );
        // 2) 앞주머니(테마 액센트)
        const uint32 colorFront = IM_COL32(
            static_cast<int32>( folderColor._r * 190 + 20 ),
            static_cast<int32>( folderColor._g * 205 + 25 ),
            static_cast<int32>( folderColor._b * 235 + 20 ),
            255 );
        // 3) 앞주머니 윗면 하이라이트
        const uint32 colorPocketHighlight = IM_COL32(
            static_cast<int32>( folderColor._r * 255 ),
            static_cast<int32>( folderColor._g * 255 ),
            static_cast<int32>( folderColor._b * 255 ),
            220 );

        const float32 fLeft   = minPosition._x + w * 0.18f;
        const float32 fRight  = minPosition._x + w * 0.82f;
        const float32 fTabR   = minPosition._x + w * 0.48f;
        const float32 fTabTop = minPosition._y + h * 0.20f;
        const float32 fTop    = minPosition._y + h * 0.28f;
        const float32 fPktTop = minPosition._y + h * 0.38f;
        const float32 fBottom = minPosition._y + h * 0.78f;

        // 뒤쪽 탭
        pDrawList->AddRectFilled( ImVec2( fLeft, fTabTop ), ImVec2( fTabR, fTop + 2.0f ), colorBack, 3.0f );
        // 뒤판
        pDrawList->AddRectFilled( ImVec2( fLeft, fTop ), ImVec2( fRight, fBottom ), colorBack, 3.0f );

        // 앞주머니
        pDrawList->AddRectFilled( ImVec2( fLeft, fPktTop ), ImVec2( fRight, fBottom ), colorFront, 3.0f );
        // 앞주머니 윗면 하이라이트
        pDrawList->AddLine( ImVec2( fLeft + 2.0f, fPktTop + 1.0f ), ImVec2( fRight - 2.0f, fPktTop + 1.0f ), colorPocketHighlight, 1.5f );
        // 테두리
        pDrawList->AddRect( ImVec2( fLeft, fPktTop ), ImVec2( fRight, fBottom ), EditorColorUtil::toImU32( ContentBrowserPanelInternal::kFolderPocketBorder ), 3.0f );
    }

    void ContentBrowserPanel::drawSourceControlBadge( ImDrawList* pDrawList, const float2& topRight, const AssetEntry& entry )
    {
        const string statusText = ContentBrowserViewModel::describeSourceControlStatus( entry );
        if ( statusText.empty() )
            return;
        // 잠금은 누가 걸었든 주황 자물쇠로, 읽기 전용(잠그기 전)은 회색 자물쇠로 그린다. 바로 아래 버튼의 툴팁이 이유를 설명한다.
        const bool   bLocked  = ContentBrowserViewModel::isLocked( entry );
        const ImU32  color    = bLocked ? EditorColorUtil::toImU32( ContentBrowserPanelInternal::kLockBadgeLocked ) : EditorColorUtil::toImU32( ContentBrowserPanelInternal::kLockBadgeReadOnly );
        const ImVec2 textSize = ImGui::CalcTextSize( SW_EDITOR_ICON( "Lock" ) );
        pDrawList->AddText( ImVec2( topRight._x - textSize.x, topRight._y ), color, SW_EDITOR_ICON( "Lock" ) );
        EditorWidgets::drawTooltip( statusText.c_str() );
    }

    void ContentBrowserPanel::drawAssetContextMenu( const AssetEntry& entry )
    {
        // 항목은 `asset.*` 명령이다(이 파일의 등록 줄). 대상 id 는 에셋 id 의 에셋 페이로드 id 다(끌기와 같은 한 형식).
        EditorContextMenuSubject subject{};
        subject._pPopupID  = "AssetCtx";
        subject._kind      = EditorCommandTargetKind::Asset;
        subject._hoveredID = EditorDragPayload::registerAssetID( entry._relativePath );
        if ( _model.getSelectedAssetPath().empty() == false )
            subject._listSelectedID.push_back( EditorDragPayload::registerAssetID( EditorPaths::getAssetPaths().toAssetID( _model.getSelectedAssetPath() ) ) );
        subject._selectOnly = &ContentBrowserPanelInternal::selectOnlyAsset;
        (void)EditorInputGUI::drawContextMenu( subject ); // 열렸는지는 쓰지 않는다
    }

    ContentBrowserPanel::ContentBrowserPanel() noexcept
        : _model{}
        , _listVisibleEntry{}
        , _thumbnailCache{}
        , _searchBuffer{}
        , _renameBuffer{}
        , _tileSize{ 96.0f }
        , _fallbackGlyphCount{ 0 }
        , _lastFallbackGlyphCount{ 0 }
        , _viewMode{ ViewMode::Tiles }
        , _bOpenDeleteConfirm{ SW_FALSE }
        , _bOpenReferenceResults{ SW_FALSE }
        , _bFocusRenameInput{ SW_FALSE }
        , _bContentVisible{ SW_FALSE }
        , _bOpenMoveConfirm{ SW_FALSE }
        , _bCollectionsLoaded{ SW_FALSE }
        , _bOpenSaveSearch{ SW_FALSE }
        , _bOpenNewCollection{ SW_FALSE }
        , _bActiveCollectionShared{ SW_FALSE }
        , _bNewEntryShared{ SW_FALSE }
        , _reservedFlags2{ 0 }
        , _collections{}
        , _activeCollectionName{}
        , _collectionNameBuffer{}
        , _syncedAssetID{}
        , _listFolderDropRect{}
        , _assetViewMin{}
        , _assetViewMax{}
    {
    }

    int32 ContentBrowserPanel::getActiveCollectionItemCount() const
    {
        const ContentBrowserCollection* pCollection = _activeCollectionName.empty() ? nullptr : _collections.findCollection( _activeCollectionName, _bActiveCollectionShared == SW_TRUE );
        return pCollection != nullptr ? static_cast<int32>( pCollection->getAssetCount() ) : -1;
    }

    void ContentBrowserPanel::saveCollections( bool bShared )
    {
        (void)_collections.saveFile( bShared ? ContentBrowserCollectionStore::getSharedFilePath() : ContentBrowserCollectionStore::getLocalFilePath(), bShared ); // 실패는 saveFile 이 알린다
    }

    void ContentBrowserPanel::drawCollectionsSection()
    {
        if ( _bCollectionsLoaded == SW_FALSE )
        {
            _collections.loadFiles( ContentBrowserCollectionStore::getLocalFilePath(), ContentBrowserCollectionStore::getSharedFilePath() );
            _bCollectionsLoaded = SW_TRUE;
        }
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EditorContentBrowser", "Collections" ) );

        // 저장 검색 — 누르면 검색 글과 종류 필터를 다시 건다(하위 폴더까지 찾는다)
        const ContentBrowserSavedSearch* pApplySearch = nullptr;
        for ( const ContentBrowserSavedSearch& search : _collections.getSavedSearches() )
        {
            fixed_string<constant::buffer::kMax256> label;
            formatstring( label.data(), label.capacity(), "%#  %#%#", SW_EDITOR_ICON( "Filter" ), search._name, search._bShared ? "  (shared)" : "" );
            if ( EditorWidgets::drawSelectable( { label.c_str() } ) )
                pApplySearch = &search;
            EditorWidgets::drawTooltip( search._searchText.c_str() );
            EditorAutomationMarks::recordFormat( "contentBrowser.savedSearch.%#", search._name );
        }
        if ( pApplySearch != nullptr )
        {
            _searchBuffer.assign( pApplySearch->_searchText.c_str() );
            ContentBrowserTypeFilter&               typeFilter = _model.getTypeFilter();
            const vector<EditorAssetBrowserFilter>& listFilter = typeFilter.getFilters();
            for ( uint32 filterIndex = 0; filterIndex < static_cast<uint32>( listFilter.size() ); ++filterIndex )
            {
                if ( pApplySearch->_typeFilterLabel.empty() ? filterIndex == 0 : pApplySearch->_typeFilterLabel == listFilter[filterIndex]._pLabel )
                    typeFilter.select( filterIndex );
            }
            _activeCollectionName.clear();
        }

        // 컬렉션 — 누르면 오른쪽에 펼치고, 에셋을 놓으면 더한다(파일은 옮기지 않는다)
        string           addTargetName;
        bool             bAddTargetShared = false;
        EditorDropResult drop{};
        for ( const ContentBrowserCollection& collection : _collections.getCollections() )
        {
            const bool                               bActive = collection.getName() == _activeCollectionName && collection.isShared() == ( _bActiveCollectionShared == SW_TRUE );
            StringBuilder<constant::buffer::kMax256> labelBuilder;
            labelBuilder.appendFormat( "%#  %# (%#)%#", SW_EDITOR_ICON( "Bookmark" ), collection.getName(), collection.getAssetCount(), collection.isShared() ? "  shared" : "" );
            const string label{ labelBuilder.view() };
            if ( EditorWidgets::drawSelectable( { label.c_str(), bActive } ) )
            {
                _activeCollectionName    = collection.getName();
                _bActiveCollectionShared = collection.isShared() ? SW_TRUE : SW_FALSE;
            }
            EditorAutomationMarks::recordFormat( "contentBrowser.collection.%#", collection.getName() );
            if ( addTargetName.empty() && EditorInputGUI::acceptDrop( EditorDropTargetDesc{ EditorPayloadKindSet{ EditorPayloadKind::Asset } }, drop ) )
            {
                addTargetName    = collection.getName();
                bAddTargetShared = collection.isShared();
            }
        }
        if ( addTargetName.empty() == false && _collections.addToCollection( addTargetName, bAddTargetShared, drop._name ) )
            saveCollections( bAddTargetShared );

        if ( _collections.getSavedSearches().empty() && _collections.getCollections().empty() )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorContentBrowser", "NoCollections" ) );

        const bool bSearchActive = EditorListFilter{ _searchBuffer.c_str() }.isActive();
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bSearchActive == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdButton", "SaveSearch" ) } ) )
            {
                _collectionNameBuffer = _searchBuffer.c_str();
                _bNewEntryShared      = SW_FALSE;
                _bOpenSaveSearch      = SW_TRUE;
            }
        }
        EditorAutomationMarks::record( "contentBrowser.saveSearch" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "SaveSearchTooltip" ) );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdButton", "NewCollection" ) } ) )
        {
            _collectionNameBuffer.clear();
            _bNewEntryShared    = SW_FALSE;
            _bOpenNewCollection = SW_TRUE;
        }
        EditorAutomationMarks::record( "contentBrowser.newCollection" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "NewCollectionTooltip" ) );
        ImGui::Separator();
    }

    void ContentBrowserPanel::drawCollectionNamePopups()
    {
        constexpr const utf8* kSaveSearchPopup    = "Save Search##cb_saveSearch";
        constexpr const utf8* kNewCollectionPopup = "New Collection##cb_newCollection";
        if ( _bOpenSaveSearch == SW_TRUE )
        {
            EditorInputGUI::openPopup( kSaveSearchPopup );
            _bOpenSaveSearch = SW_FALSE;
        }
        if ( _bOpenNewCollection == SW_TRUE )
        {
            EditorInputGUI::openPopup( kNewCollectionPopup );
            _bOpenNewCollection = SW_FALSE;
        }
        for ( const utf8* pPopup : { kSaveSearchPopup, kNewCollectionPopup } )
        {
            const EditorPopupScope popupScope = EditorWidgets::beginCenteredModal( pPopup );
            if ( popupScope.isOpen() == false )
                continue;
            const bool bSaveSearch = pPopup == kSaveSearchPopup;
            (void)EditorWidgets::drawTextField( "Name###cb_collectionName", _collectionNameBuffer, EditorWidth::fill() ); // 값은 칸이 바로 바꾼다
            const bool bEntered = EditorInputGUI::wasEditKeyPressed( EditorEditKey::Enter );
            EditorAutomationMarks::record( "contentBrowser.collectionName" );
            bool bShared = _bNewEntryShared == SW_TRUE;
            if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "SharedWithTheProject" ), &bShared } ) )
                _bNewEntryShared = bShared ? SW_TRUE : SW_FALSE;
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "SharedCollectionTooltip" ) );
            ImGui::Separator();
            const bool bNameValid = _collectionNameBuffer.empty() == false;
            bool       bConfirmed = false;
            {
                const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bNameValid == false );
                bConfirmed                            = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Save" ) } ) || ( bEntered && bNameValid );
            }
            EditorAutomationMarks::record( "contentBrowser.collectionName.confirm" );
            if ( bConfirmed )
            {
                const bool bSharedScope = _bNewEntryShared == SW_TRUE;
                bool       bChanged     = false;
                if ( bSaveSearch )
                {
                    const ContentBrowserTypeFilter& typeFilter = _model.getTypeFilter();
                    const string                    typeLabel  = typeFilter.getSelectedIndex() == 0 ? string() : string( typeFilter.getSelectedLabel() );
                    bChanged                                   = _collections.saveSearch( ContentBrowserSavedSearch{ string( _collectionNameBuffer.c_str() ), typeLabel, string( _searchBuffer.c_str() ), bSharedScope } );
                }
                else
                {
                    bChanged = _collections.createCollection( _collectionNameBuffer.c_str(), bSharedScope );
                    // 고른 에셋이 있으면 새 컬렉션에 바로 넣는다(언리얼의 "Add to new collection")
                    const string selectedID = EditorPaths::getAssetPaths().toAssetID( _model.getSelectedAssetPath() );
                    if ( bChanged && selectedID.empty() == false && FileUtil::isFolder( _model.getSelectedAssetPath() ) == false )
                        (void)_collections.addToCollection( _collectionNameBuffer.c_str(), bSharedScope, selectedID );
                }
                if ( bChanged )
                    saveCollections( bSharedScope );
                ImGui::CloseCurrentPopup();
            }
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Cancel" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Cancel" ) } ) || EditorInputGUI::wasCancelPressed() )
                ImGui::CloseCurrentPopup();
        }
    }

    void ContentBrowserPanel::drawCollectionView( const ContentBrowserCollection& collection )
    {
        ImGui::TextUnformatted( collection.getName().c_str() );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdButton", "BackToFolders" ) } ) )
        {
            _activeCollectionName.clear();
            return;
        }
        EditorAutomationMarks::record( "contentBrowser.collection.close" );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdButton", "DeleteCollection" ) } ) )
        {
            const bool   bShared = collection.isShared();
            const string name    = collection.getName(); // 지우는 원소를 가리키는 글로 비교하지 않게 먼저 복사한다
            (void)_collections.removeCollection( name, bShared );
            _activeCollectionName.clear();
            saveCollections( bShared );
            return;
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "DeleteCollectionTooltip" ) );
        ImGui::Separator();
        if ( collection.getAssetCount() == 0 )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorContentBrowser", "EmptyCollection" ) );
            return;
        }
        string            removeID;
        EditorVirtualList virtualList( static_cast<int32>( collection.getAssetCount() ) ); // 길이가 묶이지 않는다 — 보이는 줄만 디스크에 있는지 묻고 그린다
        while ( virtualList.step() )
        {
            for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
            {
                const string        assetID = collection.getAssetID( static_cast<size_t>( rowIndex ) ); // GUID 를 지금 자리로 푼다 — 옮긴 에셋도 이어진다
                const EditorIDScope idScope( rowIndex );
                // 옮기거나 지운 에셋은 회색과 이유 글로 남긴다 — 줄을 말없이 지우지 않는다
                const bool bExists = EditorPaths::getAssetPaths().findLooseFile( assetID ).has_value();
                if ( bExists )
                {
                    // 줄이 폭 전체를 받는다 — 겹침을 허락하지 않으면 줄 위의 Remove 단추가 마우스를 받지 못한다.
                    EditorWidgets::drawSelectable( { assetID.c_str(), false, EditorSelectableFlags::AllowDoubleClick | EditorSelectableFlags::AllowOverlap } );
                    if ( EditorInputGUI::wasItemDoubleClicked() )
                        (void)ContentBrowserViewModel::openAsset( assetID ); // 실패는 openPath 가 알린다
                    EditorInputGUI::beginDragSource( EditorDragSourceDesc::ofAsset( assetID.c_str() ) );
                }
                else
                {
                    ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "CollectionItemMissing", TextArgumentList().addText( "asset", assetID.c_str() ) ).c_str() );
                }
                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdVerb", "Remove" ) } ) )
                    removeID = assetID;
                EditorAutomationMarks::recordFormat( "contentBrowser.collection.remove.%#", assetID );
            }
        }
        if ( removeID.empty() == false && _collections.removeFromCollection( collection.getName(), collection.isShared(), removeID ) )
            saveCollections( collection.isShared() );
    }

    void ContentBrowserPanel::requestDeleteAsset( const AbsolutePath& absolutePath )
    {
        _model.requestDeleteAsset( absolutePath );
        _bOpenDeleteConfirm = SW_TRUE;
    }

    void ContentBrowserPanel::drawDeleteConfirmModal()
    {
        if ( _bOpenDeleteConfirm == SW_TRUE )
        {
            EditorInputGUI::openPopup( ContentBrowserPanelInternal::kDeleteConfirmPopupName );
            _bOpenDeleteConfirm = SW_FALSE;
        }
        const EditorPopupScope popupScope = EditorWidgets::beginCenteredModal( ContentBrowserPanelInternal::kDeleteConfirmPopupName );
        if ( popupScope.isOpen() == false )
            return;

        const AbsolutePath&     pendingDeleteAbs = _model.getPendingDeletePath();
        const EditorAssetIndex& referenceIndex   = ContentBrowserViewModel::getReferenceIndex();
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "MoveToRecycleBin", TextArgumentList().addText( "file", PathText::getFileNamePart( pendingDeleteAbs.str() ) ) ).c_str() );
        // 지우기 전에 이 에셋을 쓰는 곳을 보여 준다. 언리얼의 Delete Assets 대화상자가 보여 주는 참조 수와 같다.
        if ( referenceIndex.isReady() )
        {
            const uint32 referrerCount = referenceIndex.countReferrerFiles( EditorPaths::getAssetPaths().toAssetID( pendingDeleteAbs ) );
            if ( referrerCount > 0 )
                ImGui::TextColored( EditorColorUtil::toImVec4( ContentBrowserPanelInternal::kReferrerWarningText ), "%s", SW_LOCKEYFORMAT( "EdFormat", "UsedByFileS", TextArgumentList().addText( "sW_EDITORICON", SW_EDITOR_ICON( "Warning" ) ).addInteger( "referrerCount", static_cast<int64>( referrerCount ) ) ).c_str() );
            else
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "NoTextAssetNamesIt" ) );
        }
        else
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "TheReferenceIndexIsStillBuilding" ) );
        }
        ImGui::Separator();
        const bool bConfirmed = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Delete" ) } );
        EditorAutomationMarks::record( "contentBrowser.delete.confirm" );
        if ( bConfirmed )
        {
            (void)confirmDeleteAsset(); // 실패는 deleteAsset 이 알린다(파일을 그대로 둔다)
            ImGui::CloseCurrentPopup();
        }
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Cancel" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Cancel" ) } ) || EditorInputGUI::wasCancelPressed() )
        {
            _model.cancelDeleteAsset();
            ImGui::CloseCurrentPopup();
        }
    }

    void ContentBrowserPanel::shutdown()
    {
        _thumbnailCache.clear();
    }

    bool ContentBrowserPanel::isWaitingForReferenceIndex() const
    {
        const bool bShowingContent = isOpen() && _bContentVisible == SW_TRUE;
        return bShowingContent && isReferenceIndexCurrent() == false;
    }

    void ContentBrowserPanel::onPanelCollapsed()
    {
        _bContentVisible = SW_FALSE;
    }

    void ContentBrowserPanel::onPanelClosed()
    {
        _bContentVisible = SW_FALSE;
    }

    void ContentBrowserPanel::beginRename( const AbsolutePath& absolutePath )
    {
        string stem;
        if ( _model.beginRename( absolutePath, stem ) == false )
            return;
        _renameBuffer.assign( stem.c_str() );
        _bFocusRenameInput = SW_TRUE;
    }

    void ContentBrowserPanel::acceptMoveDrop( const AbsolutePath& folderAbs )
    {
        EditorDropResult drop{};
        if ( EditorInputGUI::acceptDrop( EditorDropTargetDesc{ EditorPayloadKindSet{ EditorPayloadKind::Asset } }, drop ) == false )
            return;
        // 파일이면 그 파일, 폴더(폴더 타일도 끌기 원본이다)면 그 폴더 — 옮기기 전에 확인 대화상자가 계획을 보인다(언리얼 Move Here)
        const AbsolutePath sourcePath = ContentBrowserViewModel::findAssetFile( drop._name );
        if ( sourcePath.empty() )
            return;
        _model.requestMoveToFolder( sourcePath, folderAbs );
        _bOpenMoveConfirm = SW_TRUE;
    }

    void ContentBrowserPanel::drawMoveConfirmModal()
    {
        if ( _bOpenMoveConfirm == SW_TRUE )
        {
            EditorInputGUI::openPopup( ContentBrowserPanelInternal::kMoveConfirmPopupName );
            _bOpenMoveConfirm = SW_FALSE;
        }
        const EditorPopupScope popupScope = EditorWidgets::beginCenteredModal( ContentBrowserPanelInternal::kMoveConfirmPopupName );
        if ( popupScope.isOpen() == false )
            return;
        if ( _model.hasMoveRequest() == false )
        {
            ImGui::CloseCurrentPopup();
            return;
        }

        const bool                 bPlanned = _model.updateMoveRequest();
        const EditorAssetMovePlan& plan     = _model.getMoveRequestPlan();
        const bool                 bCanMove = bPlanned && plan._failure.empty();
        if ( bPlanned == false )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "TheReferenceIndexIsStillBuilding" ) );
        }
        else if ( plan._failure.empty() == false )
        {
            // 색만으로 알리지 않는다 — 왜 옮길 수 없는지 글로 적는다
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s",
                                SW_LOCKEYFORMAT( "EdFormat", "MoveRefused", TextArgumentList().addText( "reason", plan._failure.c_str() ) ).c_str() );
            for ( const string& unfixed : plan._listUnfixedReferrer )
            {
                ImGui::BulletText( "%s", unfixed.c_str() );
            }
        }
        else
        {
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "MoveAssetCount",
                                                     TextArgumentList()
                                                         .addInteger( "assetCount", static_cast<int64>( plan._listMove.size() ) )
                                                         .addText( "destination", EditorPaths::getAssetPaths().toAssetID( _model.getMoveRequestFolderPath() ).c_str() ) )
                                        .c_str() );
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "MoveFixesReferrers", TextArgumentList().addInteger( "referrerCount", static_cast<int64>( plan._listReferrerID.size() ) ) ).c_str() );
            if ( plan._listOutsideDomain.empty() == false )
            {
                // 게임 전용 에셋을 common 으로, 공통 에셋을 한 팩 아래로 옮길 때 누가 쓰는지 본다
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "UsedOutsideTheMovedFilesBy" ) );
                for ( const string& domain : plan._listOutsideDomain )
                {
                    ImGui::BulletText( "%s", domain.c_str() );
                }
            }
        }
        ImGui::Separator();
        bool bConfirmed = false;
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bCanMove == false );
            bConfirmed                            = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Move" ) } );
        }
        EditorAutomationMarks::record( "contentBrowser.move.confirm" );
        if ( bConfirmed )
        {
            (void)_model.confirmMoveRequest(); // 실패는 applyAssetMoves 가 알린다(되돌리고 남은 것을 적는다)
            ImGui::CloseCurrentPopup();
        }
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Cancel" ) ) );
        const bool bCanceled = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Cancel" ) } );
        EditorAutomationMarks::record( "contentBrowser.move.cancel" );
        if ( bCanceled || EditorInputGUI::wasCancelPressed() )
        {
            _model.cancelMoveRequest();
            ImGui::CloseCurrentPopup();
        }
    }

    void ContentBrowserPanel::drawRenameField( float32 width )
    {
        if ( width > 0.0f )
            EditorWidth::measured( width ).applyToNextItem();
        if ( _bFocusRenameInput == SW_TRUE )
        {
            ImGui::SetKeyboardFocusHere();
            _bFocusRenameInput = SW_FALSE;
        }
        const bool bEntered = EditorWidgets::inputText( SW_WIDGET_ID( "##cb_rename" ), _renameBuffer.data(), _renameBuffer.capacity(),
                                                        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll );
        EditorAutomationMarks::record( "contentBrowser.rename" );
        const bool bEscaped = EditorInputGUI::wasCancelPressed();
        if ( bEscaped )
        {
            _model.cancelRename();
            return;
        }
        if ( bEntered || ImGui::IsItemDeactivated() )
            (void)_model.commitRename( _renameBuffer.c_str() ); // 실패(이름 규칙 · 이미 있음)는 moveAsset 이 알린다
    }

    void ContentBrowserPanel::drawAddMenu()
    {
        const EditorPopupScope popupScope = EditorInputGUI::beginPopup( "##cb_add" );
        if ( popupScope.isOpen() == false )
            return;
        if ( EditorWidgets::drawMenuItem( { EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Folder" ), SW_LOCKEY( "EdButton", "NewFolder" ), "New Folder" ) } ) )
            (void)_model.createNewFolder(); // 실패는 createFolder 가 알린다
        EditorAutomationMarks::record( "contentBrowser.add.folder" );
        ImGui::Separator();
        vector<const EditorNewAssetTemplate*> listTemplate;
        EditorAssetTypeRegistry::collectNewAssetTemplates( listTemplate );
        for ( const EditorNewAssetTemplate* pTemplate : listTemplate )
        {
            if ( EditorWidgets::drawMenuItem( { pTemplate->_pLabel } ) )
                (void)_model.createNewAsset( *pTemplate ); // 실패는 createAsset 이 알린다
            EditorAutomationMarks::recordFormat( "contentBrowser.add.%#", pTemplate->_pID );
        }
    }

    void ContentBrowserPanel::showReferences( const AbsolutePath& absolutePath, bool bDependencies )
    {
        _model.showReferences( absolutePath, bDependencies );
        _bOpenReferenceResults = SW_TRUE;
    }

    void ContentBrowserPanel::drawReferenceResults()
    {
        if ( _bOpenReferenceResults == SW_TRUE )
        {
            EditorInputGUI::openPopup( ContentBrowserPanelInternal::kReferenceResultsPopupName );
            _bOpenReferenceResults = SW_FALSE;
            // 마우스 위치에 열면 아래쪽 도킹 노드에서 테이블이 화면 밖으로 나간다. 주 뷰포트 가운데에 연다.
            ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
        }
        string openPath; // 팝업을 닫은 뒤에 연다
        {
            const EditorPopupScope popupScope = EditorInputGUI::beginPopup( ContentBrowserPanelInternal::kReferenceResultsPopupName );
            if ( popupScope.isOpen() == false )
                return;

            const ContentBrowserReferenceSearch& referenceSearch     = _model.getReferenceSearch();
            const bool                           bDependencies       = referenceSearch.isDependencyQuery();
            const vector<EditorAssetReference>&  listReferenceResult = referenceSearch.getResultList();
            ImGui::TextUnformatted( bDependencies ? "Dependencies of" : "References to" );
            ImGui::SameLine();
            ImGui::TextColored( EditorColorUtil::toImVec4( ContentBrowserPanelInternal::kReferenceQueryText ), "%s", referenceSearch.getQueryID().c_str() );
            if ( ContentBrowserViewModel::getReferenceIndex().isReady() == false )
            {
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorContentBrowser", "IndexingReferences" ) );
                return;
            }
            if ( listReferenceResult.empty() )
            {
                EditorWidgets::drawEmptyHint( bDependencies ? SW_LOCKEY( "EditorContentBrowser", "NoDependencies" ) : SW_LOCKEY( "EditorContentBrowser", "NoReferencers" ) );
                return;
            }

            constexpr ImGuiTableFlags kTableFlags  = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
            const size_t              visibleCount = MathUtil::min( listReferenceResult.size(), ContentBrowserPanelInternal::kReferenceVisibleRowCount );
            const float32             tableHeight  = ImGui::GetTextLineHeightWithSpacing() * static_cast<float32>( visibleCount + 2 );
            if ( const EditorTableScope table = EditorWidgets::beginHeaderTable( "##cb_references", {
                                                                                                        { "Asset", ImGuiTableColumnFlags_WidthStretch },
                                                                                                        EditorTableColumn::fixed( "Line", EditorWidth::px( EditorPx{ 48.0f }
                                                                                                        ) )
            },
                                                                                 kTableFlags, EditorSize{ EditorWidth::columns( 75.0f ), EditorHeight::measured( tableHeight ) } ) )
            {
                for ( size_t rowIndex = 0; rowIndex < listReferenceResult.size(); ++rowIndex )
                {
                    const EditorAssetReference& reference = listReferenceResult[rowIndex];
                    const string&               shownPath = bDependencies ? reference._targetPath : reference._referrerPath;
                    const EditorIDScope         idScope( static_cast<int32>( rowIndex ) );
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex( 0 );
                    EditorWidgets::drawSelectable( { shownPath.c_str(), false, EditorSelectableFlags::SpanAllColumns | EditorSelectableFlags::AllowDoubleClick } );
                    if ( EditorInputGUI::wasItemDoubleClicked() )
                        openPath = shownPath;
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "OpenOnDoubleClick" ) );
                    ImGui::TableSetColumnIndex( 1 );
                    ImGui::Text( "%u", reference._line );
                }
            }
        }
        if ( openPath.empty() == false )
            (void)ContentBrowserViewModel::openAsset( openPath ); // 실패는 openPath 가 알린다
    }

    void ContentBrowserPanel::applyViewRequests()
    {
        // 에셋 명령(`Model/ContentBrowserCommands.cpp`)이 쌓은 요청 가운데 창이 열어야 하는 것(이름 칸 · 확인 대화상자 · 결과 창)만 여기 온다.
        ContentBrowserRequest request;
        while ( _model.takeViewRequest( request ) )
        {
            if ( request._kind == ContentBrowserRequestKind::Rename )
                beginRename( request._absolutePath );
            else if ( request._kind == ContentBrowserRequestKind::Delete )
                requestDeleteAsset( request._absolutePath );
            else
                showReferences( request._absolutePath, request._kind == ContentBrowserRequestKind::ShowDependencies );
        }
    }

    void ContentBrowserPanel::drawContent()
    {
        // 폴더 이동: 마우스 뒤로 · 앞으로 단추(창 위에서)와 창 액션(`Editor.Panel.content_browser` 의 Alt+Left · Backspace · Alt+Right).
        // 이름 바꾸기 · 복제 · 지우기는 `asset.*` 명령이라 입력 계층이 실행한다.
        const EditorPointerState pointer  = EditorInputGUI::readPointer();
        const bool               bHovered = ImGui::IsWindowHovered( ImGuiHoveredFlags_RootAndChildWindows );
        const bool               bBack    = ( bHovered && pointer.wasPressed( EditorMouseButton::Back ) ) || EditorInputGUI::wasActionTriggered( EditorInputAction::ContentBrowserNavigateBack );
        const bool               bForward = ( bHovered && pointer.wasPressed( EditorMouseButton::Forward ) ) || EditorInputGUI::wasActionTriggered( EditorInputAction::ContentBrowserNavigateForward );
        if ( bBack )
            _model.navigateBack();
        else if ( bForward )
            _model.navigateForward();

        _lastFallbackGlyphCount = _fallbackGlyphCount;
        _fallbackGlyphCount     = 0;
        _thumbnailCache.update();
        // 썸네일은 워커가 읽고 프레임마다 몇 개씩 올린다 — 끝날 때까지 에디터 유휴(창 메시지까지 잠)로 들지 않게 연속 프레임을 청한다.
        if ( _thumbnailCache.hasPendingLoads() )
            requestAnimationFrame();

        // 검색어가 있으면 하위 폴더의 파일까지 본다. 언리얼과 유니티의 프로젝트 검색과 같다.
        _model.update( EditorListFilter{ _searchBuffer.c_str() }.isActive() );
        _bContentVisible = SW_TRUE;
        applyViewRequests();

        drawToolbar();
        ImGui::Separator();

        drawSourcesSection();
        ImGui::SameLine();
        _listFolderDropRect.clear();
        drawAssetView();
        handleOSFileDrop();
        drawDeleteConfirmModal();
        drawMoveConfirmModal();
        drawCollectionNamePopups();
        drawReferenceResults();
    }

    void ContentBrowserPanel::drawToolbar()
    {
        if ( const EditorChromeScope toolbar = EditorChrome::beginToolbar( "##cb_toolbar" ) )
        {
            drawNavigationControls();
            drawViewControls();
            drawFileControls();
        }
    }

    void ContentBrowserPanel::drawNavigationControls()
    {
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _model.canNavigateBack() == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, "<##cb_nav_back" } ) )
                _model.navigateBack();
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "NavigateBack" ) );

        ImGui::SameLine();
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _model.canNavigateForward() == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, ">##cb_nav_forward" } ) )
                _model.navigateForward();
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "NavigateForward" ) );

        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Plus" ), SW_LOCKEY( "EdButton", "Add" ), "Add" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Plus" ), SW_LOCKEY( "EdButton", "Add" ), "Add" ) } ) )
            EditorInputGUI::openPopup( "##cb_add" );
        EditorAutomationMarks::record( "contentBrowser.add" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "AddAsset" ) );
        drawAddMenu();

        _syncedAssetID                  = ContentBrowserViewModel::findMainSelectionAssetID(); // 메인 씬 칸만 따른다(미리보기 창의 선택은 아니다)
        const utf8* const pFindSelected = SW_LOCKEY( "EditorContentBrowser", "FindSelected" );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( pFindSelected ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( _syncedAssetID.empty() );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, pFindSelected } ) && _model.revealAsset( _syncedAssetID ) == false )
                SW_LOG_WARNING_ID( "ContentBrowser.FindSelectedNotOnDisk", "'%#' has no loose file to show (it lives only in a cooked pack)", _syncedAssetID.c_str() );
        }
        EditorAutomationMarks::record( "contentBrowser.findSelected" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "FindSelectedTip" ) );

        ImGui::SameLine();
        constexpr float32 kSearchColumns = 23.0f; ///< 검색 칸의 글자 칸 수
        EditorWidgets::drawSearchField( "##cb_search", _searchBuffer, SW_LOCKEY( "EditorContentBrowser", "SearchHint" ), EditorWidth::columns( kSearchColumns ), false, "contentBrowser.search" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "SearchTooltip" ) );
    }

    void ContentBrowserPanel::drawViewControls()
    {
        ImGui::SameLine();
        ContentBrowserTypeFilter& typeFilter = _model.getTypeFilter();
        typeFilter.sync();
        const vector<EditorAssetBrowserFilter>& listFilter = typeFilter.getFilters();
        EditorChrome::setNextItemWidthColumns( 15.0f );
        if ( const EditorMenuScope combo = EditorWidgets::beginCombo( "##cb_type", typeFilter.getSelectedLabel() ) )
        {
            for ( uint32 filterButtonIndex = 0; filterButtonIndex < static_cast<uint32>( listFilter.size() ); ++filterButtonIndex )
            {
                const bool bSelected = ( typeFilter.getSelectedIndex() == filterButtonIndex );
                if ( EditorWidgets::drawSelectable( { listFilter[filterButtonIndex]._pLabel, bSelected } ) )
                    typeFilter.select( filterButtonIndex );
                if ( bSelected )
                    ImGui::SetItemDefaultFocus();
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "TypeFilter" ) );

        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( "Tiles" ) );
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Radio, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Tiles" ), "Tiles" ), nullptr, _viewMode == ViewMode::Tiles } ) )
            _viewMode = ViewMode::Tiles;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "TilesView" ) );

        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( "List" ) );
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Radio, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "List" ), "List" ), nullptr, _viewMode == ViewMode::List } ) )
            _viewMode = ViewMode::List;
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "ListView" ) );

        if ( _viewMode == ViewMode::Tiles )
        {
            ImGui::SameLine();
            EditorChrome::setNextItemWidthColumns( 11.0f );
            EditorWidgets::sliderFloat( SW_WIDGET_ID( "##cb_tile" ), &_tileSize, 64.0f, 160.0f, "%.0f" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "TileSize" ) );
        }
    }

    void ContentBrowserPanel::drawFileControls()
    {
        ImGui::SameLine();
        const bool canImport     = _model.canImport();
        bool       importClicked = false;
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( canImport == false );
            importClicked                         = EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Import" ) } );
        }
        EditorWidgets::drawTooltip( canImport ? SW_LOCKEY( "EditorContentBrowser", "Import" ) : SW_LOCKEY( "EditorContentBrowser", "ImportNeedsFolder" ) );
        if ( importClicked )
            _model.importFilesFromDialog();

        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Refresh" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Refresh" ) } ) )
            _model.refreshAll();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "Refresh" ) );
    }

    void ContentBrowserPanel::drawSourcesSection()
    {
        editor::EditorSectionDesc sourcesDesc{};
        sourcesDesc._pID       = "##cb_sources";
        sourcesDesc._childSize = EditorSize{ EditorWidth::columns( 31.0f ), EditorHeight::inherit() }; // 출처 이름 목록이라 글자 칸 수
        // 오른쪽 Assets 영역과 같은 높이로 맞춰서 아래의 개수 행(drawCountLabel)이 창 안에 남게 한다. 높이가 0(남은 전부)이면 그 행이 창 밖으로 밀려 패널 전체가 스크롤된다.
        sourcesDesc._flags             = editor::EditorSectionFlags::Border | editor::EditorSectionFlags::ResizeX | editor::EditorSectionFlags::FillRemaining;
        const EditorChildScope sources = EditorChrome::beginSection( sourcesDesc );

        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdWidget", "Favorites" ) );
        const vector<ContentBrowserFavorite>& listFavorite = ContentBrowserFavorite::getFavorites();
        for ( size_t favoriteIndex = 0; favoriteIndex < listFavorite.size(); ++favoriteIndex )
        {
            const ContentBrowserFavorite& favorite     = listFavorite[favoriteIndex];
            const AbsolutePath            favoritePath = favorite.findFolder();
            const bool                    bSelected    = PathText::isSameDiskPath( favoritePath.str(), _model.getSelectedFolderPath().str() );

            const EditorIDScope idScope( static_cast<int32>( favoriteIndex ) );
            if ( EditorWidgets::drawSelectable( { favorite._label.c_str(), bSelected } ) )
            {
                vector<ContentBrowserBreadcrumb> listBreadcrumb;
                ContentBrowserBreadcrumb::makeFavoriteTrail( favorite._label, favoritePath, listBreadcrumb );
                _model.selectFolder( favoritePath, listBreadcrumb );
            }
        }

        ImGui::Separator();
        drawCollectionsSection();
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdWidget", "Sources" ) );

        for ( const ContentBrowserRoot& root : _model.getRoots() )
        {
            drawFolderTreeNode( root._absolutePath, root._displayName, 0 );
        }

        if ( _model.getRoots().empty() )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorContentBrowser", "NoContentRoots" ) );
    }

    void ContentBrowserPanel::drawFolderTreeNode( const AbsolutePath& folderPath, string_view label, int32 depth )
    {
        const AbsolutePath absPath  = folderPath;
        const bool         selected = PathText::isSameDiskPath( absPath.str(), _model.getSelectedFolderPath().str() );

        const bool bDefaultOpen = depth == 0;

        // 하위 폴더는 처음 그릴 때 한 번만 디스크에서 읽는다. Refresh 와 파일 감시가 캐시를 비운다. 참조는 재귀 중에도 유효하다.
        const vector<AbsolutePath>& listChild    = _model.getOrScanChildFolders( absPath );
        const bool                  hasChildDirs = listChild.empty() == false;

        const EditorIDScope idScope( absPath.c_str() );
        {
            const utf8*                             pFolderIcon = EditorThemeUtil::getFolderIcon( bDefaultOpen );
            fixed_string<constant::buffer::kMax256> labelWithIcon;
            formatstring( labelWithIcon.data(), labelWithIcon.capacity(), "%#  %#", pFolderIcon, label );
            EditorTreeNodeDesc desc{ EditorTreeNodeShape::Node, labelWithIcon.c_str(), EditorTreeNodeFlags::OpenOnArrow | EditorTreeNodeFlags::SpanAvailWidth };
            if ( bDefaultOpen )
                desc._flags |= EditorTreeNodeFlags::DefaultOpen;
            desc._bSelected         = selected;
            desc._bLeaf             = hasChildDirs == false;
            const Color folderColor = EditorThemeUtil::getFolderColor();
            // 글자색은 노드 줄에만 건다(자식 줄은 기본 색) — 범위를 람다 안에서 닫는다
            const EditorTreeNodeScope node = [&desc, &folderColor]
            {
                const EditorStyleScope textColor{
                    { ImGuiCol_Text, folderColor.withAlpha( 1.0f ) }
                };
                return EditorWidgets::drawTreeNode( desc );
            }();
            if ( EditorAutomationMarks::isEnabled() )
                EditorAutomationMarks::recordFormat( "contentBrowser.folder.%#", EditorPaths::getAssetPaths().toAssetID( absPath ) );
            acceptMoveDrop( absPath );

            if ( EditorInputGUI::wasItemClicked() && ImGui::IsItemToggledOpen() == false )
                _model.openFolder( absPath );

            if ( node.isOpen() && hasChildDirs )
            {
                for ( const AbsolutePath& child : listChild )
                {
                    drawFolderTreeNode( child, PathText::getFileNamePart( child.str() ), depth + 1 );
                }
            }
        }
    }

    void ContentBrowserPanel::drawAssetView()
    {
        // 엔트리를 복사하지 않는다. `AssetEntry` 는 `string` 이 네 개라서 복사하면 애셋이
        // 수백 개일 때 프레임마다 문자열 수천 개를 복사한다. 이 목록을 쓰는 두 곳은 읽기만 하므로 포인터로
        // 충분하고, 버퍼도 멤버로 두면 첫 프레임 이후로는 할당이 없다.
        vector<const AssetEntry*>& listVisible = _listVisibleEntry;
        _model.collectVisibleEntries( _searchBuffer.view(), listVisible );

        editor::EditorSectionDesc assetsDesc{};
        assetsDesc._pID   = "##cb_assets";
        assetsDesc._flags = editor::EditorSectionFlags::Border | editor::EditorSectionFlags::FillRemaining;
        {
            const EditorChildScope assets = EditorChrome::beginSection( assetsDesc );
            // OS 파일 놓기를 받는 영역 — 시나리오가 놓을 자리(`contentBrowser.assetView`)도 이것이다.
            const ImVec2 viewMin = ImGui::GetWindowPos();
            _assetViewMin        = float2{ viewMin.x, viewMin.y };
            _assetViewMax        = float2{ viewMin.x + ImGui::GetWindowSize().x, viewMin.y + ImGui::GetWindowSize().y };
            EditorAutomationMarks::recordRect( "contentBrowser.assetView", _assetViewMin, _assetViewMax );

            // 펼친 컬렉션이 있으면 폴더 대신 그 에셋 줄을 보인다
            const ContentBrowserCollection* pActiveCollection = _activeCollectionName.empty() ? nullptr : _collections.findCollection( _activeCollectionName, _bActiveCollectionShared == SW_TRUE );
            if ( pActiveCollection != nullptr )
            {
                drawCollectionView( *pActiveCollection );
                return;
            }
            _activeCollectionName.clear(); // 지운 컬렉션을 가리키지 않게

            drawBreadcrumbs();
            ImGui::Separator();

            // 필터에 걸러져서 0건인 것과 폴더가 정말 비어 있는 것은 다르게 안내한다.
            const EditorListFilter filter{ _searchBuffer.c_str() };
            if ( listVisible.empty() && filter.isActive() )
                EditorWidgets::drawNoSearchResultHint( filter.getText() );
            else if ( listVisible.empty() && _model.canImport() && _model.isFolderRefreshPending() == false )
                drawEmptyFolder();
            else if ( _viewMode == ViewMode::Tiles )
                drawTilesView( listVisible );
            else
                drawListView( listVisible );
        }

        EditorWidgets::drawCountLabel( static_cast<uint32>( listVisible.size() ), 0, SW_LOCKEY( "EdWidget", "Items" ) );
        if ( ContentBrowserViewModel::isReferenceScanPending() && ContentBrowserViewModel::getReferenceIndex().isReady() == false )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "|  Indexing references..." );
        }
        if ( _model.getSelectedAssetPath().empty() == false )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "|  %s", _model.getSelectedAssetPath().c_str() );
        }
    }

    void ContentBrowserPanel::recordFolderDropRect( const AssetEntry& entry )
    {
        const ImVec2 itemMin = ImGui::GetItemRectMin();
        const ImVec2 itemMax = ImGui::GetItemRectMax();
        _listFolderDropRect.push_back( ContentBrowserFolderDropRect{
            float2{itemMin.x, itemMin.y},
            float2{itemMax.x, itemMax.y},
            entry._absolutePath
        } );
    }

    void ContentBrowserPanel::handleOSFileDrop()
    {
        const auto isInside = []( const float2& point, const float2& minPosition, const float2& maxPosition )
        {
            return point._x >= minPosition._x && point._y >= minPosition._y && point._x < maxPosition._x && point._y < maxPosition._y;
        };
        const auto findFolder = [this, &isInside]( const float2& point ) -> const AbsolutePath&
        {
            for ( const ContentBrowserFolderDropRect& rect : _listFolderDropRect )
            {
                if ( isInside( point, rect._min, rect._max ) )
                    return rect._folderAbs;
            }
            return _model.getSelectedFolderPath();
        };

        // 끄는 동안(능력 Hover 인 창): 에셋 영역 위면 놓을 자리를 보인다. 폴더 위면 그 폴더, 아니면 영역 전체를 강조한다(데이터 · 선택 색, R11, taste app-screens).
        float2 hoverPosition{};
        if ( EditorFileDrop::findHover( hoverPosition ) && isInside( hoverPosition, _assetViewMin, _assetViewMax ) && _model.canImport() )
        {
            ImDrawList*   pDrawList   = ImGui::GetForegroundDrawList();
            const ImU32   color       = EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Accent" ) );
            const float32 thickness   = ContentBrowserPanelInternal::kDropOutlineThickness;
            float2        minPosition = _assetViewMin;
            float2        maxPosition = _assetViewMax;
            for ( const ContentBrowserFolderDropRect& rect : _listFolderDropRect )
            {
                if ( isInside( hoverPosition, rect._min, rect._max ) )
                {
                    minPosition = rect._min;
                    maxPosition = rect._max;
                }
            }
            pDrawList->AddRect( ImVec2{ minPosition._x, minPosition._y }, ImVec2{ maxPosition._x, maxPosition._y }, color, 0.0f, 0, thickness );
            requestAnimationFrame(); // 끄는 동안 강조가 포인터를 따라간다
        }

        float2 dropPosition{};
        if ( EditorFileDrop::peekDrop( dropPosition ) == false || isInside( dropPosition, _assetViewMin, _assetViewMax ) == false )
            return;
        vector<string> listPath;
        (void)EditorFileDrop::takeDrop( listPath, dropPosition );                // 위에서 놓인 것을 확인했다
        (void)_model.importDroppedFiles( listPath, findFolder( dropPosition ) ); // 받은 수 · 거른 사유는 모델이 로그로 남긴다
    }

    void ContentBrowserPanel::drawEmptyFolder()
    {
        // 첫 임포트의 다음 행동 — 단추는 도구줄의 Import 와 같은 길이고, 파일을 끌어 놓아도 된다.
        const bool bImport = EditorWidgets::drawEmptyState( SW_LOCKEY( "EditorContentBrowser", "EmptyFolder" ), EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdText", "Import" ), "ImportEmptyFolder" ) );
        EditorAutomationMarks::record( "contentBrowser.emptyFolderImport" );
        if ( bImport )
            _model.importFilesFromDialog();
    }

    void ContentBrowserPanel::drawBreadcrumbs()
    {
        const vector<ContentBrowserBreadcrumb>& listBreadcrumb = _model.getBreadcrumbs();
        if ( listBreadcrumb.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorContentBrowser", "SelectFolder" ) );
            return;
        }

        // 조각마다 절대 경로를 가진다. 누르면 그 조각까지의 브레드크럼 경로와 함께 그 폴더로 이동한다. 경로가 비어 있는 조각("Favorites")은 누를 수 없다.
        size_t clickedIndex = listBreadcrumb.size();
        for ( size_t breadcrumbIndex = 0; breadcrumbIndex < listBreadcrumb.size(); ++breadcrumbIndex )
        {
            const ContentBrowserBreadcrumb& breadcrumb = listBreadcrumb[breadcrumbIndex];
            if ( breadcrumbIndex > 0 )
            {
                ImGui::SameLine();
                ImGui::TextUnformatted( "/" );
                ImGui::SameLine();
            }

            const EditorIDScope idScope( static_cast<int32>( breadcrumbIndex ) );
            const bool          bIsLast = ( breadcrumbIndex + 1 == listBreadcrumb.size() );
            if ( bIsLast )
            {
                const Color accentColor = SW_THEME_COLOR( "Base", "Accent" );
                ImGui::TextColored( EditorColorUtil::toImVec4( accentColor.withAlpha( 1.0f ) ), "%s", SW_EDITOR_ICON( "FolderOpen" ) );
                ImGui::SameLine();
                ImGui::TextUnformatted( breadcrumb._label.c_str() );
            }
            else if ( breadcrumb._absolutePath.empty() )
            {
                ImGui::TextDisabled( "%s", breadcrumb._label.c_str() );
            }
            else if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, breadcrumb._label.c_str() } ) )
            {
                clickedIndex = breadcrumbIndex;
            }
        }

        if ( clickedIndex < listBreadcrumb.size() )
            _model.selectBreadcrumb( clickedIndex ); // 그리기가 끝난 뒤라 listBreadcrumb 가 바뀌어도 된다
    }

    void ContentBrowserPanel::drawTilesView( const vector<const AssetEntry*>& listVisible )
    {
        const float32 cell       = _tileSize;
        const float32 paddingX   = ImGui::GetStyle().ItemSpacing.x;
        const float32 paddingY   = ImGui::GetStyle().ItemSpacing.y;
        const float32 panelWidth = ImGui::GetContentRegionAvail().x;
        int32         columns    = static_cast<int32>( ( panelWidth + paddingX ) / ( cell + paddingX ) );
        if ( columns < 1 )
            columns = 1;

        const int32 itemCount = static_cast<int32>( listVisible.size() );
        const int32 rowCount  = ( itemCount + columns - 1 ) / columns;
        // 버튼과 이름 행이다. 셀 높이에 이름 줄 수를 더한 크기이며, drawClampedLabel 은 항상 그 줄 수만큼 공간을 잡는다
        const float32 rowHeight = cell + ImGui::GetTextLineHeight() * static_cast<float32>( ContentBrowserPanelInternal::kTileLabelLineCount ) +
                                  ImGui::GetStyle().ItemSpacing.y + paddingY;

        EditorVirtualList virtualList( rowCount, EditorHeight::measured( rowHeight ) );
        while ( virtualList.step() )
        {
            for ( int32 row = virtualList.getBegin(); row < virtualList.getEnd(); ++row )
            {
                for ( int32 column = 0; column < columns; ++column )
                {
                    const int32 index = row * columns + column;
                    if ( index >= itemCount )
                        break;

                    const AssetEntry&   entry = *listVisible[static_cast<size_t>( index )];
                    const EditorIDScope idScope( entry._absolutePath.c_str() );

                    if ( column > 0 )
                        ImGui::SameLine();

                    const bool  selected = _model.isSelected( entry, true );
                    const Color accent   = SW_THEME_COLOR( "Base", "Accent" );
                    const Color frameBg  = SW_THEME_COLOR( "Base", "FrameBg" );
                    {
                        const EditorStyleScope colors{
                            {       ImGuiCol_Button, selected ? accent.withAlpha( 0.40f ) : frameBg.withAlpha( 0.60f )},
                            {ImGuiCol_ButtonHovered,                                         accent.withAlpha( 0.60f )}
                        };

                        {
                            const EditorChromeScope groupScope = EditorChrome::beginGroup();
                            const ImVec2            cursor     = ImGui::GetCursorScreenPos();
                            if ( EditorWidgets::drawButton( EditorButtonDesc::sizedText( "##tile", EditorSize::measured( cell, cell ) ) ) )
                                _model.selectAsset( entry );
                            EditorAutomationMarks::recordFormat( "contentBrowser.asset.%#", entry._name );
                            drawAssetContextMenu( entry );
                            if ( EditorInputGUI::wasItemDoubleClicked() )
                                _model.openAsset( entry );
                            // 폴더도 끌기 원본이다(폴더째 옮기기 — 언리얼 콘텐츠 브라우저와 같다). 폴더는 놓을 자리이기도 하다
                            EditorInputGUI::beginDragSource( EditorDragSourceDesc::ofAsset( entry._relativePath.c_str(), EditorDragItemID::AllowNull ) );
                            if ( entry._bIsFolder )
                            {
                                recordFolderDropRect( entry );
                                acceptMoveDrop( entry._absolutePath );
                            }

                            ImDrawList*       pDrawList = ImGui::GetWindowDrawList();
                            constexpr float32 inset     = 6.0f;
                            drawAssetThumbnail( pDrawList, float2{ cursor.x + inset, cursor.y + inset },
                                                float2{ cursor.x + cell - inset, cursor.y + cell * 0.65f }, entry );

                            drawSourceControlBadge( pDrawList, float2{ cursor.x + cell - inset, cursor.y + inset }, entry );
                            // 메인 씬에서 고른 오브젝트의 애셋은 테두리 하나(고른 타일의 채움과 겹쳐도 구분된다 — 언리얼 Sync to Content Browser · 유니티 Ping 의 표시).
                            if ( _syncedAssetID.empty() == false && entry._bIsFolder == false && PathText::normalizePath( entry._relativePath ) == PathText::normalizePath( _syncedAssetID ) )
                            {
                                constexpr EditorPx kSelectionOutline{ 2.0f };
                                pDrawList->AddRect( cursor, ImVec2( cursor.x + cell, cursor.y + cell ), EditorColorUtil::toImU32( accent ), 0.0f, 0, kSelectionOutline.toScreen() );
                                EditorAutomationMarks::record( "contentBrowser.synced" );
                            }

                            if ( _model.isRenaming( entry ) )
                                drawRenameField( cell );
                            else
                                EditorWidgets::drawClampedLabel( entry._name, EditorWidth::measured( cell ), ContentBrowserPanelInternal::kTileLabelLineCount );
                        }
                    }
                }
            }
        }
    }

    void ContentBrowserPanel::drawListView( const vector<const AssetEntry*>& listVisible )
    {
        constexpr ImGuiTableFlags flags =
            ImGuiTableFlags_Borders | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp; // 줄 전체가 고르기다 — 몸의 칸 경계가 누름을 먹지 않게 칸 폭은 머리에서만 끈다

        if ( const EditorTableScope table = EditorWidgets::beginHeaderTable( "##cb_list",
                                                                             {
                                                                                 { "Name", ImGuiTableColumnFlags_WidthStretch },
                                                                                 EditorTableColumn::fixed( "Type", EditorWidth::px( EditorPx{ 90.0f }
                                                                                 ) ),
                                                                                 { "Path", ImGuiTableColumnFlags_WidthStretch }
        },
                                                                             flags, EditorSize::fill() ) )
        {

            EditorVirtualList virtualList( static_cast<int32>( listVisible.size() ) );
            while ( virtualList.step() )
            {
                for ( int32 itemIndex = virtualList.getBegin(); itemIndex < virtualList.getEnd(); ++itemIndex )
                {
                    const AssetEntry&   entry = *listVisible[static_cast<size_t>( itemIndex )];
                    const EditorIDScope idScope( entry._absolutePath.c_str() );
                    ImGui::TableNextRow();

                    const bool selected = _model.isSelected( entry, false );
                    ImGui::TableSetColumnIndex( 0 );
                    const utf8*                             pAssetIcon = EditorThemeUtil::getAssetIconForPath( entry._name, entry._bIsFolder );
                    const Color                             assetColor = EditorThemeUtil::getAssetColorForPath( entry._name, entry._bIsFolder );
                    const string                            statusText = ContentBrowserViewModel::describeSourceControlStatus( entry );
                    fixed_string<constant::buffer::kMax256> nameWithIcon;
                    formatstring( nameWithIcon.data(), nameWithIcon.capacity(), "%#  %#%#%#", pAssetIcon, entry._name, statusText.empty() ? "" : "  ", statusText.empty() ? "" : SW_EDITOR_ICON( "Lock" ) );
                    bool bSelected = false;
                    {
                        const EditorStyleScope textColor{
                            { ImGuiCol_Text, assetColor }
                        };
                        bSelected = EditorWidgets::drawSelectable( { nameWithIcon.c_str(), selected, EditorSelectableFlags::SpanAllColumns | EditorSelectableFlags::AllowDoubleClick } );
                    }
                    if ( bSelected )
                    {
                        _model.selectAsset( entry );
                        if ( EditorInputGUI::wasItemDoubleClicked() )
                            _model.openAsset( entry );
                    }
                    EditorWidgets::drawTooltip( statusText.c_str() );
                    EditorAutomationMarks::recordFormat( "contentBrowser.asset.%#", entry._name );
                    drawAssetContextMenu( entry );
                    // 폴더도 끌기 원본이다(타일 보기와 같다)
                    EditorInputGUI::beginDragSource( EditorDragSourceDesc::ofAsset( entry._relativePath.c_str() ) );
                    if ( entry._bIsFolder )
                    {
                        recordFolderDropRect( entry );
                        acceptMoveDrop( entry._absolutePath );
                    }
                    if ( _model.isRenaming( entry ) )
                    {
                        ImGui::SameLine();
                        drawRenameField( 0.0f );
                    }

                    ImGui::TableSetColumnIndex( 1 );
                    ImGui::TextColored( ContentBrowserPanelInternal::colorForAsset( entry._name, entry._bIsFolder ),
                                        "%s", ContentBrowserPanelInternal::typeLabel( entry._name, entry._bIsFolder ) );

                    ImGui::TableSetColumnIndex( 2 );
                    ImGui::TextUnformatted( entry._relativePath.c_str() );
                }
            }
        }
    }
} // namespace sw::editor
