#include "pch.h"

#include "Editor/Panels/Asset/ContentBrowser/ContentBrowserPanel.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/SourceControl/EditorSourceControlSubsystem.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Asset/IEditorAssetTypeActions.h"
#include "Editor/Base/Workspace/Selection/EditorDragPayload.h"
#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserFavorite.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Panel/Model/EditorWatchUtil.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorFileDrop.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct ContentBrowserPanelInternal
        {
            static constexpr float32 kCardRounding         = 4.0f;
            static constexpr float32 kFolderLeftRatio      = 0.18f; ///< 폴더 아이콘의 자리(카드 크기 대비) — 왼쪽 · 오른쪽 · 탭 오른쪽 끝
            static constexpr float32 kFolderRightRatio     = 0.82f;
            static constexpr float32 kFolderTabRightRatio  = 0.48f;
            static constexpr float32 kFolderTabTopRatio    = 0.20f; ///< 탭 위 · 뒤판 위 · 앞주머니 위 · 아래
            static constexpr float32 kFolderTopRatio       = 0.28f;
            static constexpr float32 kFolderPocketTopRatio = 0.38f;
            static constexpr float32 kFolderBottomRatio    = 0.78f;
            static constexpr float32 kFolderRounding       = 3.0f;
            static constexpr float32 kFolderHighlightWidth = 1.5f;
            static constexpr float32 kLineColumnWidth      = 48.0f; ///< 논리 px
            static constexpr float32 kUsageTableColumns    = 75.0f; ///< 글자 칸 수
            static constexpr float32 kTypeFilterColumns    = 15.0f;
            static constexpr float32 kTileSliderColumns    = 11.0f;
            static constexpr float32 kSourceListColumns    = 31.0f;
            static constexpr float32 kThumbnailHeightRatio = 0.65f; ///< 카드에서 썸네일이 차지하는 높이(아래는 이름)
            static constexpr float32 kTypeColumnWidth      = 90.0f;
            static constexpr float32 kMinTileSize          = 64.0f;
            static constexpr float32 kMaxTileSize          = 160.0f;

            /** @brief OS 파일 놓기 미리보기 테두리 두께(96 DPI 픽셀) — 계층의 놓을 위치 표시와 같다. */
            static constexpr float32 kDropOutlineThickness = 2.0f;

            /** @brief 타일 이름의 줄 수입니다. 넘치면 마지막 줄을 말줄임표로 줄입니다(`EditorWidgets::drawClampedLabel`). */
            static constexpr uint32 kTileLabelLineCount = 2;

            /** @brief 삭제 확인 모달의 팝업 이름입니다. OpenPopup 과 BeginPopupModal 이 같은 문자열을 써야 합니다. */
            static constexpr const utf8* kDeleteConfirmPopupName = "Delete Asset##ConfirmDeleteAsset";
            /** @brief 옮기기 확인 모달의 팝업 이름입니다. */
            static constexpr const utf8* kMoveConfirmPopupName = "Move Assets##ConfirmMoveAssets";

            /** @brief 항목 하나의 종류와 그 종류를 보이는 아이콘 · 색 · 이름입니다. */
            struct EntryType
            {
                const IEditorAssetTypeActions* _pActions{ nullptr }; ///< 폴더 · 모르는 종류 · 동작이 없는 종류면 nullptr
                const utf8*                    _pIcon{ nullptr };
                const utf8*                    _pLabel{ nullptr };
                Color                          _color{};
            };

            /** @brief 항목의 종류를 한 번 찾아 냅니다. 폴더 자리로 가르는 규칙(원본 폴더 · 음성 폴더)이 있어 파일 이름이 아니라 에셋 id 로 찾는다. */
            static EntryType findEntryType( const ContentBrowserViewModel::AssetEntry& entry )
            {
                EntryType type;
                if ( entry._bIsFolder )
                {
                    type._pIcon  = EditorThemeUtil::getFolderIcon();
                    type._pLabel = "Folder";
                    type._color  = EditorThemeUtil::getFolderColor();
                    return type;
                }
                const EditorAssetTypeRegistration* pInfo = EditorAssetTypeRegistry::findTypeInfoForPath( entry._relativePath );
                type._pActions                           = pInfo != nullptr ? pInfo->_pActions : nullptr;
                type._pIcon                              = EditorThemeUtil::getAssetTypeIcon( pInfo );
                type._pLabel                             = pInfo != nullptr ? pInfo->_pBrowserLabel : "File";
                type._color                              = EditorThemeUtil::getAssetTypeColor( pInfo );
                return type;
            }

            /** @brief 참조 찾기 결과 창의 팝업 이름입니다. */
            static constexpr const utf8* kReferenceResultsPopupName = "References##ContentBrowserReferences";
            /** @brief 이미지 썸네일이 없는 종류의 아이콘 크기입니다. 썸네일 짧은 변에 대한 비율입니다. */
            static constexpr float32 kFallbackGlyphSizeRatio = 0.5f;
            /** @brief 참조 결과 테이블이 스크롤 없이 보이는 최대 행 수입니다. */
            static constexpr size_t kReferenceVisibleRowCount = 12;
            /** @brief 이미지 미리보기 경로 캐시(`_mapPreviewPath`)의 상한입니다. 넘으면 비우고 보이는 카드부터 다시 채운다. */
            static constexpr size_t kPreviewPathCacheLimit = 4096;
            /** @brief 공 모양 썸네일(머티리얼)의 반지름입니다. 썸네일 짧은 변에 대한 비율입니다. */
            static constexpr float32 kRoundImageRadiusRatio = 0.42f;
            /** @brief 썸네일 아래 가장자리의 종류 색 띠 두께입니다. */
            static constexpr EditorPx kTypeStripThickness{ 2.0f };
            /** @brief 카드 썸네일의 모서리 둥글기(px)입니다. 바탕 · 종류 색 띠 · 테두리가 같은 모서리를 쓴다. */
            static constexpr float32 kThumbnailRounding = 4.0f;
            /** @brief 항목 툴팁에 보이는 미리보기 이미지의 긴 변입니다. */
            static constexpr EditorPx kTooltipPreviewSide{ 160.0f };

            /** @brief 썸네일 이미지를 영역 가운데에 그립니다. @p bRound 면 텍스처 가운데의 정사각을 원으로 잘라 그리고(머티리얼 공), 아니면 비율을 지켜 가장 크게 그린다(레터박스 — 언리얼 · 유니티 썸네일과 같다). */
            static void drawThumbnailImage( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition, void* pTextureID, float32 aspect, bool bRound )
            {
                const float32     boxWidth  = maxPosition._x - minPosition._x;
                const float32     boxHeight = maxPosition._y - minPosition._y;
                const float32     centerX   = ( minPosition._x + maxPosition._x ) * 0.5f;
                const float32     centerY   = ( minPosition._y + maxPosition._y ) * 0.5f;
                const ImTextureID textureID = reinterpret_cast<ImTextureID>( pTextureID );
                if ( bRound == false )
                {
                    const float32 width  = MathUtil::min( boxWidth, boxHeight * aspect );
                    const float32 height = width / aspect;
                    pDrawList->AddImage( textureID, ImVec2( centerX - width * 0.5f, centerY - height * 0.5f ), ImVec2( centerX + width * 0.5f, centerY + height * 0.5f ) );
                    return;
                }
                // 긴 변 쪽 UV 를 줄여 가운데 정사각만 쓴다 — 가로로 긴 텍스처도 눌리지 않는다.
                const float32 radius = MathUtil::min( boxWidth, boxHeight ) * kRoundImageRadiusRatio;
                const float32 halfU  = aspect > 1.0f ? 0.5f / aspect : 0.5f;
                const float32 halfV  = aspect > 1.0f ? 0.5f : 0.5f * aspect;
                pDrawList->AddImageRounded( textureID, ImVec2( centerX - radius, centerY - radius ), ImVec2( centerX + radius, centerY + radius ), ImVec2( 0.5f - halfU, 0.5f - halfV ),
                                            ImVec2( 0.5f + halfU, 0.5f + halfV ), IM_COL32_WHITE, radius );
            }

            /** @brief 감시 값 `Editor.ReferenceIndexReady` — 색인은 에디터 전역(`AssetHotReloadSubsystem`)이라 패널이 닫혀 있어도 값을 낸다. 에디터 범위가 없으면 값이 없다. */
            [[nodiscard]] static bool tryGetReferenceIndexReady( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                bool bCurrent = false;
                if ( ContentBrowserViewModel::tryGetReferenceIndexCurrent( bCurrent ) == false )
                    return false;
                outValue = bCurrent ? 1.0 : 0.0;
                return true;
            }

            /**
             * @brief 시계 잡기 조건 — 콘텐츠 브라우저의 내용이 보이는데 참조 역색인이 마지막 `Content/` 변경을 아직 반영하지 않았으면 참입니다.
             * @details 스캔은 수 초(Debug 는 수십 초)가 걸린다. 시계가 그동안 가면 고정 프레임의 단언과 이름 바꾸기가 스캔 전의 색인(시나리오의 `<Scratch>` 복사 전 트리)을 쓴다.
             *          언리얼 자동화가 에셋 레지스트리의 스캔이 끝나기를 기다리는 것과 같다.
             */
            static AutomationReadiness getReferenceIndexReadiness()
            {
                const EditorPanelCollectionSubsystem* const pPanels = EditorSubsystem::findInEditorScope<EditorPanelCollectionSubsystem>();
                const ContentBrowserPanel* const            pPanel  = pPanels != nullptr ? pPanels->findPanel<ContentBrowserPanel>() : nullptr;
                if ( pPanel == nullptr )
                    return AutomationReadiness::notApplicable();
                return pPanel->isWaitingForReferenceIndex() ? AutomationReadiness::waiting( 0, "the reference index has not caught up with the last Content/ change" ) : AutomationReadiness::ready();
            }

            /** @brief `-gv_editorWatchAsset` 을 참조하는 텍스트 에셋 파일 수입니다. 역색인이 마지막 변경을 반영하지 않았으면(스캔 중 · 아직 없음 · 패널이 가려짐) 낡은 값 대신 값을 내지 않습니다. 변수의 `guid:` 를 풀지 못해도 같습니다. */
            [[nodiscard]] static bool tryGetReferenceCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return EditorPanelWatch::readPanel<ContentBrowserPanel, false>( [&outValue]( const ContentBrowserPanel& panel )
                {
                    if ( panel.isReferenceIndexCurrent() == false )
                        return false;
                    const optional<string> wanted = EditorWatchUtil::findWatchedAssetPath();
                    if ( wanted.has_value() == false )
                        return false;
                    outValue = static_cast<float64>( panel.getReferenceIndex().countReferrerFiles( *wanted ) );
                    return true;
                } );
            }

            /** @brief 선택 밖 항목에서 메뉴를 열면 그 항목만 고릅니다(R2). */
            static void selectOnlyAsset( uint64 assetID )
            {
                const EditorPanelCollectionSubsystem* const pPanels = EditorSubsystem::findInEditorScope<EditorPanelCollectionSubsystem>();
                ContentBrowserPanel* const                  pPanel  = pPanels != nullptr ? pPanels->findPanel<ContentBrowserPanel>() : nullptr;
                const AbsolutePath                          path    = ContentBrowserViewModel::findPayloadAssetFile( assetID );
                if ( pPanel != nullptr && path.empty() == false )
                    pPanel->selectAssetPath( path );
            }
        };
    } // namespace

    SW_EDITOR_PANEL( ContentBrowserPanel, ContentBrowserPanel::kPanelID, EditorPanelCategory::Core, ContentBrowser );
    // 콘텐츠 브라우저 감시 값은 닫힌 창도 읽는다 — 목록 · 색인 · 컬렉션은 창을 닫아도 남는다.
    SW_AUTOMATION_ANY_PANEL_WATCH( editorContentGameRootCount, "Editor.ContentGameRootCount", "Game pack roots the Content Browser lists (the active game's packs, shared packs not counted)",
                                   ContentBrowserPanel, &ContentBrowserPanel::getGameRootCount, Simulation );
    // 활동 수 없음: 역색인 스캔은 워커 잡 하나(`EditorAssetIndexScanInput::scan`)가 다 읽은 색인을 끝에 넘긴다 — 읽은 파일 수(`getScannedFileCount`)도 그때에야 보인다.
    SW_AUTOMATION_WALL_WATCH( editorReferenceIndexReady, "Editor.ReferenceIndexReady",
                              "1 when the editor reference index reflects the last Content/ change the editor saw (built, no scan in flight)",
                              &ContentBrowserPanelInternal::tryGetReferenceIndexReady, nullptr, Simulation );
    SW_STATIC_REGISTRATION( AutomationBlocker, contentBrowserReferenceIndex, "ContentBrowserReferenceIndex", &ContentBrowserPanelInternal::getReferenceIndexReadiness, AutomationBlockScope::Clock );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorReferenceResultCount, "Editor.ReferenceResultCount", "Rows of the last Find References or Show Dependencies query",
                                   ContentBrowserPanel, &ContentBrowserPanel::getReferenceResultCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorThumbnailCacheCount, "Editor.ThumbnailCacheCount", "Texture thumbnails the Content Browser holds as ImGui textures",
                                   ContentBrowserPanel, &ContentBrowserPanel::getThumbnailCacheCount, Render );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorThumbnailFallbackGlyphCount, "Editor.ThumbnailFallbackGlyphCount",
                                   "Content Browser tiles drawn last frame with the type icon (types without a drawn thumbnail)", ContentBrowserPanel, &ContentBrowserPanel::getFallbackGlyphCount, Render );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorThumbnailRoundImageCount, "Editor.ThumbnailRoundImageCount",
                                   "Content Browser tiles drawn last frame as a ball of the color texture the asset names (material thumbnails)", ContentBrowserPanel, &ContentBrowserPanel::getRoundImageCount, Render );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorThumbnailRenderedImageCount, "Editor.ThumbnailRenderedImageCount",
                                   "Content Browser tiles drawn last frame with a rendered 3D picture (material, mesh and prefab thumbnails)", ContentBrowserPanel, &ContentBrowserPanel::getRenderedImageCount, Render );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorContentSavedSearchCount, "Editor.ContentSavedSearchCount", "Content Browser saved searches (local and shared)",
                                   ContentBrowserPanel, &ContentBrowserPanel::getSavedSearchCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorContentCollectionItemCount, "Editor.ContentCollectionItemCount", "Assets of the collection the Content Browser shows (-1 when it shows a folder)",
                                   ContentBrowserPanel, &ContentBrowserPanel::getActiveCollectionItemCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorContentVisibleSubAssetCount, "Editor.ContentVisibleSubAssetCount",
                                   "Import outputs the Content Browser showed last frame under their source (expanded sources and search hits)", ContentBrowserPanel,
                                   &ContentBrowserPanel::getVisibleSubAssetCount, Simulation );
    SW_AUTOMATION_WATCH( editorReferenceCount, "Editor.ReferenceCount", "Text assets that name gv_editorWatchAsset (the reference index)",
                         &ContentBrowserPanelInternal::tryGetReferenceCount, Simulation );

    void ContentBrowserPanel::drawAssetThumbnail( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition,
                                                  const AssetEntry& entry )
    {
        if ( pDrawList == nullptr )
            return;

        const ImVec2 minVector{ minPosition._x, minPosition._y };
        const ImVec2 maxVector{ maxPosition._x, maxPosition._y };

        // 카드 썸네일 배경
        pDrawList->AddRectFilled( minVector, maxVector, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "WindowBg" ) ), ContentBrowserPanelInternal::kThumbnailRounding );

        if ( entry._bIsFolder )
        {
            drawFolderThumbnail( pDrawList, minPosition, maxPosition );
        }
        else
        {
            // 종류별 그림은 그 종류의 동작(`IEditorAssetTypeActions`)이 그린다. 3D 로 렌더한 그림(머티리얼 · 메시 · 프리팹)이 먼저고, 없으면 썸네일 캐시의 이미지(텍스처 · 스프라이트 클립 …),
            // 그다음이 종류 그림이다. 모두 없으면 종류 아이콘을 종류 색으로 가운데에 그린다.
            const ContentBrowserPanelInternal::EntryType type             = ContentBrowserPanelInternal::findEntryType( entry );
            const IEditorAssetTypeActions* const         pActions         = type._pActions;
            void* const                                  pRenderedTexture = pActions != nullptr ? _renderedThumbnailCache.findTexture( entry._relativePath, pActions->findThumbnailSubject( entry._relativePath ) ) : nullptr;
            bool                                         bDrawn           = pRenderedTexture != nullptr;
            if ( bDrawn )
            {
                ContentBrowserPanelInternal::drawThumbnailImage( pDrawList, minPosition, maxPosition, pRenderedTexture, 1.0f, false );
                ++_renderedImageCount;
            }
            const string* pPreviewPath = bDrawn == false && pActions != nullptr ? &getOrCreatePreviewPath( *pActions, entry ) : nullptr;
            if ( pPreviewPath != nullptr && pPreviewPath->empty() == false )
            {
                float32 aspect     = 1.0f;
                void*   pTextureID = _thumbnailCache.findTexture( *pPreviewPath, &aspect );
                if ( pTextureID != nullptr )
                {
                    const bool bRound = pActions->isImagePreviewRound();
                    ContentBrowserPanelInternal::drawThumbnailImage( pDrawList, minPosition, maxPosition, pTextureID, aspect, bRound );
                    if ( bRound )
                        ++_roundImageCount;
                    bDrawn = true;
                }
            }
            if ( bDrawn == false && pActions != nullptr )
                bDrawn = pActions->drawThumbnail( pDrawList, minPosition, maxPosition );
            if ( bDrawn == false )
            {
                EditorThemeUtil::drawCenteredGlyph( pDrawList, minPosition, maxPosition, type._pIcon, type._color, ContentBrowserPanelInternal::kFallbackGlyphSizeRatio );
                ++_fallbackGlyphCount;
            }
            // 종류 색 띠 — 썸네일 아래 가장자리. 그림 썸네일(텍스처 · 머티리얼)에서도 종류를 색으로 읽는다(언리얼 콘텐츠 브라우저의 종류 색 줄).
            // 카드와 같은 둥근 사각형을 띠 영역으로 잘라 그린다 — 띠만 각진 사각형으로 그리면 카드의 둥근 아래 모서리 밖으로 나온다.
            const float32 stripTop = maxPosition._y - ContentBrowserPanelInternal::kTypeStripThickness.toScreen();
            pDrawList->PushClipRect( ImVec2{ minPosition._x, stripTop }, maxVector, true );
            pDrawList->AddRectFilled( minVector, maxVector, EditorColorUtil::toImU32( type._color ), ContentBrowserPanelInternal::kThumbnailRounding );
            pDrawList->PopClipRect();
        }

        // 안쪽 테두리
        pDrawList->AddRect( minVector, maxVector, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Border" ) ), ContentBrowserPanelInternal::kThumbnailRounding );
    }

    const string& ContentBrowserPanel::getOrCreatePreviewPath( const IEditorAssetTypeActions& actions, const AssetEntry& entry )
    {
        const uint32 generation     = EditorAssetTypeRegistry::getGeneration();
        const uint64 sourceRevision = _model.getPreviewSourceRevision();
        const bool   bStale         = generation != _previewPathGeneration || sourceRevision != _previewSourceRevision;
        if ( bStale || _mapPreviewPath.size() > ContentBrowserPanelInternal::kPreviewPathCacheLimit )
        {
            // 종류가 바뀌면 같은 경로의 미리보기도 바뀐다. 색인이 `Content/` 변경을 따라오면 색인에서 고른 그림(머티리얼의 알베도)도 다시 고른다.
            // 폴더를 오래 돌아다닌 뒤의 부풀음도 같은 길로 비운다.
            _mapPreviewPath.clear();
            _previewPathGeneration = generation;
            _previewSourceRevision = sourceRevision;
        }
        const auto found = _mapPreviewPath.find( entry._relativePath );
        if ( found != _mapPreviewPath.end() )
            return found->second;
        return _mapPreviewPath.emplace( entry._relativePath, actions.findImagePreviewPath( entry._relativePath, ContentBrowserViewModel::getReferenceIndex() ) ).first->second;
    }

    void ContentBrowserPanel::drawFolderThumbnail( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition )
    {
        const ImVec2  minVector{ minPosition._x, minPosition._y };
        const ImVec2  maxVector{ maxPosition._x, maxPosition._y };
        const float32 w = maxPosition._x - minPosition._x;
        const float32 h = maxPosition._y - minPosition._y;

        const Color folderColor = EditorThemeUtil::getFolderColor();

        // 카드의 옅은 테두리
        pDrawList->AddRect( minVector, maxVector, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Border" ) ), ContentBrowserPanelInternal::kCardRounding );

        // UE5 스타일의 겹친 폴더 아이콘. 색은 모두 폴더 색에서 낸다: 뒤판은 바탕 쪽으로 어둡게, 앞주머니는 조금 어둡게, 앞주머니 윗면은 폴더 색 선이다.
        // 폴더 뒷면은 바탕 쪽으로 섞고, 앞면은 어둡게, 주머니 윤곽은 살짝 비친다.
        constexpr float32 kFolderBackMix         = 0.45f;
        constexpr float32 kFolderFrontBrightness = 0.8f;
        constexpr float32 kFolderPocketAlpha     = 0.86f;
        const ImU32       colorBack              = EditorColorUtil::toImU32( Color::lerp( SW_THEME_COLOR( "Base", "FrameBg" ), folderColor, kFolderBackMix ) );
        const ImU32       colorFront             = EditorColorUtil::toImU32( folderColor.scaleBrightness( kFolderFrontBrightness ) );
        const ImU32       colorPocketHighlight   = EditorColorUtil::toImU32( folderColor.withAlpha( kFolderPocketAlpha ) );

        const float32 fLeft   = minPosition._x + w * ContentBrowserPanelInternal::kFolderLeftRatio;
        const float32 fRight  = minPosition._x + w * ContentBrowserPanelInternal::kFolderRightRatio;
        const float32 fTabR   = minPosition._x + w * ContentBrowserPanelInternal::kFolderTabRightRatio;
        const float32 fTabTop = minPosition._y + h * ContentBrowserPanelInternal::kFolderTabTopRatio;
        const float32 fTop    = minPosition._y + h * ContentBrowserPanelInternal::kFolderTopRatio;
        const float32 fPktTop = minPosition._y + h * ContentBrowserPanelInternal::kFolderPocketTopRatio;
        const float32 fBottom = minPosition._y + h * ContentBrowserPanelInternal::kFolderBottomRatio;

        // 뒤쪽 탭
        pDrawList->AddRectFilled( ImVec2( fLeft, fTabTop ), ImVec2( fTabR, fTop + 2.0f ), colorBack, ContentBrowserPanelInternal::kFolderRounding );
        // 뒤판
        pDrawList->AddRectFilled( ImVec2( fLeft, fTop ), ImVec2( fRight, fBottom ), colorBack, ContentBrowserPanelInternal::kFolderRounding );

        // 앞주머니
        pDrawList->AddRectFilled( ImVec2( fLeft, fPktTop ), ImVec2( fRight, fBottom ), colorFront, ContentBrowserPanelInternal::kFolderRounding );
        // 앞주머니 윗면 하이라이트
        pDrawList->AddLine( ImVec2( fLeft + 2.0f, fPktTop + 1.0f ), ImVec2( fRight - 2.0f, fPktTop + 1.0f ), colorPocketHighlight, ContentBrowserPanelInternal::kFolderHighlightWidth );
        // 테두리
        pDrawList->AddRect( ImVec2( fLeft, fPktTop ), ImVec2( fRight, fBottom ), EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "WindowBg" ) ), ContentBrowserPanelInternal::kFolderRounding );
    }

    void ContentBrowserPanel::drawSourceControlBadge( ImDrawList* pDrawList, const float2& topRight, const AssetEntry& entry )
    {
        const ContentBrowserViewModel::SourceControlBadge badge = ContentBrowserViewModel::getSourceControlBadge( entry );
        if ( badge == ContentBrowserViewModel::SourceControlBadge::None )
            return;
        // 잠금은 누가 걸었든 주황 자물쇠로, 읽기 전용(잠그기 전)은 회색 자물쇠로 그린다. 이유는 항목 툴팁(`drawEntryTooltip`)이 설명한다.
        const bool   bLocked  = badge == ContentBrowserViewModel::SourceControlBadge::Locked;
        const ImU32  color    = bLocked ? EditorColorUtil::toImU32( SW_THEME_COLOR( "Signal", "Warning" ) ) : EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "TextMuted" ) );
        const ImVec2 textSize = ImGui::CalcTextSize( SW_EDITOR_ICON( "Lock" ) );
        pDrawList->AddText( ImVec2( topRight._x - textSize.x, topRight._y ), color, SW_EDITOR_ICON( "Lock" ) );
    }

    void ContentBrowserPanel::drawEntryTooltip( const AssetEntry& entry )
    {
        if ( EditorWidgets::isTooltipHovered() == false )
            return;
        string draggedPath;
        if ( EditorWidgets::peekAssetDrag( draggedPath ) )
            return; // 끄는 동안은 끌기 미리보기만 보인다
        const ScopedEditorPopup tooltip = EditorInputGUI::beginTooltip();
        if ( tooltip.isOpen() == false )
            return;

        // 그림이 있는 종류는 타일보다 크게 보인다. 타일이 이미 읽은 그림을 쓰고, 아직 읽는 중이면 글만 먼저 뜬다.
        const ContentBrowserPanelInternal::EntryType type       = ContentBrowserPanelInternal::findEntryType( entry );
        float32                                      aspect     = 1.0f;
        void*                                        pTextureID = nullptr;
        if ( type._pActions != nullptr )
            pTextureID = _renderedThumbnailCache.findTexture( entry._relativePath, type._pActions->findThumbnailSubject( entry._relativePath ) );
        if ( type._pActions != nullptr && pTextureID == nullptr )
            pTextureID = _thumbnailCache.findTexture( getOrCreatePreviewPath( *type._pActions, entry ), &aspect );
        if ( pTextureID != nullptr )
        {
            const float32 side   = ContentBrowserPanelInternal::kTooltipPreviewSide.toScreen();
            const float32 width  = aspect >= 1.0f ? side : side * aspect;
            const float32 height = aspect >= 1.0f ? side / aspect : side;
            EditorWidgets::image( pTextureID, EditorSize::measured( width, height ) );
        }

        const ScopedEditorStyle wrap( EditorWidgets::makeTooltipWrap() );
        ImGui::TextUnformatted( entry._name.c_str() );
        ImGui::TextColored( EditorColorUtil::toImVec4( type._color ), "%s  %s", type._pIcon, type._pLabel );
        ImGui::TextDisabled( "%s", entry._relativePath.c_str() );
        // 이유 글은 잠금 소유자 서식을 짓는 문자열이라 툴팁이 뜰 때만 만든다(표지는 카드마다 프레임마다 그린다). 표지가 없으면 빈 글이다.
        const string status = ContentBrowserViewModel::describeSourceControlStatus( entry );
        if ( status.empty() == false )
            ImGui::TextUnformatted( status.c_str() );
    }

    void ContentBrowserPanel::drawAssetContextMenu( const AssetEntry& entry )
    {
        // 항목은 `asset.*` 명령이다(이 파일의 등록 줄). 대상 id 는 에셋 id 의 에셋 페이로드 id 다(끌기와 같은 한 형식).
        // 메뉴가 열리는 때는 마우스가 이 항목 위일 때(`EditorInputGUI::drawContextMenu` 의 `isOverSubject`)와 열린 메뉴를 그릴 때뿐이다.
        // 그 밖에는 보이는 카드마다 프레임마다 선택 경로를 에셋 id 로 풀고 id 표를 찾지 않는다.
        const bool bHovered = ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenBlockedByPopup );
        if ( bHovered == false && ImGui::IsPopupOpen( "AssetCtx" ) == false )
            return;
        EditorInputGUI::ContextMenuSubject subject{};
        subject._pPopupID  = "AssetCtx";
        subject._type      = EditorCommandTargetType::Asset;
        subject._hoveredID = EditorDragPayload::registerAssetID( entry._relativePath );
        vector<uint64> listSelectedID;
        if ( _model.getSelectedAssetPath().empty() == false )
            listSelectedID.push_back( EditorDragPayload::registerAssetID( EditorPaths::getAssetPaths().toAssetID( _model.getSelectedAssetPath() ) ) );
        subject._pListSelectedID = &listSelectedID;
        subject._selectOnly      = &ContentBrowserPanelInternal::selectOnlyAsset;
        (void)EditorInputGUI::drawContextMenu( subject ); // 열렸는지는 쓰지 않는다
    }

    ContentBrowserPanel::ContentBrowserPanel() noexcept
        : _model{}
        , _thumbnailCache{}
        , _renderedThumbnailCache{}
        , _mapPreviewPath{}
        , _searchBuffer{}
        , _tileSize{ 96.0f }
        , _renameBuffer{}
        , _previewSourceRevision{ 0 }
        , _previewPathGeneration{ 0 }
        , _fallbackGlyphCount{ 0 }
        , _lastFallbackGlyphCount{ 0 }
        , _roundImageCount{ 0 }
        , _lastRoundImageCount{ 0 }
        , _renderedImageCount{ 0 }
        , _lastRenderedImageCount{ 0 }
        , _viewMode{ ViewMode::Tiles }
        , _openDeleteConfirm{}
        , _openReferenceResults{}
        , _openMoveConfirm{}
        , _openSaveSearch{}
        , _openNewCollection{}
        , _bFocusRenameInput{ SW_FALSE }
        , _bContentVisible{ SW_FALSE }
        , _bCollectionsLoaded{ SW_FALSE }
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
        return pCollection != nullptr ? static_cast<int32>( pCollection->getAssetCount() ) : int32{ constant::InvalidIndex::kInt32 };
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
        const ContentBrowserCollectionStore::SavedSearch* pApplySearch = nullptr;
        for ( const ContentBrowserCollectionStore::SavedSearch& search : _collections.getSavedSearches() )
        {
            fixed_string<constant::buffer::kMax256> label;
            formatstring( label, "%#  %#%#", SW_EDITOR_ICON( "Filter" ), search._name, search._bShared ? "  (shared)" : "" );
            if ( EditorWidgets::drawSelectable( { label.c_str() } ) )
                pApplySearch = &search;
            EditorWidgets::drawTooltip( search._searchText.c_str() );
            EditorAutomationTags::recordFormat( "contentBrowser.savedSearch.%#", search._name );
        }
        if ( pApplySearch != nullptr )
        {
            _searchBuffer.assignTruncated( pApplySearch->_searchText.c_str() );
            ContentBrowserViewModel::TypeFilter&    typeFilter = _model.getTypeFilter();
            const vector<EditorAssetBrowserFilter>& listFilter = typeFilter.getFilters();
            for ( uint32 filterIndex = 0; filterIndex < static_cast<uint32>( listFilter.size() ); ++filterIndex )
            {
                if ( pApplySearch->_typeFilterLabel.empty() ? filterIndex == 0 : pApplySearch->_typeFilterLabel == listFilter[filterIndex]._pLabel )
                    typeFilter.select( filterIndex );
            }
            _activeCollectionName.clear();
        }

        // 컬렉션 — 누르면 오른쪽에 펼치고, 에셋을 놓으면 더한다(파일은 옮기지 않는다)
        string                     addTargetName;
        bool                       bAddTargetShared = false;
        EditorInputGUI::DropResult drop{};
        for ( const ContentBrowserCollection& collection : _collections.getCollections() )
        {
            const bool                               bActive = collection.getName() == _activeCollectionName && collection.isShared() == ( _bActiveCollectionShared == SW_TRUE );
            StringBuilder<constant::buffer::kMax256> labelBuilder;
            labelBuilder.appendFormat( "%#  %# (%#)%#", SW_EDITOR_ICON( "Bookmark" ), collection.getName(), collection.getAssetCount(), collection.isShared() ? "  shared" : "" );
            if ( EditorWidgets::drawSelectable( { labelBuilder.c_str(), bActive } ) )
            {
                _activeCollectionName    = collection.getName();
                _bActiveCollectionShared = collection.isShared() ? SW_TRUE : SW_FALSE;
            }
            EditorAutomationTags::recordFormat( "contentBrowser.collection.%#", collection.getName() );
            if ( addTargetName.empty() && EditorInputGUI::acceptDrop( EditorInputGUI::DropTargetDesc{ EditorPayloadTypeSet{ EditorPayloadType::Asset } }, drop ) )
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
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bSearchActive == false );
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdButton", "SaveSearch" ) } ) )
            {
                _collectionNameBuffer = _searchBuffer.c_str();
                _bNewEntryShared      = SW_FALSE;
                _openSaveSearch.request();
            }
        }
        EditorAutomationTags::record( "contentBrowser.saveSearch" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "SaveSearchTooltip" ) );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdButton", "NewCollection" ) } ) )
        {
            _collectionNameBuffer.clear();
            _bNewEntryShared = SW_FALSE;
            _openNewCollection.request();
        }
        EditorAutomationTags::record( "contentBrowser.newCollection" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "NewCollectionTooltip" ) );
        ImGui::Separator();
    }

    void ContentBrowserPanel::drawCollectionNamePopups()
    {
        constexpr const utf8* kSaveSearchPopup    = "Save Search##cb_saveSearch";
        constexpr const utf8* kNewCollectionPopup = "New Collection##cb_newCollection";
        _openSaveSearch.openIfRequested( kSaveSearchPopup );
        _openNewCollection.openIfRequested( kNewCollectionPopup );
        for ( const utf8* pPopup : { kSaveSearchPopup, kNewCollectionPopup } )
        {
            const ScopedEditorPopup popupScope = EditorWidgets::beginCenteredModal( pPopup );
            if ( popupScope.isOpen() == false )
                continue;
            const bool bSaveSearch = pPopup == kSaveSearchPopup;
            (void)EditorWidgets::drawTextField( "Name###cb_collectionName", _collectionNameBuffer, EditorWidth::fill() ); // 값은 칸이 바로 바꾼다
            const bool bEntered = EditorInputGUI::wasEditKeyPressed( EditorEditKey::Enter );
            EditorAutomationTags::record( "contentBrowser.collectionName" );
            bool bShared = _bNewEntryShared == SW_TRUE;
            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "SharedWithTheProject" ), &bShared } ) )
                _bNewEntryShared = bShared ? SW_TRUE : SW_FALSE;
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "SharedCollectionTooltip" ) );
            ImGui::Separator();
            const optional<ConfirmDialogResult> choice = EditorWidgets::drawConfirmCancel( { SW_LOCKEY( "EdVerb", "Save" ), "contentBrowser.collectionName.confirm", nullptr, _collectionNameBuffer.empty() == false, bEntered } );
            if ( choice == ConfirmDialogResult::Accepted )
            {
                const bool bSharedScope = _bNewEntryShared == SW_TRUE;
                bool       bChanged     = false;
                if ( bSaveSearch )
                {
                    const ContentBrowserViewModel::TypeFilter& typeFilter = _model.getTypeFilter();
                    const string                               typeLabel  = typeFilter.getSelectedIndex() == 0 ? string() : string( typeFilter.getSelectedLabel() );
                    bChanged                                              = _collections.saveSearch( ContentBrowserCollectionStore::SavedSearch{ _collectionNameBuffer, typeLabel, _searchBuffer.toString(), bSharedScope } );
                }
                else
                {
                    bChanged = _collections.createCollection( _collectionNameBuffer.c_str(), bSharedScope );
                    // 고른 에셋이 있으면 새 컬렉션에 바로 넣는다(언리얼의 "Add to new collection")
                    const string selectedID    = EditorPaths::getAssetPaths().toAssetID( _model.getSelectedAssetPath() );
                    const bool   bAddsSelected = bChanged && selectedID.empty() == false && FileUtil::isFolder( _model.getSelectedAssetPath() ) == false;
                    if ( bAddsSelected )
                        (void)_collections.addToCollection( _collectionNameBuffer.c_str(), bSharedScope, selectedID );
                }
                if ( bChanged )
                    saveCollections( bSharedScope );
            }
        }
    }

    void ContentBrowserPanel::drawCollectionView( const ContentBrowserCollection& collection )
    {
        ImGui::TextUnformatted( collection.getName().c_str() );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdButton", "BackToFolders" ) } ) )
        {
            _activeCollectionName.clear();
            return;
        }
        EditorAutomationTags::record( "contentBrowser.collection.close" );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdButton", "DeleteCollection" ) } ) )
        {
            const bool bShared = collection.isShared();
            // 지우는 원소를 가리키는 글로 비교하지 않게 먼저 복사한다(검사기는 `removeCollection` 이 그 원소를 지우는 것을 보지 못한다).
            // NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
            const string name = collection.getName();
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
                const string         assetID = collection.getAssetID( static_cast<size_t>( rowIndex ) ); // GUID 를 지금 자리로 푼다 — 옮긴 에셋도 이어진다
                const ScopedEditorID idScope( rowIndex );
                // 옮기거나 지운 에셋은 회색과 이유 글로 남긴다 — 줄을 말없이 지우지 않는다
                const bool bExists = EditorPaths::getAssetPaths().findLooseFile( assetID ).has_value();
                if ( bExists )
                {
                    // 줄이 폭 전체를 받는다 — 겹침을 허락하지 않으면 줄 위의 Remove 단추가 마우스를 받지 못한다. 앞의 아이콘은 그 에셋의 종류다.
                    fixed_string<constant::buffer::kMax256> rowLabel;
                    formatstring( rowLabel, "%#  %#", EditorThemeUtil::getAssetIconForPath( assetID ), assetID );
                    EditorWidgets::drawSelectable( { rowLabel.c_str(), false, EditorSelectableFlags::AllowDoubleClick | EditorSelectableFlags::AllowOverlap } );
                    if ( EditorInputGUI::wasItemDoubleClicked() )
                        (void)ContentBrowserViewModel::openAsset( assetID ); // 실패는 openPath 가 알린다
                    EditorInputGUI::beginDragSource( EditorInputGUI::DragSourceDesc::ofAsset( assetID.c_str() ) );
                }
                else
                {
                    ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "CollectionItemMissing", TextArgumentList().addText( "asset", assetID.c_str() ) ).c_str() );
                }
                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdVerb", "Remove" ) } ) )
                    removeID = assetID;
                EditorAutomationTags::recordFormat( "contentBrowser.collection.remove.%#", assetID );
            }
        }
        if ( removeID.empty() == false && _collections.removeFromCollection( collection.getName(), collection.isShared(), removeID ) )
            saveCollections( collection.isShared() );
    }

    void ContentBrowserPanel::requestDeleteAsset( const AbsolutePath& absolutePath )
    {
        _model.requestDeleteAsset( absolutePath );
        _openDeleteConfirm.request();
    }

    void ContentBrowserPanel::drawDeleteConfirmModal()
    {
        _openDeleteConfirm.openIfRequested( ContentBrowserPanelInternal::kDeleteConfirmPopupName );
        const ScopedEditorPopup popupScope = EditorWidgets::beginCenteredModal( ContentBrowserPanelInternal::kDeleteConfirmPopupName );
        if ( popupScope.isOpen() == false )
            return;

        const AbsolutePath&     pendingDeleteAbs = _model.getPendingDeletePath();
        const EditorAssetIndex& referenceIndex   = ContentBrowserViewModel::getReferenceIndex();
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "MoveToRecycleBin", TextArgumentList().addText( "file", PathUtil::getFileNamePart( pendingDeleteAbs.str() ) ) ).c_str() );
        // 지우기 전에 이 에셋을 쓰는 곳을 보여 준다. 언리얼의 Delete Assets 대화상자가 보여 주는 참조 수와 같다.
        if ( referenceIndex.isReady() )
        {
            const uint32 referrerCount = referenceIndex.countReferrerFiles( EditorPaths::getAssetPaths().toAssetID( pendingDeleteAbs ) );
            if ( referrerCount > 0 )
                ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ), "%s", SW_LOCKEYFORMAT( "EdFormat", "UsedByFileS", TextArgumentList().addText( "sW_EDITORICON", SW_EDITOR_ICON( "Warning" ) ).addInteger( "referrerCount", static_cast<int64>( referrerCount ) ) ).c_str() );
            else
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "NoTextAssetNamesIt" ) );
        }
        else
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "TheReferenceIndexIsStillBuilding" ) );
        }
        ImGui::Separator();
        const optional<ConfirmDialogResult> choice = EditorWidgets::drawConfirmCancel( { SW_LOCKEY( "EdVerb", "Delete" ), "contentBrowser.delete.confirm" } );
        if ( choice == ConfirmDialogResult::Accepted )
            (void)confirmDeleteAsset(); // 실패는 deleteAsset 이 알린다(파일을 그대로 둔다)
        else if ( choice == ConfirmDialogResult::Cancelled )
            _model.cancelDeleteAsset();
    }

    void ContentBrowserPanel::shutdown()
    {
        _thumbnailCache.clear();
        _renderedThumbnailCache.clear();
    }

    bool ContentBrowserPanel::isWaitingForReferenceIndex() const
    {
        const bool bShowingContent = isOpen() && _bContentVisible == SW_TRUE;
        return bShowingContent && isReferenceIndexCurrent() == false;
    }

    void ContentBrowserPanel::onPanelCollapsed()
    {
        _bContentVisible = SW_FALSE;
        _renderedThumbnailCache.releaseScene();
    }

    void ContentBrowserPanel::onPanelClosed()
    {
        _bContentVisible = SW_FALSE;
        _renderedThumbnailCache.releaseScene();
    }

    void ContentBrowserPanel::beginRename( const AbsolutePath& absolutePath )
    {
        string stem;
        if ( _model.beginRename( absolutePath, stem ) == false )
            return;
        _renameBuffer      = std::move( stem );
        _bFocusRenameInput = SW_TRUE;
    }

    void ContentBrowserPanel::acceptMoveDrop( const AbsolutePath& folderAbs )
    {
        EditorInputGUI::DropResult drop{};
        if ( EditorInputGUI::acceptDrop( EditorInputGUI::DropTargetDesc{ EditorPayloadTypeSet{ EditorPayloadType::Asset } }, drop ) == false )
            return;
        // 파일이면 그 파일, 폴더(폴더 타일도 끌기 원본이다)면 그 폴더 — 옮기기 전에 확인 대화상자가 계획을 보인다(언리얼 Move Here)
        const AbsolutePath sourcePath = ContentBrowserViewModel::findAssetFile( drop._name );
        if ( sourcePath.empty() )
            return;
        _model.requestMoveToFolder( sourcePath, folderAbs );
        _openMoveConfirm.request();
    }

    void ContentBrowserPanel::drawMoveConfirmModal()
    {
        _openMoveConfirm.openIfRequested( ContentBrowserPanelInternal::kMoveConfirmPopupName );
        const ScopedEditorPopup popupScope = EditorWidgets::beginCenteredModal( ContentBrowserPanelInternal::kMoveConfirmPopupName );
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
                                                         .addInteger( "assetCount", static_cast<int64>( plan._assetCount ) )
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
        const optional<ConfirmDialogResult> choice = EditorWidgets::drawConfirmCancel( { SW_LOCKEY( "EdVerb", "Move" ), "contentBrowser.move.confirm", "contentBrowser.move.cancel", bCanMove } );
        if ( choice == ConfirmDialogResult::Accepted )
            (void)_model.confirmMoveRequest(); // 실패는 applyAssetMoves 가 알린다(되돌리고 남은 것을 적는다)
        else if ( choice == ConfirmDialogResult::Cancelled )
            _model.cancelMoveRequest();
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
        const bool bEntered = EditorWidgets::inputText( SW_WIDGET_ID( "##cb_rename" ), _renameBuffer, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll );
        EditorAutomationTags::record( "contentBrowser.rename" );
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
        const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##cb_add" );
        if ( popupScope.isOpen() == false )
            return;
        if ( EditorWidgets::drawMenuItem( { EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Folder" ), SW_LOCKEY( "EdButton", "NewFolder" ), "New Folder" ) } ) )
            (void)_model.createNewFolder(); // 실패는 createFolder 가 알린다
        EditorAutomationTags::record( "contentBrowser.add.folder" );
        ImGui::Separator();
        vector<const EditorNewAssetTemplate*> listTemplate;
        EditorAssetTypeRegistry::collectNewAssetTemplates( listTemplate );
        for ( const EditorNewAssetTemplate* pTemplate : listTemplate )
        {
            // 항목 앞의 아이콘은 그 틀이 만드는 종류의 것이다(만들 파일 이름으로 종류를 찾는다 — 종류 등록의 아이콘 하나가 메뉴에도 보인다).
            StringBuilder<constant::buffer::kMax128> fileName;
            fileName.appendFormat( "%#%#", pTemplate->_pStem, pTemplate->_suffix );
            if ( EditorWidgets::drawMenuItem( { EditorThemeUtil::makeIconLabel( EditorThemeUtil::getAssetIconForPath( fileName.view() ), pTemplate->_pLabel, pTemplate->_pID ) } ) )
                (void)_model.createNewAsset( *pTemplate ); // 실패는 createAsset 이 알린다
            EditorAutomationTags::recordFormat( "contentBrowser.add.%#", pTemplate->_pID );
        }
    }

    void ContentBrowserPanel::showReferences( const AbsolutePath& absolutePath, bool bDependencies )
    {
        _model.showReferences( absolutePath, bDependencies );
        _openReferenceResults.request();
    }

    void ContentBrowserPanel::drawReferenceResults()
    {
        if ( _openReferenceResults.openIfRequested( ContentBrowserPanelInternal::kReferenceResultsPopupName ) )
        {
            // 마우스 위치에 열면 아래쪽 도킹 노드에서 테이블이 화면 밖으로 나간다. 주 뷰포트 가운데에 연다.
            ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
        }
        string openPath; // 팝업을 닫은 뒤에 연다
        {
            const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( ContentBrowserPanelInternal::kReferenceResultsPopupName );
            if ( popupScope.isOpen() == false )
                return;

            const ContentBrowserViewModel::ReferenceSearch& referenceSearch     = _model.getReferenceSearch();
            const bool                                      bDependencies       = referenceSearch.isDependencyQuery();
            const vector<EditorAssetReference>&             listReferenceResult = referenceSearch.getResultList();
            ImGui::TextUnformatted( bDependencies ? "Dependencies of" : "References to" );
            ImGui::SameLine();
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Info" ) ), "%s", referenceSearch.getQueryID().c_str() );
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
            if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##cb_references", {
                                                                                                         { "Asset", ImGuiTableColumnFlags_WidthStretch },
                                                                                                         EditorWidgets::TableColumn::fixed( "Line", EditorWidth::px( EditorPx{ ContentBrowserPanelInternal::kLineColumnWidth }
                                                                                                         ) )
            },
                                                                                  kTableFlags, EditorSize{ EditorWidth::columns( ContentBrowserPanelInternal::kUsageTableColumns ), EditorHeight::measured( tableHeight ) } ) )
            {
                // 많이 쓰이는 에셋은 참조가 수천 줄이다 — 보이는 줄만 그린다(`EditorVirtualList`).
                EditorVirtualList virtualList( static_cast<int32>( listReferenceResult.size() ) );
                while ( virtualList.step() )
                {
                    for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
                    {
                        const EditorAssetReference& reference = listReferenceResult[static_cast<size_t>( rowIndex )];
                        const string&               shownPath = bDependencies ? reference._targetPath : reference._referrerPath;
                        const ScopedEditorID        idScope( rowIndex );
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex( 0 );
                        fixed_string<constant::buffer::kMax256> rowLabel; // 앞의 아이콘은 그 에셋의 종류다
                        formatstring( rowLabel, "%#  %#", EditorThemeUtil::getAssetIconForPath( shownPath ), shownPath );
                        EditorWidgets::drawSelectable( { rowLabel.c_str(), false, EditorSelectableFlags::SpanAllColumns | EditorSelectableFlags::AllowDoubleClick } );
                        if ( EditorInputGUI::wasItemDoubleClicked() )
                            openPath = shownPath;
                        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "OpenOnDoubleClick" ) );
                        ImGui::TableSetColumnIndex( 1 );
                        ImGui::Text( "%u", reference._line );
                    }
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
            if ( request._type == ContentBrowserRequestType::Rename )
                beginRename( request._absolutePath );
            else if ( request._type == ContentBrowserRequestType::Delete )
                requestDeleteAsset( request._absolutePath );
            else
                showReferences( request._absolutePath, request._type == ContentBrowserRequestType::ShowDependencies );
        }
    }

    void ContentBrowserPanel::drawContent()
    {
        // 폴더 이동: 마우스 뒤로 · 앞으로 단추(창 위에서)와 창 액션(`Editor.Panel.content_browser` 의 Alt+Left · Backspace · Alt+Right).
        // 이름 바꾸기 · 복제 · 지우기는 `asset.*` 명령이라 입력 계층이 실행한다.
        const EditorPointerState pointer  = EditorInputGUI::getPointerState();
        const bool               bHovered = ImGui::IsWindowHovered( ImGuiHoveredFlags_RootAndChildWindows );
        const bool               bBack    = ( bHovered && pointer.wasPressed( MouseButton::X1 ) ) || EditorInputGUI::wasActionTriggered( EditorInputAction::ContentBrowserNavigateBack );
        const bool               bForward = ( bHovered && pointer.wasPressed( MouseButton::X2 ) ) || EditorInputGUI::wasActionTriggered( EditorInputAction::ContentBrowserNavigateForward );
        if ( bBack )
            _model.navigateBack();
        else if ( bForward )
            _model.navigateForward();

        _lastFallbackGlyphCount = _fallbackGlyphCount;
        _fallbackGlyphCount     = 0;
        _lastRoundImageCount    = _roundImageCount;
        _roundImageCount        = 0;
        _lastRenderedImageCount = _renderedImageCount;
        _renderedImageCount     = 0;
        _thumbnailCache.update();
        // 임포트가 도는 동안은 색인이 엔진의 다시 읽기(임포트가 끝나야 돈다)보다 앞설 수 있다 — 옛 내용으로 그려 새 다이제스트를 적지 않게 렌더를 시작하지 않는다.
        const uint64 sourceRevision = ContentBrowserViewModel::isImportBusy() ? 0 : _model.getPreviewSourceRevision();
        _renderedThumbnailCache.update( sourceRevision, ContentBrowserViewModel::getReferenceIndex(), MonotonicClock::now() );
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
        // 이번 그리기에서 처음 보인 카드도 센다 — 렌더는 다음 프레임의 `update` 가 시작하므로 그 프레임이 와야 한다.
        if ( _renderedThumbnailCache.hasPendingJobs() )
            requestAnimationFrame();
    }

    void ContentBrowserPanel::drawToolbar()
    {
        if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
        {
            drawNavigationControls();
            drawViewControls();
            drawFileControls();
        }
    }

    void ContentBrowserPanel::drawNavigationControls()
    {
        // 뒤로 · 앞으로는 화살표 아이콘 단추다(글자 "<" · ">" 대신 — 언리얼 · 유니티 브라우저의 이동 화살표). 갈 곳이 없으면 막고 툴팁은 그대로 보인다.
        EditorWidgets::ButtonDesc backButton{ EditorButtonType::Icon, "##cb_nav_back", false, SW_EDITOR_ICON( "ArrowLeft" ), SW_LOCKEY( "EditorContentBrowser", "NavigateBack" ) };
        backButton._pDisabledReason = _model.canNavigateBack() ? nullptr : "";
        if ( EditorWidgets::drawButton( backButton ) )
            _model.navigateBack();

        ImGui::SameLine();
        EditorWidgets::ButtonDesc forwardButton{ EditorButtonType::Icon, "##cb_nav_forward", false, SW_EDITOR_ICON( "ArrowRight" ), SW_LOCKEY( "EditorContentBrowser", "NavigateForward" ) };
        forwardButton._pDisabledReason = _model.canNavigateForward() ? nullptr : "";
        if ( EditorWidgets::drawButton( forwardButton ) )
            _model.navigateForward();

        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Plus" ), SW_LOCKEY( "EdButton", "Add" ), "Add" ), SW_LOCKEY( "EditorContentBrowser", "AddAsset" ) ) ) )
            EditorInputGUI::openPopup( "##cb_add" );
        EditorAutomationTags::record( "contentBrowser.add" );
        drawAddMenu();

        _syncedAssetID                  = ContentBrowserViewModel::findMainSelectionAssetID(); // 메인 씬 칸만 따른다(미리보기 창의 선택은 아니다)
        const utf8* const pFindSelected = SW_LOCKEY( "EditorContentBrowser", "FindSelected" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _syncedAssetID.empty() );
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Locate" ), pFindSelected, "FindSelected" ),
                                                                                      SW_LOCKEY( "EditorContentBrowser", "FindSelectedTip" ) ) ) &&
                 _model.revealAsset( _syncedAssetID ) == false )
                SW_LOG_WARNING_ID( "ContentBrowser.FindSelectedNotOnDisk", "'%#' has no loose file to show (it lives only in a cooked pack)", _syncedAssetID.c_str() );
        }
        EditorAutomationTags::record( "contentBrowser.findSelected" );

        ImGui::SameLine();
        constexpr float32 kSearchColumns = 23.0f; ///< 검색 칸의 글자 칸 수
        EditorWidgets::drawSearchField( "##cb_search", _searchBuffer, SW_LOCKEY( "EditorContentBrowser", "SearchHint" ), EditorWidth::columns( kSearchColumns ), false, "contentBrowser.search" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "SearchTooltip" ) );
    }

    void ContentBrowserPanel::drawViewControls()
    {
        ImGui::SameLine();
        ContentBrowserViewModel::TypeFilter& typeFilter = _model.getTypeFilter();
        typeFilter.sync();
        const vector<EditorAssetBrowserFilter>& listFilter = typeFilter.getFilters();
        EditorChrome::setNextItemWidthColumns( ContentBrowserPanelInternal::kTypeFilterColumns );
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##cb_type", typeFilter.getSelectedLabel() ) )
        {
            // 줄마다 그 종류의 아이콘을 앞에 둔다(All · Other 는 일반 파일 아이콘) — 종류 등록의 아이콘 하나가 타일 · 목록 · 필터에 같이 보인다.
            for ( uint32 filterButtonIndex = 0; filterButtonIndex < static_cast<uint32>( listFilter.size() ); ++filterButtonIndex )
            {
                const EditorAssetBrowserFilter& filter    = listFilter[filterButtonIndex];
                const bool                      bSelected = ( typeFilter.getSelectedIndex() == filterButtonIndex );
                if ( EditorWidgets::drawSelectable( { EditorThemeUtil::makeIconLabel( EditorThemeUtil::getAssetTypeIcon( filter._type ), filter._pLabel ), bSelected } ) )
                    typeFilter.select( filterButtonIndex );
                if ( bSelected )
                    ImGui::SetItemDefaultFocus();
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "TypeFilter" ) );

        // 타일 · 목록 전환은 아이콘 토글 둘이다(Godot 파일 독과 같은 자리). 켜진 쪽은 중립 단계 바탕이고 이름은 툴팁에 있다.
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Icon, "##cb_view_tiles", _viewMode == ViewMode::Tiles, SW_EDITOR_ICON( "ViewTiles" ), SW_LOCKEY( "EditorContentBrowser", "TilesView" ) } ) )
            _viewMode = ViewMode::Tiles;
        EditorAutomationTags::record( "contentBrowser.view.tiles" );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Icon, "##cb_view_list", _viewMode == ViewMode::List, SW_EDITOR_ICON( "ViewList" ), SW_LOCKEY( "EditorContentBrowser", "ListView" ) } ) )
            _viewMode = ViewMode::List;
        EditorAutomationTags::record( "contentBrowser.view.list" );

        if ( _viewMode == ViewMode::Tiles )
        {
            ImGui::SameLine();
            EditorChrome::setNextItemWidthColumns( ContentBrowserPanelInternal::kTileSliderColumns );
            EditorWidgets::sliderFloat( SW_WIDGET_ID( "##cb_tile" ), &_tileSize, ContentBrowserPanelInternal::kMinTileSize, ContentBrowserPanelInternal::kMaxTileSize, "%.0f" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorContentBrowser", "TileSize" ) );
        }
    }

    void ContentBrowserPanel::drawFileControls()
    {
        ImGui::SameLine();
        const bool bCanImport     = _model.canImport();
        bool       bImportClicked = false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bCanImport == false );
            bImportClicked                         = EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Import" ), SW_LOCKEY( "EdText", "Import" ), "Import" ) } );
        }
        EditorWidgets::drawTooltip( bCanImport ? SW_LOCKEY( "EditorContentBrowser", "Import" ) : SW_LOCKEY( "EditorContentBrowser", "ImportNeedsFolder" ) );
        if ( bImportClicked )
            _model.importFilesFromDialog();

        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Refresh" ), SW_LOCKEY( "EdVerb", "Refresh" ), "Refresh" ),
                                                                                  SW_LOCKEY( "EditorContentBrowser", "Refresh" ) ) ) )
            _model.refreshAll();
    }

    void ContentBrowserPanel::drawSourcesSection()
    {
        editor::EditorChrome::SectionDesc sourcesDesc{};
        sourcesDesc._pID       = "##cb_sources";
        sourcesDesc._childSize = EditorSize{ EditorWidth::columns( ContentBrowserPanelInternal::kSourceListColumns ), EditorHeight::inherit() }; // 출처 이름 목록이라 글자 칸 수
        // 오른쪽 Assets 영역과 같은 높이로 맞춰서 아래의 개수 행(drawCountLabel)이 창 안에 남게 한다. 높이가 0(남은 전부)이면 그 행이 창 밖으로 밀려 패널 전체가 스크롤된다.
        sourcesDesc._flags              = editor::EditorSectionFlags::Border | editor::EditorSectionFlags::ResizeX | editor::EditorSectionFlags::FillRemaining;
        const ScopedEditorChild sources = EditorChrome::beginSection( sourcesDesc );

        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdWidget", "Favorites" ) );
        const vector<ContentBrowserFavorite>& listFavorite       = _model.loadFavorites();
        const vector<AbsolutePath>&           listFavoriteFolder = _model.getFavoriteFolders(); // 루트를 읽을 때 한 번 푼다(그릴 때마다 디스크를 찾지 않는다)
        for ( size_t favoriteIndex = 0; favoriteIndex < listFavorite.size() && favoriteIndex < listFavoriteFolder.size(); ++favoriteIndex )
        {
            const ContentBrowserFavorite& favorite     = listFavorite[favoriteIndex];
            const AbsolutePath&           favoritePath = listFavoriteFolder[favoriteIndex];
            const bool                    bSelected    = favoritePath.isSamePath( _model.getSelectedFolderPath() );

            const ScopedEditorID idScope( static_cast<int32>( favoriteIndex ) );
            if ( EditorWidgets::drawSelectable( { EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Star" ), favorite._label.c_str() ), bSelected } ) )
            {
                vector<ContentBrowserBreadcrumb> listBreadcrumb;
                ContentBrowserBreadcrumb::makeFavoriteTrail( favorite._label, favoritePath, listBreadcrumb );
                _model.selectFolder( favoritePath, listBreadcrumb );
            }
        }

        ImGui::Separator();
        drawCollectionsSection();
        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EdWidget", "Sources" ) );

        for ( const ContentBrowserViewModel::Root& root : _model.getRoots() )
        {
            drawFolderTreeNode( root._absolutePath, root._displayName, 0 );
        }

        if ( _model.getRoots().empty() )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorContentBrowser", "NoContentRoots" ) );
    }

    void ContentBrowserPanel::drawFolderTreeNode( const AbsolutePath& folderPath, string_view label, int32 depth )
    {
        const AbsolutePath& absPath   = folderPath;
        const bool          bSelected = absPath.isSamePath( _model.getSelectedFolderPath() );

        const bool bDefaultOpen = depth == 0;

        // 하위 폴더는 처음 그릴 때 한 번만 디스크에서 읽는다. Refresh 와 파일 감시가 캐시를 비운다. 참조는 재귀 중에도 유효하다.
        const vector<AbsolutePath>& listChild     = _model.loadChildFolders( absPath );
        const bool                  bHasChildDirs = listChild.empty() == false;

        const ScopedEditorID idScope( absPath.c_str() );
        {
            const utf8*                             pFolderIcon = EditorThemeUtil::getFolderIcon( bDefaultOpen );
            fixed_string<constant::buffer::kMax256> labelWithIcon;
            formatstring( labelWithIcon, "%#  %#", pFolderIcon, label );
            EditorWidgets::TreeNodeDesc desc{ EditorTreeNodeType::Node, labelWithIcon.c_str(), EditorTreeNodeFlags::OpenOnArrow | EditorTreeNodeFlags::SpanAvailWidth };
            if ( bDefaultOpen )
                desc._flags |= EditorTreeNodeFlags::DefaultOpen;
            desc._bSelected         = bSelected;
            desc._bLeaf             = bHasChildDirs == false;
            const Color folderColor = EditorThemeUtil::getFolderColor();
            // 글자색은 노드 줄에만 건다(자식 줄은 기본 색) — 범위를 람다 안에서 닫는다
            const ScopedEditorTreeNode node = [&desc, &folderColor]
            {
                const ScopedEditorStyle textColor{
                    { ImGuiCol_Text, folderColor.withAlpha( 1.0f ) }
                };
                return EditorWidgets::drawTreeNode( desc );
            }();
            if ( EditorAutomationTags::isEnabled() )
                EditorAutomationTags::recordFormat( "contentBrowser.folder.%#", EditorPaths::getAssetPaths().toAssetID( absPath ) );
            acceptMoveDrop( absPath );

            if ( EditorInputGUI::wasItemClicked() && ImGui::IsItemToggledOpen() == false )
                _model.openFolder( absPath );

            if ( node.isOpen() && bHasChildDirs )
            {
                for ( const AbsolutePath& child : listChild )
                {
                    drawFolderTreeNode( child, PathUtil::getFileNamePart( child.str() ), depth + 1 );
                }
            }
        }
    }

    void ContentBrowserPanel::drawAssetView()
    {
        // 엔트리를 복사하지 않는다. `AssetEntry` 는 `string` 이 네 개라서 복사하면 애셋이
        // 수백 개일 때 프레임마다 문자열 수천 개를 복사한다. 이 목록을 쓰는 두 곳은 읽기만 하므로 포인터로
        // 충분하고, 버퍼도 멤버로 두면 첫 프레임 이후로는 할당이 없다.
        const vector<const AssetEntry*>& listVisible = _model.collectVisibleEntries( _searchBuffer.view() );

        editor::EditorChrome::SectionDesc assetsDesc{};
        assetsDesc._pID   = "##cb_assets";
        assetsDesc._flags = editor::EditorSectionFlags::Border | editor::EditorSectionFlags::FillRemaining;
        {
            const ScopedEditorChild assets = EditorChrome::beginSection( assetsDesc );
            // OS 파일 놓기를 받는 영역 — 시나리오가 놓을 자리(`contentBrowser.assetView`)도 이것이다.
            const ImVec2 viewMin = ImGui::GetWindowPos();
            _assetViewMin        = float2{ viewMin.x, viewMin.y };
            _assetViewMax        = float2{ viewMin.x + ImGui::GetWindowSize().x, viewMin.y + ImGui::GetWindowSize().y };
            EditorAutomationTags::recordRect( "contentBrowser.assetView", _assetViewMin, _assetViewMax );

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
            const bool             bCanFillFolder = _model.canImport() && _model.isFolderRefreshPending() == false;
            if ( listVisible.empty() && filter.isActive() )
                EditorWidgets::drawNoSearchResultHint( filter.getText() );
            else if ( listVisible.empty() && bCanFillFolder )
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
        _listFolderDropRect.push_back( FolderDropRect{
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
            for ( const FolderDropRect& rect : _listFolderDropRect )
            {
                if ( isInside( point, rect._min, rect._max ) )
                    return rect._folderAbs;
            }
            return _model.getSelectedFolderPath();
        };

        // 끄는 동안(능력 Hover 인 창): 에셋 영역 위면 놓을 자리를 보인다. 폴더 위면 그 폴더, 아니면 영역 전체를 강조한다(데이터 · 선택 색, R11, taste app-screens).
        float2     hoverPosition{};
        const bool bHoverInView = EditorFileDrop::tryGetHover( hoverPosition ) && isInside( hoverPosition, _assetViewMin, _assetViewMax );
        if ( bHoverInView && _model.canImport() )
        {
            ImDrawList*   pDrawList   = ImGui::GetForegroundDrawList();
            const ImU32   color       = EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Accent" ) );
            const float32 thickness   = ContentBrowserPanelInternal::kDropOutlineThickness;
            float2        minPosition = _assetViewMin;
            float2        maxPosition = _assetViewMax;
            for ( const FolderDropRect& rect : _listFolderDropRect )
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
        const bool bImport = EditorWidgets::drawEmptyState( SW_EDITOR_ICON( "FolderOpen" ), SW_LOCKEY( "EditorContentBrowser", "EmptyFolder" ), EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdText", "Import" ), "ImportEmptyFolder" ) );
        EditorAutomationTags::record( "contentBrowser.emptyFolderImport" );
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

            const ScopedEditorID idScope( static_cast<int32>( breadcrumbIndex ) );
            const bool           bIsLast = ( breadcrumbIndex + 1 == listBreadcrumb.size() );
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
            else if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, breadcrumb._label.c_str() } ) )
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
        const int32   columns    = MathUtil::max( static_cast<int32>( ( panelWidth + paddingX ) / ( cell + paddingX ) ), 1 );

        const int32 itemCount = static_cast<int32>( listVisible.size() );
        const int32 rowCount  = ( itemCount + columns - 1 ) / columns;
        // 버튼과 이름 행이다. 셀 높이에 이름 줄 수를 더한 크기이며, drawClampedLabel 은 항상 그 줄 수만큼 공간을 잡는다
        const float32 rowHeight = cell + ImGui::GetTextLineHeight() * static_cast<float32>( ContentBrowserPanelInternal::kTileLabelLineCount ) +
                                  ImGui::GetStyle().ItemSpacing.y + paddingY;

        const bool bHasSyncedAsset = _syncedAssetID.empty() == false;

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

                    const AssetEntry&    entry = *listVisible[static_cast<size_t>( index )];
                    const ScopedEditorID idScope( entry._absolutePath.c_str() );

                    if ( column > 0 )
                        ImGui::SameLine();

                    const bool  bSelected = _model.isSelected( entry, true );
                    const Color accent    = SW_THEME_COLOR( "Base", "Accent" );
                    const Color frameBg   = SW_THEME_COLOR( "Base", "FrameBg" );
                    {
                        const ScopedEditorStyle colors{
                            {       ImGuiCol_Button, bSelected ? accent.withAlpha( 0.40f ) : frameBg.withAlpha( entry._ownerSourceID.empty() ? 0.60f : 0.30f )}, // 하위 에셋은 옅은 바탕(유니티 하위 에셋 띠)
                            {ImGuiCol_ButtonHovered,                                                                                 accent.withAlpha( 0.60f )}
                        };

                        {
                            const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
                            const ImVec2             cursor     = ImGui::GetCursorScreenPos();
                            const bool               bPressed   = EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( "##tile", EditorSize::measured( cell, cell ) ) );
                            handleEntryInteraction( entry, bPressed, Requirement::Optional );

                            ImDrawList*       pDrawList = ImGui::GetWindowDrawList();
                            constexpr float32 kInset    = 6.0f;
                            drawAssetThumbnail( pDrawList, float2{ cursor.x + kInset, cursor.y + kInset },
                                                float2{ cursor.x + cell - kInset, cursor.y + cell * ContentBrowserPanelInternal::kThumbnailHeightRatio }, entry );

                            drawSourceControlBadge( pDrawList, float2{ cursor.x + cell - kInset, cursor.y + kInset }, entry );
                            // 메인 씬에서 고른 오브젝트의 애셋은 테두리 하나(고른 타일의 채움과 겹쳐도 구분된다 — 언리얼 Sync to Content Browser · 유니티 Ping 의 표시).
                            const bool bSyncedAsset = bHasSyncedAsset && entry._bIsFolder == false && PathUtil::isSameAssetID( entry._relativePath, _syncedAssetID );
                            if ( bSyncedAsset )
                            {
                                constexpr EditorPx kSelectionOutline{ 2.0f };
                                pDrawList->AddRect( cursor, ImVec2( cursor.x + cell, cursor.y + cell ), EditorColorUtil::toImU32( accent ), 0.0f, 0, kSelectionOutline.toScreen() );
                                EditorAutomationTags::record( "contentBrowser.synced" );
                            }

                            if ( _model.isRenaming( entry ) )
                            {
                                drawRenameField( cell );
                            }
                            else
                            {
                                const float32 toggleWidth = drawSubAssetToggle( entry );
                                EditorWidgets::drawClampedLabel( entry._name, EditorWidth::measured( cell - toggleWidth ), ContentBrowserPanelInternal::kTileLabelLineCount );
                            }
                        }
                    }
                }
            }
        }
    }

    void ContentBrowserPanel::handleEntryInteraction( const AssetEntry& entry, bool bPressed, Requirement dragItemID )
    {
        if ( bPressed )
            _model.selectAsset( entry );
        if ( EditorInputGUI::wasItemDoubleClicked() ) // 단추는 놓을 때 눌린다 — 두 번째 누름의 프레임에는 bPressed 가 아니다
            _model.openAsset( entry );
        EditorAutomationTags::recordFormat( "contentBrowser.asset.%#", entry._name );
        drawEntryTooltip( entry );
        drawAssetContextMenu( entry );
        // 폴더도 끌기 원본이다(폴더째 옮기기 — 언리얼 콘텐츠 브라우저와 같다). 폴더는 놓을 자리이기도 하다
        EditorInputGUI::beginDragSource( EditorInputGUI::DragSourceDesc::ofAsset( entry._relativePath.c_str(), dragItemID ) );
        if ( entry._bIsFolder == false )
            return;
        recordFolderDropRect( entry );
        acceptMoveDrop( entry._absolutePath );
    }

    float32 ContentBrowserPanel::drawSubAssetToggle( const AssetEntry& entry )
    {
        if ( entry._subAssetCount == 0 )
            return 0.0f;
        const bool bExpanded = _model.isSubAssetsExpanded( entry );
        if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::arrow( "##subassets", bExpanded ? ImGuiDir_Left : ImGuiDir_Right ) ) )
            _model.toggleSubAssets( entry._absolutePath );
        EditorAutomationTags::recordFormat( "contentBrowser.subAssets.%#", entry._name );
        ImGui::SameLine();
        return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
    }

    void ContentBrowserPanel::drawListView( const vector<const AssetEntry*>& listVisible )
    {
        constexpr ImGuiTableFlags flags =
            ImGuiTableFlags_Borders | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp; // 줄 전체가 고르기다 — 몸의 칸 경계가 누름을 먹지 않게 칸 폭은 머리에서만 끈다

        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##cb_list",
                                                                              {
                                                                                  { "Name", ImGuiTableColumnFlags_WidthStretch },
                                                                                  EditorWidgets::TableColumn::fixed( "Type", EditorWidth::px( EditorPx{ ContentBrowserPanelInternal::kTypeColumnWidth }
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
                    const AssetEntry&    entry = *listVisible[static_cast<size_t>( itemIndex )];
                    const ScopedEditorID idScope( entry._absolutePath.c_str() );
                    ImGui::TableNextRow();

                    const bool bEntrySelected = _model.isSelected( entry, false );
                    ImGui::TableSetColumnIndex( 0 );
                    const ContentBrowserPanelInternal::EntryType type      = ContentBrowserPanelInternal::findEntryType( entry );
                    const bool                                   bHasBadge = ContentBrowserViewModel::getSourceControlBadge( entry ) != ContentBrowserViewModel::SourceControlBadge::None;
                    fixed_string<constant::buffer::kMax256>      nameWithIcon;
                    formatstring( nameWithIcon, "%#  %#%#%#", type._pIcon, entry._name, bHasBadge ? "  " : "", bHasBadge ? SW_EDITOR_ICON( "Lock" ) : "" );
                    // 원본은 펼침 화살표를 앞에 두고(행보다 먼저 그려 누름을 먼저 받는다), 하위 에셋은 들여 쓴다(스타일의 들여쓰기 폭)
                    drawSubAssetToggle( entry ); // 이름 칸은 늘어나므로 화살표 폭을 빼지 않는다
                    const auto drawNameRow = [&]
                    {
                        const ScopedEditorStyle textColor{
                            { ImGuiCol_Text, type._color }
                        };
                        return EditorWidgets::drawSelectable( { nameWithIcon.c_str(), bEntrySelected, EditorSelectableFlags::SpanAllColumns | EditorSelectableFlags::AllowDoubleClick } );
                    };
                    bool bSelected = false;
                    if ( entry._ownerSourceID.empty() )
                    {
                        bSelected = drawNameRow();
                    }
                    else
                    {
                        const ScopedEditorChrome indentScope = EditorChrome::beginIndent( EditorPx{ 0.0f } );
                        bSelected                            = drawNameRow();
                    }
                    handleEntryInteraction( entry, bSelected, Requirement::Required );
                    if ( _model.isRenaming( entry ) )
                    {
                        ImGui::SameLine();
                        drawRenameField( 0.0f );
                    }

                    ImGui::TableSetColumnIndex( 1 );
                    ImGui::TextColored( EditorColorUtil::toImVec4( type._color ), "%s", type._pLabel );

                    ImGui::TableSetColumnIndex( 2 );
                    ImGui::TextUnformatted( entry._relativePath.c_str() );
                }
            }
        }
    }
} // namespace sw::editor
