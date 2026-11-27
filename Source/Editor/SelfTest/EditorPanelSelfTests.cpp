#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Commands/Asset/EditorFolderListing.h"
#include "Editor/Common/Commands/Asset/EditorToolAssetCommands.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanelTitles.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Workspace/EditorContext.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Common/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Panels/Animation/AnimationRewindPanel.h"
#include "Editor/Panels/ContentBrowser/ContentBrowserPanel.h"
#include "Editor/Panels/DataTable/DataTablePanel.h"
#include "Editor/Panels/GlobalVariables/GlobalVariablesPanel.h"
#include "Editor/Panels/InputMap/InputMapPanel.h"
#include "Editor/Panels/MapCheck/MapCheckPanel.h"
#include "Editor/Panels/RenderTarget/RenderTargetPanel.h"
#include "Editor/Panels/Scene/HistoryPanel.h"
#include "Editor/Panels/Scene/SceneViewPanel.h"
#include "Editor/Panels/UserSettings/UserSettingsPanel.h"
#include "Editor/SelfTest/EditorSelfTest.h"

#include "Engine/Config/GameConfig.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Serialization/Dev/SceneValidationIssuesSubsystem.h"
#include "Engine/Object/GameObject/Serialization/ObjectValidation.h"
#include "Engine/Reflection/ReflectionValidation.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 콘텐츠 브라우저, 도구 창, 오버레이의 결함 재현 테스트입니다.
         * @details 테스트가 디스크에 만드는 테스트 폴더는 끝나는 단계에서 지운다. 실패로 일찍 끝나도 같은 정리 단계를 거친다.
         */
        struct EditorSelfTestPanelCasesInternal
        {
            static constexpr const utf8* kContentBrowserPanelID    = ContentBrowserPanel::kPanelID;
            static constexpr const utf8* kContentBrowserPanelTitle = ContentBrowserPanel::kPanelTitle;
            static constexpr const utf8* kProbeFolderID            = "scratch/editorselftest"; ///< 테스트 폴더(작업 도메인 — 실행 뿌리 아래). 끝나면 지운다
            static constexpr uint32      kMaxWaitStepCount         = 180;                      ///< 폴더 목록(워커)과 파일 감시를 기다리는 최대 프레임 수

            /** @brief 콘텐츠 브라우저 테스트의 진행 상태입니다. */
            struct ContentBrowserTestState
            {
                /** @brief 테스트 폴더를 비운 채 새로 만들고 그 안에 파일 하나를 씁니다. */
                bool makeProbeFolder( const utf8* pFileName )
                {
                    // 추적하지 않는 작업 도메인(scratch)에 쓴다 - 예전에는 활성 게임 팩(추적 원본) 아래에 써, 시나리오의 쓰기 게이트가 거절했고 죽은 실행은 저장소에 폴더를 남겼다.
                    // 작업 도메인은 이 프로세스의 실행 뿌리 아래라(`AssetPaths::getScratchFolderPath`) 백엔드마다 나란히 도는 실행이 서로의 폴더를 지우지 않는다.
                    _folderAbs = AssetPaths::getScratchFolderPath().getParent().join( kProbeFolderID ); // id 는 작업 도메인(`scratch/…`)이다
                    if ( FileUtil::removeDirectory( _folderAbs ).has_value() == false )                 // 앞 실행이 남긴 폴더다
                        return false;
                    if ( FileUtil::ensureDirectoryExists( _folderAbs ).has_value() == false )
                        return false;
                    return FileUtil::writeTextFile( _folderAbs.join( pFileName ), "editor self test" ).has_value();
                }
                /** @brief 테스트 폴더를 지우고 상태를 비웁니다. */
                void removeProbeFolder( EditorSelfTestContext& context )
                {
                    if ( _folderAbs.empty() == false )
                        (void)context.expect( FileUtil::removeDirectory( _folderAbs ).has_value(), "could not remove the self test folder" );
                    *this = ContentBrowserTestState{};
                }
                /** @brief 다음 단계로 넘어갑니다. 기다림 한도는 새 단계의 시작부터 셉니다. */
                void enterPhase( uint32 phase, uint32 stepIndex )
                {
                    _phase          = phase;
                    _phaseStartStep = stepIndex;
                }
                /** @brief 지금 단계가 기다림 한도를 넘었으면 true 입니다. */
                bool hasPhaseTimedOut( uint32 stepIndex ) const
                {
                    return stepIndex - _phaseStartStep > kMaxWaitStepCount;
                }
                static EditorSelfTestStep runDeleteRefreshesTheList( EditorSelfTestContext& context )
                {
                    constexpr uint32      kPhaseWaitListing = 1;
                    constexpr uint32      kPhaseWaitDeleted = 2;
                    constexpr uint32      kPhaseWaitAdded   = 3;
                    constexpr uint32      kPhaseCleanup     = 4;
                    constexpr const utf8* kDeletedFileName  = "probe.txt";
                    constexpr const utf8* kAddedFileName    = "added.txt";

                    ContentBrowserTestState& probe     = context.getTestState<ContentBrowserTestState>();
                    const uint32             stepIndex = context.getStepIndex();
                    ContentBrowserPanel*     pPanel    = findVisibleContentBrowser( context );
                    if ( pPanel == nullptr )
                        probe.enterPhase( kPhaseCleanup, stepIndex );

                    if ( stepIndex == 0 && pPanel != nullptr )
                    {
                        if ( context.expect( probe.makeProbeFolder( kDeletedFileName ), "could not write the self test folder" ) == false )
                        {
                            probe.removeProbeFolder( context );
                            return EditorSelfTestStep::Done;
                        }
                        pPanel->openFolder( probe._folderAbs );
                        probe.enterPhase( kPhaseWaitListing, stepIndex );
                        return EditorSelfTestStep::Continue;
                    }

                    switch ( probe._phase )
                    {
                        case kPhaseWaitListing:
                        {
                            if ( pPanel->getEntryCount() != 1 || pPanel->isFolderRefreshPending() )
                            {
                                if ( probe.hasPhaseTimedOut( stepIndex ) )
                                {
                                    fixed_string<constant::buffer::kMax512> text;
                                    formatstring( text.data(), text.capacity(), "the self test folder listing never arrived (entries %#, refresh pending %#, folder %#)", pPanel->getEntryCount(),
                                                  pPanel->isFolderRefreshPending(), probe._folderAbs.str() );
                                    (void)context.expect( false, text.c_str() );
                                    probe.enterPhase( kPhaseCleanup, stepIndex );
                                }
                                return EditorSelfTestStep::Continue;
                            }
                            // 우클릭 Delete 와 같은 경로로 확인 모달을 열고 확인한다.
                            pPanel->requestDeleteAsset( probe._folderAbs.join( kDeletedFileName ) );
                            (void)context.expect( pPanel->confirmDeleteAsset(), "confirming the delete did not delete the asset" );
                            // 파일 감시도 같은 변경을 알리지만 프레임이 지난 뒤다. 지운 직후 바로 다시 읽어야 한다.
                            (void)context.expect( pPanel->isFolderRefreshPending(), "deleting an asset did not refresh the folder listing" );
                            probe.enterPhase( kPhaseWaitDeleted, stepIndex );
                            return EditorSelfTestStep::Continue;
                        }
                        case kPhaseWaitDeleted:
                        {
                            if ( pPanel->getEntryCount() != 0 || pPanel->isFolderRefreshPending() )
                            {
                                if ( probe.hasPhaseTimedOut( stepIndex ) )
                                {
                                    (void)context.expect( false, "the deleted asset stayed in the list" );
                                    probe.enterPhase( kPhaseCleanup, stepIndex );
                                }
                                return EditorSelfTestStep::Continue;
                            }
                            // 에디터 밖(탐색기, git)의 변경을 흉내 낸다. 패널을 건드리지 않고 파일만 쓴다.
                            (void)context.expect( FileUtil::writeTextFile( probe._folderAbs.join( kAddedFileName ), "editor self test" ).has_value(),
                                                  "could not write the added file" );
                            probe.enterPhase( kPhaseWaitAdded, stepIndex );
                            return EditorSelfTestStep::Continue;
                        }
                        case kPhaseWaitAdded:
                        {
                            if ( pPanel->getEntryCount() != 1 )
                            {
                                if ( probe.hasPhaseTimedOut( stepIndex ) )
                                {
                                    (void)context.expect( false, "a file added outside the editor did not show up (file watch)" );
                                    probe.enterPhase( kPhaseCleanup, stepIndex );
                                }
                                return EditorSelfTestStep::Continue;
                            }
                            probe.enterPhase( kPhaseCleanup, stepIndex );
                            return EditorSelfTestStep::Continue;
                        }
                        default:
                        {
                            break;
                        }
                    }
                    probe.removeProbeFolder( context );
                    return EditorSelfTestStep::Done;
                }

            private:
                AbsolutePath _folderAbs{};
                uint32       _phase{ 0 };
                uint32       _phaseStartStep{ 0 };
            };

            /** @brief 콘텐츠 브라우저를 열고 그 탭이 보이게 합니다. 도킹 탭이 가려져 있으면 그리기가 실행되지 않습니다. */
            static ContentBrowserPanel* findVisibleContentBrowser( EditorSelfTestContext& context )
            {
                EditorContext& editorContext = editor::getSubsystem<EditorContext>();
                (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kContentBrowserPanelID, true );
                ContentBrowserPanel* pPanel = editorContext.getSubsystem<EditorPanelRegistrySubsystem>().findPanel<ContentBrowserPanel>();
                if ( context.expect( pPanel != nullptr, "no content browser panel" ) == false )
                    return nullptr;
                ImGui::SetWindowFocus( EditorPanelTitles::makeWindowID( kContentBrowserPanelTitle ).c_str() );
                return pPanel;
            }

            // ------------------------------------------------------------------------------
            // contentBrowser.deleteRefreshesTheList: 삭제는 확인을 거쳐 지우고 목록에서 바로 빠진다. 에디터 밖에서 추가한 파일은 파일 감시로 목록에 들어온다
            // ------------------------------------------------------------------------------

            // ------------------------------------------------------------------------------
            // contentBrowser.treeDoesNotReadTheDiskEveryFrame: 폴더 트리는 처음 그릴 때만 하위 폴더를 디스크에서 읽는다. 프레임마다 읽으면 Debug 에서 16.8 ms 가 걸린다
            // ------------------------------------------------------------------------------
            /** @brief 폴더 트리 테스트의 진행 상태입니다. 앞 테스트가 지운 폴더의 파일 감시 이벤트가 캐시를 비울 수 있으므로 변경 번호가 멈출 때까지 기다립니다. */
            struct FolderTreeTestState
            {
                static EditorSelfTestStep runTreeDoesNotReadTheDiskEveryFrame( EditorSelfTestContext& context )
                {
                    constexpr uint32 kPhaseStability     = 0; ///< `Content/` 변경 번호가 멈추기를 기다린다
                    constexpr uint32 kPhaseWarmUp        = 1; ///< 캐시를 비우고 트리가 다시 그려지기를 기다린다(정지 대기)
                    constexpr uint32 kPhaseSteady        = 2; ///< 그 뒤의 프레임들은 디스크를 읽지 않아야 한다
                    constexpr uint32 kStabilityStepCount = 10;
                    constexpr uint32 kSteadyStepCount    = 10;
                    constexpr uint32 kMaxTotalStepCount  = 600;

                    FolderTreeTestState& probe         = context.getTestState<FolderTreeTestState>();
                    const uint32         stepIndex     = context.getStepIndex();
                    ContentBrowserPanel* pPanel        = findVisibleContentBrowser( context );
                    EditorContext&       editorContext = editor::getSubsystem<EditorContext>();
                    if ( pPanel == nullptr )
                        return EditorSelfTestStep::Done;
                    if ( stepIndex > kMaxTotalStepCount )
                    {
                        (void)context.expect( false, "the asset folder kept changing - could not measure the folder tree" );
                        return EditorSelfTestStep::Done;
                    }

                    // 변경 번호가 바뀌면 패널이 캐시를 비우므로 처음부터 다시 측정한다.
                    const uint64 contentSerial = editorContext.getSubsystem<AssetHotReloadSubsystem>().getContentChangeSerial();
                    if ( stepIndex == 0 || contentSerial != probe._contentSerial )
                    {
                        probe._contentSerial  = contentSerial;
                        probe._phase          = kPhaseStability;
                        probe._phaseStartStep = stepIndex;
                        return EditorSelfTestStep::Continue;
                    }

                    const uint32 phaseStepCount = stepIndex - probe._phaseStartStep;
                    switch ( probe._phase )
                    {
                        case kPhaseStability:
                        {
                            if ( phaseStepCount < kStabilityStepCount )
                                return EditorSelfTestStep::Continue;
                            pPanel->clearFolderTreeCache();
                            probe._scanCountAtStart = EditorFolderListing::getChildFolderScanCount();
                            probe._phase            = kPhaseWarmUp;
                            probe._phaseStartStep   = stepIndex;
                            return EditorSelfTestStep::WaitStable;
                        }
                        case kPhaseWarmUp:
                        {
                            probe._scanCountAfterWarmUp = EditorFolderListing::getChildFolderScanCount();
                            if ( context.expect( probe._scanCountAfterWarmUp > probe._scanCountAtStart, "the content browser folder tree was not drawn" ) == false )
                                return EditorSelfTestStep::Done;
                            probe._phase          = kPhaseSteady;
                            probe._phaseStartStep = stepIndex;
                            return EditorSelfTestStep::Continue;
                        }
                        default:
                        {
                            if ( phaseStepCount < kSteadyStepCount )
                                return EditorSelfTestStep::Continue;
                            (void)context.expect( EditorFolderListing::getChildFolderScanCount() == probe._scanCountAfterWarmUp,
                                                  "the folder tree read the disk again on later frames" );
                            return EditorSelfTestStep::Done;
                        }
                    }
                }

            private:
                uint64 _contentSerial{ 0 };
                uint64 _scanCountAtStart{ 0 };
                uint64 _scanCountAfterWarmUp{ 0 };
                uint32 _phase{ 0 };
                uint32 _phaseStartStep{ 0 };
            };

            // ------------------------------------------------------------------------------
            // contentBrowser.showsActivePackOnly: 게임 루트는 활성 팩(`GameConfig::_packRoot`) 하나이고, All packs 를 켜면 game/ 의 팩마다 하나다
            // ------------------------------------------------------------------------------
            /** @brief 테스트 앞의 "All packs" 스위치 상태입니다. 끝나면 되돌립니다. */
            struct ActivePackTestState
            {
                ActivePackTestState()
                    : _bWasShowingAllPacks{ SW_FALSE }
                {
                }

                static EditorSelfTestStep runShowsActivePackOnly( EditorSelfTestContext& context )
                {
                    const uint32         stepIndex = context.getStepIndex();
                    ContentBrowserPanel* pPanel    = findVisibleContentBrowser( context );
                    if ( pPanel == nullptr )
                        return EditorSelfTestStep::Done;
                    if ( stepIndex == 0 )
                    {
                        context.getTestState<ActivePackTestState>()._bWasShowingAllPacks = pPanel->isShowingAllPacks() ? SW_TRUE : SW_FALSE;
                        pPanel->setShowAllPacks( false );
                        return EditorSelfTestStep::WaitStable; // 루트는 다음 그리기에서 다시 만든다
                    }
                    if ( stepIndex == 1 )
                    {
                        const string& packRoot = editor::getSubsystem<const GameConfig>()._packRoot.get();
                        (void)context.expect( pPanel->hasRoot( packRoot ), "the active game pack is not a content root" );
                        (void)context.expect( pPanel->getGameRootCount() == 1, "the content browser lists game packs other than the active one" );
                        pPanel->setShowAllPacks( true );
                        return EditorSelfTestStep::WaitStable;
                    }

                    vector<string> listPackDomain;
                    (void)AssetPaths::collectGamePackDomains( editor::getSubsystem<AssetPaths>().getRootFolderPath(), listPackDomain ); // 없으면 아래 기대가 실패한다
                    (void)context.expect( listPackDomain.empty() == false && pPanel->getGameRootCount() == static_cast<uint32>( listPackDomain.size() ),
                                          "All packs does not list every game pack" );
                    pPanel->setShowAllPacks( context.getTestState<ActivePackTestState>()._bWasShowingAllPacks == SW_TRUE );
                    return EditorSelfTestStep::Done;
                }

            private:
                uint8 _bWasShowingAllPacks : 1;
            };

            // ------------------------------------------------------------------------------
            // mapCheck.selectsIssueObject: 결과 행을 누르면 그 오브젝트가 선택된다. 검증 결과는 SceneValidationIssuesSubsystem 의 표에 replaceIssues 로 넣는다
            // ------------------------------------------------------------------------------
            struct MapCheckTestState
            {
                static EditorSelfTestStep runMapCheckSelectsIssueObject( EditorSelfTestContext& context )
                {
                    constexpr const utf8* kObjectName = "MapCheckSelfTestObject";

                    EditorContext&     editorContext = editor::getSubsystem<EditorContext>();
                    GameObjectManager* pManager      = editor::getActiveObjectManager();
                    MapCheckTestState& probe         = context.getTestState<MapCheckTestState>();
                    const uint32       stepIndex     = context.getStepIndex();
                    if ( context.expect( pManager != nullptr, "no active scene" ) == false )
                        return EditorSelfTestStep::Done;
                    MapCheckPanel* pPanel = editorContext.getSubsystem<EditorPanelRegistrySubsystem>().findPanel<MapCheckPanel>();
                    if ( context.expect( pPanel != nullptr, "no map check panel" ) == false )
                        return EditorSelfTestStep::Done;

                    if ( stepIndex == 0 )
                    {
                        GameObject* pObject = pManager->createGameObject( hashed_string( kObjectName ) );
                        if ( context.expect( pObject != nullptr, "could not create the self test object" ) == false )
                            return EditorSelfTestStep::Done;
                        probe._objectID = pObject->getObjectID();
                        ValidationIssue issue{};
                        issue._message     = "self test issue";
                        issue._sourceLabel = kObjectName;
                        issue._typeName    = hashed_string( "sw::PointLightComponent" );
                        issue._severity    = ValidationSeverity::Error;
                        pManager->getSubsystem<SceneValidationIssuesSubsystem>().getLog().replaceIssues( probe._objectID, { issue } );
                        editor::getMainSceneSelection().clearObjectSelection();
                        (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( MapCheckPanel::kPanelID, true );
                        editorContext.getSubsystem<EditorWorkspaceSubsystem>().requestOpenPanel<MapCheckPanel>();
                        return EditorSelfTestStep::WaitStable; // 패널이 열리고 줄을 다시 만든다
                    }

                    // 오류가 먼저 나오고 이 테스트의 결과는 오류 하나다. 첫 오류 행들 중에서 이 오브젝트의 행을 누른다.
                    bool bSelected = false;
                    for ( uint32 rowIndex = 0; rowIndex < pPanel->getRowCount() && bSelected == false; ++rowIndex )
                    {
                        if ( pPanel->selectRowObject( rowIndex ) == false )
                            continue;
                        const GameObject* pPrimary = editor::getMainSceneSelection().getPrimaryObject();
                        bSelected                  = pPrimary != nullptr && pPrimary->getObjectID() == probe._objectID;
                    }
                    (void)context.expect( bSelected, "clicking the issue row did not select its object" );

                    pManager->getSubsystem<SceneValidationIssuesSubsystem>().getLog().removeSource( probe._objectID );
                    editor::getMainSceneSelection().clearObjectSelection();
                    GameObject* pObject = pManager->findGameObjectByID( probe._objectID );
                    if ( pObject != nullptr )
                        pManager->destroyGameObject( pObject );
                    (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( MapCheckPanel::kPanelID, false );
                    return EditorSelfTestStep::Done;
                }

            private:
                uint64 _objectID{ 0 };
            };

            // ------------------------------------------------------------------------------
            // prefab.ignoresOtherFocusedAssets: 프리팹이 아닌 오브젝트의 오버라이드를 모을 때 포커스된 머티리얼을 프리팹으로 읽지 않는다.
            // 프리팹으로 읽으면 Prefab Editor 가 `Missing <Prefab> root` 와 `Prefab source could not be loaded` 두 [Error] 를 남긴다.
            // ------------------------------------------------------------------------------
            static EditorSelfTestStep runPrefabIgnoresOtherFocusedAssets( EditorSelfTestContext& context )
            {
                constexpr const utf8* kFocusedMaterialPath = "engine/materials/defaultmaterial.material";
                constexpr const utf8* kFocusedPrefabPath   = "game/playground/prefabs/testprop.prefab.xml";

                EditorContext&     editorContext = editor::getSubsystem<EditorContext>();
                GameObjectManager* pManager      = editor::getActiveObjectManager();
                if ( context.expect( pManager != nullptr, "no active scene" ) == false )
                    return EditorSelfTestStep::Done;
                GameObject* pObj = pManager->createGameObject( hashed_string( "EditorSelfTestNotAPrefab" ) );
                if ( context.expect( pObj != nullptr, "could not create the probe object" ) == false )
                    return EditorSelfTestStep::Done;

                EditorWorkspaceSubsystem& workspace  = editorContext.getSubsystem<EditorWorkspaceSubsystem>();
                const string              savedFocus = workspace.getFocusedAssetPath();
                workspace.setFocusedAssetPath( kFocusedMaterialPath );

                string                     prefabPath;
                string                     instanceName;
                vector<PrefabOverrideItem> listOverride;
                vector<string>             listNestedPrefab;
                EditorToolAssetCommands::collectPrefabOverrides( pObj, {}, prefabPath, instanceName, listOverride, listNestedPrefab );
                (void)context.expect( prefabPath.empty(), "a focused material was taken as the prefab of a non-prefab object" );
                (void)context.expect( listOverride.empty(), "a non-prefab object has prefab overrides" );
                // 프리팹에 포커스가 있어도 그 프리팹의 인스턴스가 아닌 오브젝트는 비교하지 않는다 — 비교하면 "모두 적용" 이 이 오브젝트로 프리팹 파일을 덮었다.
                EditorToolAssetCommands::collectPrefabOverrides( pObj, kFocusedPrefabPath, prefabPath, instanceName, listOverride, listNestedPrefab );
                (void)context.expect( prefabPath == kFocusedPrefabPath, "a focused prefab is not shown" );
                (void)context.expect( instanceName.empty() && listOverride.empty(), "a non-prefab object was compared with the focused prefab" );
                (void)context.expect( EditorToolAssetCommands::applyPrefabOverridesToTemplate( pObj ) == false, "a non-prefab object was applied to a prefab" );

                workspace.setFocusedAssetPath( savedFocus.c_str() );
                pManager->destroyGameObject( pObj );
                return EditorSelfTestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // globalVariables.groupsStack: 모듈별 그룹 테이블은 자기 행 수만큼만 차지한다. 그룹 테이블이 혼자 스크롤하면 패널 높이를 다 차지해서
            // 다음 모듈이 바깥 스크롤 아래로 밀려난다. 이 프레임에 그려진 변수 테이블(Pin 에서 Reset 까지 다섯 열)이 둘 이상이고, 어느 것도 자기 스크롤 창이 없어야 한다.
            // ------------------------------------------------------------------------------
            static EditorSelfTestStep runGlobalVariableGroupsStack( EditorSelfTestContext& context )
            {
                constexpr const utf8* kPanelID      = GlobalVariablesPanel::kPanelID;
                constexpr uint32      kMaxStepCount = 30;

                EditorContext& editorContext = editor::getSubsystem<EditorContext>();
                const uint32   stepIndex     = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kPanelID, true );
                    return EditorSelfTestStep::Continue;
                }

                ImGuiContext& imguiContext = *ImGui::GetCurrentContext();
                uint32        tableCount{ 0 };
                uint32        scrollingTableCount{ 0 };
                for ( int32 tableIndex = 0; tableIndex < imguiContext.Tables.GetMapSize(); ++tableIndex )
                {
                    ImGuiTable* pTable            = imguiContext.Tables.TryGetMapData( tableIndex );
                    const bool  bNotMatchingTable = pTable == nullptr || pTable->LastFrameActive != imguiContext.FrameCount || pTable->ColumnsCount != 5;
                    if ( bNotMatchingTable )
                        continue;
                    const string_view firstName{ ImGui::TableGetColumnName( pTable, 0 ) };
                    const string_view lastName{ ImGui::TableGetColumnName( pTable, 4 ) };
                    if ( firstName != "Pin" || lastName != "Reset" )
                        continue;
                    ++tableCount;
                    if ( pTable->InnerWindow != pTable->OuterWindow )
                        ++scrollingTableCount;
                }
                if ( tableCount < 2 && stepIndex < kMaxStepCount )
                    return EditorSelfTestStep::Continue; // 패널이 처음 그려지기를 기다린다
                (void)context.expect( tableCount >= 2, "the global variables panel did not draw two module groups" );
                (void)context.expect( scrollingTableCount == 0, "a module group table scrolls on its own and takes the whole panel height" );
                (void)editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kPanelID, false );
                return EditorSelfTestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // panels.toolWindowsOpenAtAUsableSize: 기본 도킹이 없는 도구 창은 닫힌 채 시작하고, 열면 쓸 수 있는 크기로 주 뷰포트 안에 뜬다.
            // 크기를 정하지 않은 도구 창은 내용 크기로 열려서 Data Table 은 높이가 100 px 가 되고, User Settings 는 값 입력란의 폭이 0 이 된다. Input Map Editor 도 시작할 때 닫혀 있어야 한다.
            // 자체 테스트는 레이아웃을 저장하거나 복원하지 않으므로 이 실행에서 처음 만드는 창에 처음 크기가 적용된다.
            // ------------------------------------------------------------------------------
            // UI Preview 는 `.ui.xml` 에셋을 여는 패널이라(종류 `UIDocumentAsset`) 기본 배치가 다른 에셋 패널처럼 가운데 영역에 도킹한다 — 여기 넣지 않는다.
            static constexpr const utf8* kArrFloatingToolPanelID[] = { HistoryPanel::kPanelID, GlobalVariablesPanel::kPanelID, RenderTargetPanel::kPanelID,
                                                                       AnimationRewindPanel::kPanelID, DataTablePanel::kPanelID, InputMapPanel::kPanelID,
                                                                       UserSettingsPanel::kPanelID };

            /** @brief 도구 창 테스트의 진행 상태입니다. */
            struct ToolWindowTestState
            {
                ToolWindowTestState()
                    : _panelIndex{ 0 }
                    , _openStep{ 0 }
                    , _bWasOpen{ SW_FALSE }
                {
                }

                static EditorSelfTestStep runToolWindowsOpenAtAUsableSize( EditorSelfTestContext& context )
                {
                    constexpr uint32  kPanelCount         = static_cast<uint32>( sizeof( kArrFloatingToolPanelID ) / sizeof( kArrFloatingToolPanelID[0] ) );
                    constexpr uint32  kStabilityStepCount = 3; ///< 연 뒤 창이 만들어지고 크기가 자리 잡기까지
                    constexpr float32 kMinUsableWidth     = 400.0f;
                    constexpr float32 kMinUsableHeight    = 300.0f;
                    constexpr float32 kViewportRatio      = 0.9f; ///< `EditorChrome::setNextPanelSize` 가 자르는 비율
                    constexpr float32 kEdgeTolerancePx    = 1.0f;

                    ToolWindowTestState& probe         = context.getTestState<ToolWindowTestState>();
                    EditorContext&       editorContext = editor::getSubsystem<EditorContext>();
                    const ImGuiViewport* pViewport     = ImGui::GetMainViewport();
                    if ( context.expect( pViewport != nullptr, "no main viewport" ) == false )
                        return EditorSelfTestStep::Done;
                    EditorPanelRegistrySubsystem& panelManager = editorContext.getSubsystem<EditorPanelRegistrySubsystem>();
                    const uint32                  stepIndex    = context.getStepIndex();

                    if ( stepIndex == 0 )
                    {
                        // 처음 열림은 레지스트리가 만드는 새 인스턴스로 판단한다. 실행 중인 패널은 앞 테스트나 사용자가 열었을 수 있다.
                        for ( const utf8* pPanelID : kArrFloatingToolPanelID )
                        {
                            const EditorPanelRegistration* pRegistration = EditorExtensionRegistry<EditorPanelRegistration>::find( pPanelID );
                            if ( context.expect( pRegistration != nullptr, "a floating tool panel is not registered" ) == false )
                                continue;
                            const unique_ptr<EditorPanel> pFresh = pRegistration->_pCreate();
                            string                        what{ "a floating tool panel starts open: " };
                            what += pPanelID;
                            (void)context.expect( pFresh != nullptr && pFresh->isOpen() == false, what.c_str() );
                        }
                    }

                    if ( probe._panelIndex >= kPanelCount )
                        return EditorSelfTestStep::Done;

                    const utf8*  pPanelID = kArrFloatingToolPanelID[probe._panelIndex];
                    EditorPanel* pPanel   = panelManager.findPanelByID( pPanelID );
                    if ( pPanel == nullptr )
                    {
                        ++probe._panelIndex;
                        return EditorSelfTestStep::Continue;
                    }
                    if ( probe._openStep == 0 )
                    {
                        probe._bWasOpen = pPanel->isOpen() ? SW_TRUE : SW_FALSE;
                        probe._openStep = stepIndex + 1; // 0 은 "아직 열지 않음" 이다
                        (void)panelManager.setPanelOpen( pPanelID, true );
                        return EditorSelfTestStep::Continue;
                    }
                    if ( stepIndex + 1 - probe._openStep < kStabilityStepCount )
                        return EditorSelfTestStep::Continue;

                    const float32                           dpiScale  = EditorThemeUtil::getDPIScale();
                    const float32                           minWidth  = MathUtil::min( kMinUsableWidth * dpiScale, pViewport->WorkSize.x * kViewportRatio );
                    const float32                           minHeight = MathUtil::min( kMinUsableHeight * dpiScale, pViewport->WorkSize.y * kViewportRatio );
                    const ImGuiWindow*                      pWindow   = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( pPanel->getPanelTitle() ).c_str() );
                    fixed_string<constant::buffer::kMax256> what;
                    formatstring( what.data(), what.capacity(), "%#: the tool window was not created", pPanelID );
                    if ( context.expect( pWindow != nullptr, what.c_str() ) )
                    {
                        formatstring( what.data(), what.capacity(), "%#: the tool window opened too small (%#x%# < %#x%#%#", pPanelID, static_cast<int32>( pWindow->Size.x ),
                                      static_cast<int32>( pWindow->Size.y ), static_cast<int32>( minWidth ), static_cast<int32>( minHeight ), pWindow->DockIsActive ? ", docked)" : ")" );
                        (void)context.expect( pWindow->Size.x >= minWidth && pWindow->Size.y >= minHeight, what.c_str() );
                        const bool bInsideViewport = pViewport->Pos.x - kEdgeTolerancePx <= pWindow->Pos.x && pViewport->Pos.y - kEdgeTolerancePx <= pWindow->Pos.y &&
                                                     pWindow->Pos.x + pWindow->Size.x <= pViewport->Pos.x + pViewport->Size.x + kEdgeTolerancePx &&
                                                     pWindow->Pos.y + pWindow->Size.y <= pViewport->Pos.y + pViewport->Size.y + kEdgeTolerancePx;
                        formatstring( what.data(), what.capacity(), "%#: the tool window does not fit in the main viewport", pPanelID );
                        (void)context.expect( bInsideViewport, what.c_str() );
                    }
                    (void)panelManager.setPanelOpen( pPanelID, probe._bWasOpen == SW_TRUE );
                    ++probe._panelIndex;
                    probe._openStep = 0;
                    return EditorSelfTestStep::Continue;
                }

            private:
                uint32 _panelIndex;
                uint32 _openStep;
                uint8  _bWasOpen : 1;
            };

            // ------------------------------------------------------------------------------
            // sceneView.overlaysStayInsideTheCanvas: 씬 뷰의 격자와 시각화 선은 캔버스(씬 뷰 이미지) 사각형으로 잘린다.
            // 창 그리기 목록에 자르지 않고 그리면 카메라 절두체 선이 탭과 툴바 위까지 뻗는다. 이미지 명령 뒤에 캔버스와 같은 ClipRect 의 명령이 있어야
            // 한다. 격자는 기본으로 켜져 있다.
            // ------------------------------------------------------------------------------
            /** @brief @p pDrawList 에서 텍스처가 @p textureID 인 명령의 순번과 그 정점이 덮는 사각형을 찾습니다. 없으면 false 입니다. */
            [[nodiscard]] static bool findImageCommand( const ImDrawList* pDrawList, ImTextureID textureID, int32& outCommandIndex, ImVec4& outRect )
            {
                for ( int32 commandIndex = 0; commandIndex < pDrawList->CmdBuffer.Size; ++commandIndex )
                {
                    const ImDrawCmd& command = pDrawList->CmdBuffer[commandIndex];
                    if ( command.ElemCount == 0 || command.GetTexID() != textureID )
                        continue;
                    ImVec4 rect{ MathUtil::kMaxFloat, MathUtil::kMaxFloat, -MathUtil::kMaxFloat, -MathUtil::kMaxFloat };
                    for ( uint32 elemIndex = 0; elemIndex < command.ElemCount; ++elemIndex )
                    {
                        const ImDrawIdx  vertexIndex = pDrawList->IdxBuffer[static_cast<int32>( command.IdxOffset + elemIndex )];
                        const ImDrawVert vertex      = pDrawList->VtxBuffer[static_cast<int32>( command.VtxOffset + vertexIndex )];
                        rect.x                       = MathUtil::min( rect.x, vertex.pos.x );
                        rect.y                       = MathUtil::min( rect.y, vertex.pos.y );
                        rect.z                       = MathUtil::max( rect.z, vertex.pos.x );
                        rect.w                       = MathUtil::max( rect.w, vertex.pos.y );
                    }
                    outCommandIndex = commandIndex;
                    outRect         = rect;
                    return true;
                }
                return false;
            }

            static EditorSelfTestStep runOverlaysStayInsideTheCanvas( EditorSelfTestContext& context )
            {
                constexpr const utf8* kSceneViewTitle  = SceneViewPanel::kPanelTitle;
                constexpr uint32      kMaxStepCount    = 30;
                constexpr float32     kRectTolerancePx = 1.0f;

                EditorContext& editorContext = editor::getSubsystem<EditorContext>();
                const uint32   stepIndex     = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    ImGui::SetWindowFocus( EditorPanelTitles::makeWindowID( kSceneViewTitle ).c_str() ); // 가운데 탭이 게임 뷰나 다른 도구로 가려져 있으면 씬 뷰가 그려지지 않는다
                    return EditorSelfTestStep::Continue;
                }

                const EditorViewTargetState& view         = editorContext.getSubsystem<EditorRenderViewSubsystem>().getUITargetState( EditorViewKind::Scene );
                const ImTextureID            textureID    = reinterpret_cast<ImTextureID>( view._pTextureID );
                const ImGuiContext&          imguiContext = *ImGui::GetCurrentContext();
                int32                        imageCommandIndex{ -1 };
                ImVec4                       canvasRect{};
                const ImDrawList*            pCanvasDrawList{ nullptr };
                const ImGuiWindow*           pSceneViewWindow = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( kSceneViewTitle ).c_str() );
                for ( const ImGuiWindow* pWindow : imguiContext.Windows )
                {
                    const bool bInSceneView          = pWindow != nullptr && pSceneViewWindow != nullptr && pWindow->RootWindow == pSceneViewWindow && pWindow->LastFrameActive == imguiContext.FrameCount;
                    const bool bSceneViewCanvasFound = bInSceneView && view._pTextureID != nullptr && findImageCommand( pWindow->DrawList, textureID, imageCommandIndex, canvasRect );
                    if ( bSceneViewCanvasFound )
                    {
                        pCanvasDrawList = pWindow->DrawList;
                        break;
                    }
                }
                if ( pCanvasDrawList == nullptr )
                {
                    if ( stepIndex < kMaxStepCount )
                        return EditorSelfTestStep::Continue;
                    (void)context.expect( false, "the scene view image was not drawn" );
                    return EditorSelfTestStep::Done;
                }

                // 이미지 다음 명령이 오버레이(격자부터)다. 캔버스와 같은 사각형으로 잘려 있어야 한다.
                bool bFoundCanvasClip{ false };
                for ( int32 commandIndex = imageCommandIndex + 1; commandIndex < pCanvasDrawList->CmdBuffer.Size; ++commandIndex )
                {
                    const ImVec4& clip  = pCanvasDrawList->CmdBuffer[commandIndex].ClipRect;
                    const bool    bSame = MathUtil::abs( clip.x - canvasRect.x ) <= kRectTolerancePx && MathUtil::abs( clip.y - canvasRect.y ) <= kRectTolerancePx &&
                                       MathUtil::abs( clip.z - canvasRect.z ) <= kRectTolerancePx && MathUtil::abs( clip.w - canvasRect.w ) <= kRectTolerancePx;
                    bFoundCanvasClip = bFoundCanvasClip || bSame;
                }
                (void)context.expect( bFoundCanvasClip, "the viewport overlays are not clipped to the scene view canvas" );
                return EditorSelfTestStep::Done;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    SW_EDITOR_SELF_TEST( ContentBrowserDelete, "contentBrowser.deleteRefreshesTheList", 1100, &EditorSelfTestPanelCasesInternal::ContentBrowserTestState::runDeleteRefreshesTheList );
    SW_EDITOR_SELF_TEST( ContentBrowserTree, "contentBrowser.treeDoesNotReadTheDiskEveryFrame", 1120, &EditorSelfTestPanelCasesInternal::FolderTreeTestState::runTreeDoesNotReadTheDiskEveryFrame );
    SW_EDITOR_SELF_TEST( ContentBrowserActivePack, "contentBrowser.showsActivePackOnly", 1130, &EditorSelfTestPanelCasesInternal::ActivePackTestState::runShowsActivePackOnly );
    SW_EDITOR_SELF_TEST( MapCheckSelect, "mapCheck.selectsIssueObject", 1140, &EditorSelfTestPanelCasesInternal::MapCheckTestState::runMapCheckSelectsIssueObject );
    SW_EDITOR_SELF_TEST( PrefabOtherFocus, "prefab.ignoresOtherFocusedAssets", 1200, &EditorSelfTestPanelCasesInternal::runPrefabIgnoresOtherFocusedAssets );
    SW_EDITOR_SELF_TEST( GlobalVariableGroups, "globalVariables.groupsStack", 1300, &EditorSelfTestPanelCasesInternal::runGlobalVariableGroupsStack );
    SW_EDITOR_SELF_TEST( ToolWindowSize, "panels.toolWindowsOpenAtAUsableSize", 1400, &EditorSelfTestPanelCasesInternal::ToolWindowTestState::runToolWindowsOpenAtAUsableSize );
    SW_EDITOR_SELF_TEST( SceneViewOverlayClip, "sceneView.overlaysStayInsideTheCanvas", 1500, &EditorSelfTestPanelCasesInternal::runOverlaysStayInsideTheCanvas );
} // namespace sw::editor
