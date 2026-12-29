#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/PathKey.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Commands/Asset/EditorAssetSubsystem.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Panels/Asset/ContentBrowser/ContentBrowserPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/System/Config/GameConfig.h"

#include "Unit/Editor/Panels/Asset/ContentBrowser/ContentBrowserPanelTestAccess.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( ContentBrowserSelfTests )

    namespace
    {
        /**
         * @brief 콘텐츠 브라우저의 결함 재현 테스트입니다.
         * @details 테스트가 디스크에 만드는 테스트 폴더는 끝나는 단계에서 지운다. 실패로 일찍 끝나도 같은 정리 단계를 거친다.
         */
        struct ContentBrowserSelfTestsInternal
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
                    if ( FileUtil::removeFolder( _folderAbs ).has_value() == false )                    // 앞 실행이 남긴 폴더다
                        return false;
                    if ( FileUtil::ensureFolderExists( _folderAbs ).has_value() == false )
                        return false;
                    return FileUtil::writeFile( _folderAbs.join( pFileName ), "editor self test" ).has_value();
                }
                /** @brief 테스트 폴더를 지우고 상태를 비웁니다. */
                void removeProbeFolder( test::TestStepContext& context )
                {
                    if ( _folderAbs.empty() == false )
                        (void)context.expect( FileUtil::removeFolder( _folderAbs ).has_value(), "could not remove the self test folder" );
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
                static test::TestStep runDeleteRefreshesTheList( test::TestStepContext& context )
                {
                    constexpr uint32      kPhaseWaitListing = 1;
                    constexpr uint32      kPhaseWaitDeleted = 2;
                    constexpr uint32      kPhaseWaitAdded   = 3;
                    constexpr uint32      kPhaseCleanup     = 4;
                    constexpr const utf8* kDeletedFileName  = "probe.txt";
                    constexpr const utf8* kAddedFileName    = "added.txt";

                    ContentBrowserTestState& testState     = context.getTestState<ContentBrowserTestState>();
                    const uint32             stepIndex = context.getStepIndex();
                    ContentBrowserPanel*     pPanel    = findVisibleContentBrowser( context );
                    if ( pPanel == nullptr )
                        testState.enterPhase( kPhaseCleanup, stepIndex );

                    if ( stepIndex == 0 && pPanel != nullptr )
                    {
                        if ( context.expect( testState.makeProbeFolder( kDeletedFileName ), "could not write the self test folder" ) == false )
                        {
                            testState.removeProbeFolder( context );
                            return test::TestStep::Done;
                        }
                        sw::editor::ContentBrowserPanelTestAccess::openFolder( *pPanel, testState._folderAbs );
                        testState.enterPhase( kPhaseWaitListing, stepIndex );
                        return test::TestStep::Continue;
                    }

                    switch ( testState._phase )
                    {
                        case kPhaseWaitListing:
                        {
                            // 원본 임포트가 도는 동안의 지우기는 거절된다(`DeleteRefusedImportBusy`) — 시작 때 걸린 임포트가 끝난 뒤에 지운다.
                            const bool bImportBusy = editor::EditorSubsystem::getSubsystem<AssetHotReloadSubsystem>().isImportBusy();
                            const bool bListed     = sw::editor::ContentBrowserPanelTestAccess::getEntryCount( *pPanel ) == 1 && sw::editor::ContentBrowserPanelTestAccess::isFolderRefreshPending( *pPanel ) == false;
                            if ( bListed == false || bImportBusy )
                            {
                                if ( testState.hasPhaseTimedOut( stepIndex ) )
                                {
                                    fixed_string<constant::buffer::kMax512> text;
                                    formatTruncated( text, "the self test folder listing never arrived (entries %#, refresh pending %#, import busy %#, folder %#)", sw::editor::ContentBrowserPanelTestAccess::getEntryCount( *pPanel ),
                                                     sw::editor::ContentBrowserPanelTestAccess::isFolderRefreshPending( *pPanel ), bImportBusy, testState._folderAbs.str() );
                                    (void)context.expect( false, text.c_str() );
                                    testState.enterPhase( kPhaseCleanup, stepIndex );
                                }
                                return test::TestStep::Continue;
                            }
                            // 우클릭 Delete 와 같은 경로로 확인 모달을 열고 확인한다.
                            sw::editor::ContentBrowserPanelTestAccess::requestDeleteAsset( *pPanel, testState._folderAbs.join( kDeletedFileName ) );
                            (void)context.expect( sw::editor::ContentBrowserPanelTestAccess::confirmDeleteAsset( *pPanel ), "confirming the delete did not delete the asset" );
                            // 파일 감시도 같은 변경을 알리지만 프레임이 지난 뒤다. 지운 직후 바로 다시 읽어야 한다.
                            (void)context.expect( sw::editor::ContentBrowserPanelTestAccess::isFolderRefreshPending( *pPanel ), "deleting an asset did not refresh the folder listing" );
                            testState.enterPhase( kPhaseWaitDeleted, stepIndex );
                            return test::TestStep::Continue;
                        }
                        case kPhaseWaitDeleted:
                        {
                            if ( sw::editor::ContentBrowserPanelTestAccess::getEntryCount( *pPanel ) != 0 || sw::editor::ContentBrowserPanelTestAccess::isFolderRefreshPending( *pPanel ) )
                            {
                                if ( testState.hasPhaseTimedOut( stepIndex ) )
                                {
                                    (void)context.expect( false, "the deleted asset stayed in the list" );
                                    testState.enterPhase( kPhaseCleanup, stepIndex );
                                }
                                return test::TestStep::Continue;
                            }
                            // 에디터 밖(탐색기, git)의 변경을 흉내 낸다. 패널을 건드리지 않고 파일만 쓴다.
                            (void)context.expect( FileUtil::writeFile( testState._folderAbs.join( kAddedFileName ), "editor self test" ).has_value(),
                                                  "could not write the added file" );
                            testState.enterPhase( kPhaseWaitAdded, stepIndex );
                            return test::TestStep::Continue;
                        }
                        case kPhaseWaitAdded:
                        {
                            if ( sw::editor::ContentBrowserPanelTestAccess::getEntryCount( *pPanel ) != 1 )
                            {
                                if ( testState.hasPhaseTimedOut( stepIndex ) )
                                {
                                    (void)context.expect( false, "a file added outside the editor did not show up (file watch)" );
                                    testState.enterPhase( kPhaseCleanup, stepIndex );
                                }
                                return test::TestStep::Continue;
                            }
                            testState.enterPhase( kPhaseCleanup, stepIndex );
                            return test::TestStep::Continue;
                        }
                        default:
                        {
                            break;
                        }
                    }
                    testState.removeProbeFolder( context );
                    return test::TestStep::Done;
                }

            private:
                AbsolutePath _folderAbs{};
                uint32       _phase{ 0 };
                uint32       _phaseStartStep{ 0 };
            };

            /** @brief 콘텐츠 브라우저를 열고 그 탭이 보이게 합니다. 도킹 탭이 가려져 있으면 그리기가 실행되지 않습니다. */
            static ContentBrowserPanel* findVisibleContentBrowser( test::TestStepContext& context )
            {
                (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen( kContentBrowserPanelID, true );
                ContentBrowserPanel* pPanel = editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().findPanel<ContentBrowserPanel>();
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
                static test::TestStep runTreeDoesNotReadTheDiskEveryFrame( test::TestStepContext& context )
                {
                    constexpr uint32 kPhaseStability     = 0; ///< `Content/` 변경 번호가 멈추기를 기다린다
                    constexpr uint32 kPhaseWarmUp        = 1; ///< 캐시를 비우고 트리가 다시 그려지기를 기다린다(정지 대기)
                    constexpr uint32 kPhaseSteady        = 2; ///< 그 뒤의 프레임들은 디스크를 읽지 않아야 한다
                    constexpr uint32 kStabilityStepCount = 10;
                    constexpr uint32 kSteadyStepCount    = 10;
                    constexpr uint32 kMaxTotalStepCount  = 600;

                    FolderTreeTestState& testState     = context.getTestState<FolderTreeTestState>();
                    const uint32         stepIndex = context.getStepIndex();
                    ContentBrowserPanel* pPanel    = findVisibleContentBrowser( context );
                    if ( pPanel == nullptr )
                        return test::TestStep::Done;
                    if ( stepIndex > kMaxTotalStepCount )
                    {
                        (void)context.expect( false, "the asset folder kept changing - could not measure the folder tree" );
                        return test::TestStep::Done;
                    }

                    // 변경 번호가 바뀌면 패널이 캐시를 비우므로 처음부터 다시 측정한다.
                    const uint64 contentSerial = editor::EditorSubsystem::getSubsystem<AssetHotReloadSubsystem>().getContentChangeSerial();
                    if ( stepIndex == 0 || contentSerial != testState._contentSerial )
                    {
                        testState._contentSerial  = contentSerial;
                        testState._phase          = kPhaseStability;
                        testState._phaseStartStep = stepIndex;
                        return test::TestStep::Continue;
                    }

                    const uint32 phaseStepCount = stepIndex - testState._phaseStartStep;
                    switch ( testState._phase )
                    {
                        case kPhaseStability:
                        {
                            if ( phaseStepCount < kStabilityStepCount )
                                return test::TestStep::Continue;
                            sw::editor::ContentBrowserPanelTestAccess::clearFolderTreeCache( *pPanel );
                            testState._scanCountAtStart = editor::EditorSubsystem::getSubsystem<EditorAssetSubsystem>().getFolderScanCount().get();
                            testState._phase            = kPhaseWarmUp;
                            testState._phaseStartStep   = stepIndex;
                            return test::TestStep::WaitStable;
                        }
                        case kPhaseWarmUp:
                        {
                            testState._scanCountAfterWarmUp = editor::EditorSubsystem::getSubsystem<EditorAssetSubsystem>().getFolderScanCount().get();
                            if ( context.expect( testState._scanCountAfterWarmUp > testState._scanCountAtStart, "the content browser folder tree was not drawn" ) == false )
                                return test::TestStep::Done;
                            testState._phase          = kPhaseSteady;
                            testState._phaseStartStep = stepIndex;
                            return test::TestStep::Continue;
                        }
                        default:
                        {
                            if ( phaseStepCount < kSteadyStepCount )
                                return test::TestStep::Continue;
                            (void)context.expect( editor::EditorSubsystem::getSubsystem<EditorAssetSubsystem>().getFolderScanCount().get() == testState._scanCountAfterWarmUp,
                                                  "the folder tree read the disk again on later frames" );
                            return test::TestStep::Done;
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
            // contentBrowser.showsActivePackOnly: 게임 루트는 활성 팩(`GameConfig::_packRoot`) 하나다
            // ------------------------------------------------------------------------------
            struct ActivePackTestState
            {
                static test::TestStep runShowsActivePackOnly( test::TestStepContext& context )
                {
                    const ContentBrowserPanel* pPanel = findVisibleContentBrowser( context );
                    if ( pPanel == nullptr )
                        return test::TestStep::Done;
                    // 루트 목록은 패널을 그릴 때 다시 짓는다 — 케이스 순서가 섞여 앞 케이스가 루트를 무효로 만든 직후일 수 있으니 그리기가 안정된 뒤 본다.
                    if ( context.getStepIndex() == 0 )
                        return test::TestStep::WaitStable;
                    const string& packRoot = editor::EditorSubsystem::getSubsystem<const GameConfig>()._packRoot.get();
                    (void)context.expect( sw::editor::ContentBrowserPanelTestAccess::hasRoot( *pPanel, packRoot ), "the active game pack is not a content root" );
                    // 게임 루트는 활성 게임이 싣는 팩(허브 + 미니게임 팩, `ContentPackList`)이고 공용 팩은 세지 않는다. 다른 게임의 팩이 끼면 수가 늘어난다.
                    uint32 gamePackCount = 0;
                    for ( const string& gamePackRoot : EditorPaths::collectGamePackRoots() )
                    {
                        const string packName = PathUtil::normalizePath( gamePackRoot ).str();
                        if ( ContentPackList::isSharedPack( packName ) )
                            continue;
                        ++gamePackCount;
                        (void)context.expect( sw::editor::ContentBrowserPanelTestAccess::hasRoot( *pPanel, packName ), "a pack of the active game is not a content root" );
                    }
                    (void)context.expect( pPanel->getGameRootCount() == gamePackCount, "the content browser lists game packs other than the active one" );
                    return test::TestStep::Done;
                }
            };
        };
    } // namespace

    SW_TEST_FILE_END()

    SW_TEST_FILE_BEGIN( ContentBrowserSelfTests )

    SW_EDITOR_SELF_TEST( contentBrowser, deleteRefreshesTheList, &ContentBrowserSelfTestsInternal::ContentBrowserTestState::runDeleteRefreshesTheList )
    SW_EDITOR_SELF_TEST( contentBrowser, treeDoesNotReadTheDiskEveryFrame, &ContentBrowserSelfTestsInternal::FolderTreeTestState::runTreeDoesNotReadTheDiskEveryFrame )
    SW_EDITOR_SELF_TEST( contentBrowser, showsActivePackOnly, &ContentBrowserSelfTestsInternal::ActivePackTestState::runShowsActivePackOnly )

    SW_TEST_FILE_END()
} // namespace sw::editor
