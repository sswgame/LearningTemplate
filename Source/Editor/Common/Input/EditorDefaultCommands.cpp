/**
 * @file EditorDefaultCommands.cpp
 * @brief 기본 커맨드 테이블(동작 · 활성 조건)과 레지스트리 다시 만들기입니다. 씬 · 선택 · 작업 공간을 보는 쪽이다 — 메뉴 · 단추 그리기(`EditorCommandGUI.cpp`)는 이 파일을 보지 않는다.
 * @details 테이블은 명령의 동작만 든다. 표시 · 배치는 `editor/commands/editor.commands.xml` 의 같은 id 줄이다(`EditorCommandInfoSet`).
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/fixed_string.h"

#include "DevTools/RenderDoc/RenderDocCapture.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Backend/FileDialog.h"
#include "Editor/Common/Commands/Asset/EditorToolAssetCommands.h"
#include "Editor/Common/Commands/Diagnostics/EditorGlobalVariableCommands.h"
#include "Editor/Common/Commands/EditorCommandIDs.h"
#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Commands/Play/EditorScreenshotCommands.h"
#include "Editor/Common/Commands/Scene/EditorSceneFileCommands.h"
#include "Editor/Common/Commands/Scene/EditorSceneObjectCommands.h"
#include "Editor/Common/Commands/Scene/EditorTransformCommands.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/GUI/EditorMenuBar.h"
#include "Editor/Common/GUI/Popup/CommandPalettePopup.h"
#include "Editor/Common/GUI/Popup/QuickLauncherPopup.h"
#include "Editor/Common/Input/EditorCommandGUI.h"
#include "Editor/Common/Input/EditorInputActionSubsystem.h"
#include "Editor/Common/Localization/EditorDataLocalization.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Common/Workspace/EditorContext.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/Common/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"
#include "Editor/Common/Workspace/Undo/EditorUICommandQueueSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorUndoCommands.h"

#include "Engine/Config/GameConfig.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Scene/SceneDocument.h"

#include "ModuleAPI/Service/IModuleCompiler.h"

namespace sw::editor
{
    namespace
    {
        struct EditorDefaultCommandsInternal
        {
            /** @brief 커맨드 테이블과 등록 항목으로 레지스트리를 다시 만듭니다. 정의는 테이블 `_s_arrCommandRow` 뒤에 있다. */
            static void rebuild();

            /**
             * @brief 커맨드 GUI 가 프레임 사이에 들고 있는 상태입니다. 에디터 범위의 상태 저장소가 소유하므로 에디터 컨텍스트와 함께 처음 값으로 돌아갑니다.
             */
            struct GUIState
            {
                uint32 _syncedGeneration{ constant::invalid_index::kUint32 };   ///< 마지막으로 맞춘 커맨드 등록 세대
                uint32 _syncedTextRevision{ constant::invalid_index::kUint32 }; ///< 마지막으로 푼 현지화 글 판(언어 · 표가 바뀌면 명령 글을 다시 푼다)
            };

            // ------------------------------------------------------------------------------
            // 1) 커맨드 동작. 테이블이 함수 포인터로 가리킨다
            //
            // 여기 있는 함수는 모두 테이블이 요구하는 시그니처에 맞추는 일을 한다. 대상이 이미 `void()` 나 `bool()` 이라면 테이블이
            // 그 함수를 직접 가리키면 되고, 감싸는 것은 이름만 하나 늘리는 일이다. `saveFocusedOrScene`, `requestExit`,
            // `QuickLauncherPopup::toggle` 등은 테이블이 직접 가리킨다.
            //
            // 그러니 여기에 새 함수를 만들기 전에 직접 가리킬 수 없는 이유가 있어야 한다. 남아 있는 함수의 이유는 셋 중
            // 하나다.
            //   - 반환형을 맞춘다: `commandNewScene` (대상은 `bool` 을 반환하는데 테이블은 `void()` 를 요구한다)
            //   - 인자를 고정한다: `commandAlign<TAxis>` (대상이 축과 정렬 두 인자를 받는다)
            //   - 대상을 찾아온다: `commandUndo` (`EditorUndoCommands` 가 포커스 창의 스택을 찾는다)
            //
            // 인자를 고정하는 경우에도 값마다 함수를 하나씩 만들지 않는다. 축처럼 값만 다른 것은 템플릿 인자로 받는다.
            // ------------------------------------------------------------------------------
            /**
             * @brief 씬 열기 창의 결과(디스크 절대 경로)를 에셋 id 로 바꿔 게임 단계에 열기를 요청합니다.
             * @details 씬은 에셋 id 로만 연다(`loadSceneWithoutPrompt`) — 디스크 경로를 그대로 넘기면 id 정규화가 비워 "씬이 아니다" 로 졌다.
             *          콘텐츠 트리 · 붙인 디스크 도메인 밖의 파일은 씬의 소스가 될 수 없어 알리고 요청하지 않는다(개발 명령 `scene.open` 과 같은 규칙).
             */
            static void onOpenSceneDialogResult( const vector<string>& listPath )
            {
                if ( listPath.empty() )
                    return;
                const string sceneID = editor::getSubsystem<AssetPaths>().toAssetID( FileUtil::toDiskPath( listPath[0] ) );
                if ( sceneID.empty() )
                {
                    SW_LOG_ERROR_ID( "Editor.OpenSceneOutsideContent", "Open Scene: '%#' is outside the content root and every mounted disk domain", listPath[0] );
                    warn( SW_LOCKEY( "EdCommon", "NotifySceneTitle" ), SW_LOCKEY( "EdCommon", "NotifySceneOpenFailed" ) );
                    return;
                }
                editor::getSubsystem<EditorContext>().getSubsystem<EditorWorkspaceSubsystem>().requestLoadScene( sceneID );
            }

            /// @brief 테이블은 `void()` 를 요구하는데 `tryCreateNewScene` 은 `bool` 을 반환합니다. 이 차이를 맞추려고 둡니다.
            static void commandNewScene()
            {
                // 실패 사유(플레이 중, SceneSubsystem 없음)는 tryCreateNewScene 이 직접 처리한다.
                (void)EditorSceneFileCommands::tryCreateNewScene();
            }

            static void commandOpenScene()
            {
                FileDialogParams params{};
                params._type               = FileDialogParams::Kind::Open;
                params._title              = "Open Scene";
                params._description        = "Scene";
                params._bEnableMultiselect = false;
                // 씬 이름은 쿠커의 규칙 하나를 따른다(`EditorAssetTypeRegistry` → `AssetCookPath`). 맨 `.xml` 은 쿠커가 쿠킹하지 않는 이름이다.
                EditorAssetTypeRegistry::appendSuffixes( EditorAssetType{ SceneDocument::kAssetType }, params._listFilterExtension );

                params._initialDirectory = EditorPaths::getSceneDialogFolderPath(); // 저장 대화상자와 같은 폴더(없으면 대화상자가 정한다)

                FileDialog::open( params, SW_DELEGATE_FUNCTION( FileDialogDelegate, onOpenSceneDialogResult ) );
            }

            // 포커스된 툴 창(미리보기 씬)이 자기 스택을 걸었으면 그것을 — 미리보기 창의 Undo 가 메인 씬 기록을 건드리지 않는다.
            /** @brief 되돌리기 입구는 하나다(`EditorUndoCommands`) — History 창과 같은 판정을 거친다. */
            static void commandUndo() { (void)EditorUndoCommands::undo(); }

            static void commandRedo() { (void)EditorUndoCommands::redo(); }

            static void commandCompileGame()
            {
                IModuleCompiler* pCompiler = findSubsystem<IModuleCompiler>(); // 선택: Shipping 에는 모듈 컴파일러가 없다(GameModuleManager 가 SW_SHIPPING 에서 만들지 않는다)
                if ( pCompiler != nullptr )
                    pCompiler->compileModule( "SWGame" );
            }

            static void commandCompileEditor()
            {
                IModuleCompiler* pCompiler = findSubsystem<IModuleCompiler>(); // 선택: Shipping 에는 모듈 컴파일러가 없다(GameModuleManager 가 SW_SHIPPING 에서 만들지 않는다)
                if ( pCompiler != nullptr )
                    pCompiler->compileModule( "EditorAll" ); // EditorModule 과 확장 모듈을 함께 컴파일한다(sw_add_editor_extension 이 의존성을 추가한다)
            }

            static void commandCompileAll()
            {
                IModuleCompiler* pCompiler = findSubsystem<IModuleCompiler>(); // 선택: Shipping 에는 모듈 컴파일러가 없다(GameModuleManager 가 SW_SHIPPING 에서 만들지 않는다)
                if ( pCompiler != nullptr )
                    pCompiler->compileAll();
            }

            static void commandCancelBuild()
            {
                IModuleCompiler* pCompiler = findSubsystem<IModuleCompiler>(); // 선택: Shipping 에는 모듈 컴파일러가 없다(GameModuleManager 가 SW_SHIPPING 에서 만들지 않는다)
                if ( pCompiler != nullptr )
                    pCompiler->cancel();
            }

            static void commandPlay()
            {
                EditorContext& editorContext          = editor::getSubsystem<EditorContext>();
                const bool     bWarnUnsavedBeforePlay = editorContext.getSubsystem<EditorWorkspaceSubsystem>().isSceneDirty() && EditorPlaySessionSubsystem::getUIState().isStopped();
                if ( bWarnUnsavedBeforePlay )
                {
                    editorContext.getSubsystem<EditorNotificationSubsystem>().push( SW_LOCKEY( "EdCommon", "NotifyPlayTitle" ), SW_LOCKEY( "EdCommon", "NotifyPlayUnsaved" ),
                                                                                    NotificationKind::Warning );
                    return;
                }
                // 이 UI 프레임 뒤 게임 틱 시작에 적용된다(UI 출력 계약). 단축키 Play 는 카메라에서 시작을 쓰지 않으므로 앞 툴바 세션이 남긴 시작 위치를 지운다(언리얼 Play 도 "Play From Here" 가 아니면 기본 시작점).
                EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeStart( false, false ) );
            }

            /** @brief 전역 명령이 고칠 오브젝트 — 겨누는 창의 선택의 주 오브젝트입니다(언리얼은 포커스된 툴킷의 명령 목록이 받는다). */
            static GameObject* primaryObject()
            {
                const EditorSelectionSubsystem* pSelection = editor::getFocusedSelection();
                return pSelection != nullptr ? pSelection->getPrimaryObject() : nullptr;
            }

            /** @brief 인스펙터에서 고른 컴포넌트입니다. 컴포넌트 고르기는 메인 워크스페이스의 것이라 메인 씬의 선택에서 찾는다. */
            static Component* selectedComponent()
            {
                EditorContext& editorContext = editor::getSubsystem<EditorContext>();
                GameObject*    pObj          = editor::getMainSceneSelection().getPrimaryObject();
                if ( pObj == nullptr )
                    return nullptr;
                const uint64 componentID = editorContext.getSubsystem<EditorWorkspaceSubsystem>().getSelectedComponentID();
                if ( componentID == 0 )
                    return nullptr;
                return pObj->findComponentByID( componentID );
            }

            static void warn( const utf8* pTitle, const utf8* pDetail )
            {
                EditorContext& editorContext = editor::getSubsystem<EditorContext>();
                editorContext.getSubsystem<EditorNotificationSubsystem>().push( pTitle, pDetail, NotificationKind::Warning );
            }

            static void commandPasteComponentValues( EditorTransaction& /*transaction*/ )
            {
                EditorContext& editorContext = editor::getSubsystem<EditorContext>();
                Component*     pComp         = selectedComponent();
                if ( pComp == nullptr )
                {
                    warn( SW_LOCKEY( "EdCommon", "NotifyPasteTitle" ), SW_LOCKEY( "EdCommon", "NotifySelectComponent" ) );
                    return;
                }
                if ( editorContext.getSubsystem<EditorWorkspaceSubsystem>().hasCopiedComponent() == false )
                {
                    warn( SW_LOCKEY( "EdCommon", "NotifyPasteTitle" ), SW_LOCKEY( "EdCommon", "NotifyClipboardEmpty" ) );
                    return;
                }
                (void)EditorTransformCommands::pasteCopiedComponentValues( editorContext.getSubsystem<EditorWorkspaceSubsystem>(), pComp ); // 실패는 붙여넣기 함수가 로그로 알린다
            }

            static void commandPasteComponentAsNew( EditorTransaction& /*transaction*/ )
            {
                EditorContext& editorContext = editor::getSubsystem<EditorContext>();
                GameObject*    pObj          = primaryObject();
                if ( pObj == nullptr )
                {
                    warn( SW_LOCKEY( "EdCommon", "NotifyPasteTitle" ), SW_LOCKEY( "EdCommon", "NotifySelectObject" ) );
                    return;
                }
                if ( editorContext.getSubsystem<EditorWorkspaceSubsystem>().hasCopiedComponent() == false )
                {
                    warn( SW_LOCKEY( "EdCommon", "NotifyPasteTitle" ), SW_LOCKEY( "EdCommon", "NotifyClipboardEmpty" ) );
                    return;
                }
                (void)EditorTransformCommands::pasteCopiedComponentAsNew( editorContext.getSubsystem<EditorWorkspaceSubsystem>(), pObj ); // 실패는 붙여넣기 함수가 로그로 알린다
            }

            /**
             * @brief 프리셋 창 결과가 가리킬 컴포넌트를 게임 단계에서 id 로 다시 찾습니다(창이 열린 동안 선택이 바뀌어도 창을 연 대상에 쓴다). 사라졌으면 알리고 nullptr 입니다.
             * @details 창을 연 순간의 id 만 붙잡는다 — 포인터는 대화상자가 열린 동안 낡는다.
             */
            static Component* findPresetComponent( uint64 componentID )
            {
                EditorCommandTarget target{};
                target._kind       = EditorCommandTargetKind::Component;
                target._hoveredID  = componentID;
                GameObject* pOwner = nullptr;
                Component*  pComp  = EditorSceneObjectCommands::findTargetComponent( target, pOwner );
                if ( pComp == nullptr )
                    warn( SW_LOCKEY( "EdCommon", "NotifyPresetTitle" ), SW_LOCKEY( "EdCommon", "NotifySelectComponent" ) );
                return pComp;
            }

            /**
             * @brief 프리셋 열기 창의 결과(UI 프레임)를 게임 단계 씬 편집으로 넘깁니다 — 컴포넌트를 바꾸는 일은 UI 가 하지 않는다(`EditorCommandSubsystem::requestSceneEdit`, 거래 하나가 되돌리기 한 단계).
             * @details 반환값을 버리면 프리셋을 골랐는데 아무 일도 일어나지 않는다. 파일이 없거나 XML 이 그 컴포넌트 타입과 맞지 않으면 실패를 알린다.
             */
            static void requestLoadPreset( uint64 componentID, const AbsolutePath& presetPath )
            {
                EditorCommandSubsystem::getInEditorContext().requestSceneEdit( SW_DELEGATE_LAMBDA( Delegate<void( EditorTransaction& )>, [componentID, presetPath]( EditorTransaction& transaction )
                {
                    if ( EditorPlaySessionSubsystem::refuseSceneEdit( "Load Component Preset" ) ) // 창이 열린 동안 플레이 · 베이크가 시작됐을 수 있다
                        return;
                    Component* pComp = findPresetComponent( componentID );
                    if ( pComp != nullptr && EditorTransformCommands::loadComponentPreset( transaction, pComp, presetPath ) == false )
                        warn( SW_LOCKEY( "EdCommon", "NotifyPresetTitle" ), SW_LOCKEY( "EdCommon", "NotifyPresetApplyFailed" ) );
                } ) );
            }

            /** @brief 프리셋 저장 창의 결과(UI 프레임)를 게임 단계로 넘깁니다 — 컴포넌트 값을 읽는 일도 씬을 쥔 쪽이 한다. 씬을 바꾸지 않아 거래는 빈 채로 닫힌다. */
            static void requestSavePreset( uint64 componentID, const AbsolutePath& presetPath )
            {
                EditorCommandSubsystem::getInEditorContext().requestSceneEdit( SW_DELEGATE_LAMBDA( Delegate<void( EditorTransaction& )>, [componentID, presetPath]( EditorTransaction& /*transaction*/ )
                {
                    const Component* pComp = findPresetComponent( componentID );
                    if ( pComp != nullptr && EditorTransformCommands::saveComponentPresetTo( pComp, presetPath ) == AssetWriteResult::Failed ) // 거절은 문이 이미 알렸다
                        warn( SW_LOCKEY( "EdCommon", "NotifyPresetTitle" ), SW_LOCKEY( "EdCommon", "NotifyPresetWriteFailed" ) );
                } ) );
            }

            static void commandLoadComponentPreset()
            {
                const Component* pComp = selectedComponent();
                if ( pComp == nullptr )
                {
                    warn( SW_LOCKEY( "EdCommon", "NotifyPresetTitle" ), SW_LOCKEY( "EdCommon", "NotifySelectComponent" ) );
                    return;
                }
                FileDialogParams params{};
                params._type                = FileDialogParams::Kind::Open;
                params._title               = "Load Component Preset";
                params._description         = "Component Preset";
                params._bEnableMultiselect  = false;
                params._listFilterExtension = { ".preset.xml", ".xml" };
                params._initialDirectory    = EditorGlobalVariableCommands::getComponentPresetFolderPath().str();
                const uint64 componentID    = pComp->getComponentID();
                FileDialog::open( params, SW_DELEGATE_LAMBDA( FileDialogDelegate, [componentID]( const vector<string>& listPath )
                {
                    if ( listPath.empty() == false )
                        requestLoadPreset( componentID, FileUtil::toDiskPath( listPath[0] ) );
                } ) );
            }

            static void commandSaveComponentPreset()
            {
                const Component* pComp = selectedComponent();
                if ( pComp == nullptr )
                {
                    warn( SW_LOCKEY( "EdCommon", "NotifyPresetTitle" ), SW_LOCKEY( "EdCommon", "NotifySelectComponent" ) );
                    return;
                }
                FileDialogParams params{};
                params._type                = FileDialogParams::Kind::Save;
                params._title               = "Save Component Preset";
                params._description         = "Component Preset";
                params._bEnableMultiselect  = false;
                params._listFilterExtension = { ".preset.xml" };
                params._initialDirectory    = EditorGlobalVariableCommands::getComponentPresetFolderPath().str();
                const uint64 componentID    = pComp->getComponentID();
                FileDialog::open( params, SW_DELEGATE_LAMBDA( FileDialogDelegate, [componentID]( const vector<string>& listPath )
                {
                    if ( listPath.empty() == false )
                        requestSavePreset( componentID, FileUtil::toDiskPath( listPath[0] ) );
                } ) );
            }

            // 씬 표가 `void( EditorTransaction& )` 를 요구하므로 인자를 고정하는 함수는 필요하지만, 축마다 함수를 만들 이유는 없다. 축을 템플릿 인자로 받으면 표는 `&commandAlign<CoordinateAxis::X>` 로 가리킨다.
            // 축이 늘어나도 여기서 고칠 것은 없다.
            template <CoordinateAxis TAxis>
            static void commandAlign( EditorTransaction& /*transaction*/ )
            {
                EditorTransformCommands::alignSelectedObjects( TAxis, AlignKind::Center );
            }

            template <CoordinateAxis TAxis>
            static void commandDistribute( EditorTransaction& /*transaction*/ )
            {
                EditorTransformCommands::distributeSelectedObjects( TAxis );
            }

            static void commandSnapToGround( EditorTransaction& /*transaction*/ )
            {
                EditorTransformCommands::snapSelectedToGround();
            }

            /** @brief 선택한 오브젝트를 스폰한 프리팹의 경로입니다. 프리팹 인스턴스가 아니면 비어 있습니다. 놓인 프리팹 테이블은 메인 씬의 것이라 메인 선택을 본다. */
            static string findSelectedPrefabPath( GameObject*& pOutObj )
            {
                EditorContext& editorContext = editor::getSubsystem<EditorContext>();
                pOutObj                      = editor::getMainSceneSelection().getPrimaryObject();
                if ( pOutObj == nullptr )
                    return {};
                return string{ editorContext.getSubsystem<EditorWorkspaceSubsystem>().findPrefabPath( pOutObj ) };
            }

            static void commandApplyPrefabOverrides( EditorTransaction& /*transaction*/ )
            {
                // 선택한 인스턴스의 프리팹에만 쓴다. 포커스된 에셋 경로(콘텐츠 브라우저에서 마지막에 클릭한 씬, 머티리얼, 텍스처)를
                // 쓰면 그 파일을 프리팹으로 덮어쓰므로 주의한다.
                GameObject*  pObj = nullptr;
                const string path = findSelectedPrefabPath( pObj );
                if ( path.empty() )
                {
                    SW_LOG_WARNING_ID( "Editor.ApplyOverridesNeedsSelected", "Apply Overrides needs a selected prefab instance - nothing was written" );
                    return;
                }
                if ( EditorToolAssetCommands::applyPrefabOverridesToTemplate( pObj ) == false )
                    SW_LOG_ERROR_ID( "Editor.ApplyOverridesCouldNot", "Apply Overrides could not write '%#'", path.c_str() );
            }

            // ------------------------------------------------------------------------------
            // 2) 활성 조건. 테이블이 함수 포인터로 가리킨다
            // ------------------------------------------------------------------------------
            /** @brief RenderDoc 으로 다음 프레임을 캡처합니다(`viewport.renderDocCapture`). */
            static void commandRenderDocCapture() { RenderDocCapture::triggerCapture(); }

            /** @brief RenderDoc 이 이 프로세스에 붙어 있으면 true 입니다(`-renderdoc` 또는 RenderDoc 에서 실행). */
            static bool isRenderDocAvailable() { return RenderDocCapture::isAvailable(); }

            static bool isCompilerIdle()
            {
                IModuleCompiler* pCompiler = findSubsystem<IModuleCompiler>(); // 선택: Shipping 에는 모듈 컴파일러가 없다(GameModuleManager 가 SW_SHIPPING 에서 만들지 않는다)
                return pCompiler != nullptr && pCompiler->isCompiling() == false;
            }

            static bool isCompilerBusy()
            {
                IModuleCompiler* pCompiler = findSubsystem<IModuleCompiler>(); // 선택: Shipping 에는 모듈 컴파일러가 없다(GameModuleManager 가 SW_SHIPPING 에서 만들지 않는다)
                return pCompiler != nullptr && pCompiler->isCompiling();
            }

            /** @brief 전역 명령(정렬 · 분배 · 바닥에 붙이기)의 활성 조건 — 명령이 고칠 겨누는 창의 선택 수입니다. */
            static size_t selectedObjectCount()
            {
                const EditorSelectionSubsystem* pSelection = editor::getFocusedSelection();
                return pSelection != nullptr ? pSelection->getSelectedObjectCount() : 0;
            }

            static bool hasSelection()
            {
                return selectedObjectCount() >= 1;
            }

            static bool hasMultiSelection()
            {
                return selectedObjectCount() >= 2;
            }

            static bool hasPrefabInstanceSelected()
            {
                GameObject* pObj = nullptr;
                return findSelectedPrefabPath( pObj ).empty() == false;
            }

            // ------------------------------------------------------------------------------
            // 3) 기본 커맨드 테이블. 커맨드를 추가하려면 여기에 한 줄을 더한다
            // ------------------------------------------------------------------------------
            /** @brief 테이블의 항목 하나입니다. 동작만 든다 — 표시 · 배치는 `editor/commands/editor.commands.xml` 의 같은 id 줄이다. */
            struct CommandRow
            {
                const utf8* _pID;
                void ( *_pAction )();
                bool ( *_pEnabled )();
                EditorCommandEdit _edit; ///< `NoScene` 또는 `SceneUnrecorded` — 씬을 바꾸는 명령은 거래를 받는 표(`SceneCommandRow`)에 둔다
            };

            /** @brief 씬을 바꾸는 명령(`EditorCommandEdit::Scene`)의 항목입니다. 동작이 레지스트리가 연 거래 구간을 받는다 — 거래 없이 씬을 바꾸는 줄은 형식이 받지 않는다. */
            struct SceneCommandRow
            {
                const utf8* _pID;
                void ( *_pAction )( EditorTransaction& transaction );
                bool ( *_pEnabled )();
            };

            /**
             * @brief 에디터 커맨드의 원본 테이블입니다.
             * @details 툴팁 · 메뉴에 단축키를 손으로 적지 않는다. `drawCommandItem` 이 입력 맵의 바인딩으로 만들어 붙이므로 라벨과 실제 처리가 어긋나지 않는다.
             *          Exit 는 단축키를 적지 않는다 — Alt+F4 는 OS 가 창 닫기로 먼저 가로채는 조합이라 입력 맵이 처리하지 않는다.
             */
            inline static const CommandRow _s_arrCommandRow[] = {
                {       editorcommand::kSceneNew,                                  &commandNewScene,               nullptr,         EditorCommandEdit::NoScene},
                {      editorcommand::kSceneOpen,                                 &commandOpenScene,               nullptr,         EditorCommandEdit::NoScene},
                {                   "asset.save",      &EditorSceneFileCommands::saveFocusedOrScene,               nullptr,         EditorCommandEdit::NoScene},
                {              "scene.saveScene", &EditorSceneFileCommands::saveActiveSceneOrPrompt,               nullptr,         EditorCommandEdit::NoScene},
                {             "editor.quickOpen",                       &QuickLauncherPopup::toggle,               nullptr,         EditorCommandEdit::NoScene},
                {        "editor.commandPalette",                      &CommandPalettePopup::toggle,               nullptr,         EditorCommandEdit::NoScene},
                {                  "editor.exit",             &EditorSceneFileCommands::requestExit,               nullptr,         EditorCommandEdit::NoScene},
                {       editorcommand::kEditUndo,                                      &commandUndo,               nullptr,         EditorCommandEdit::History},
                {       editorcommand::kEditRedo,                                      &commandRedo,               nullptr,         EditorCommandEdit::History},
                {         "editor.themeSettings",                   &EditorMenuBar::openThemeDialog,               nullptr,         EditorCommandEdit::NoScene},
                {            "build.compileGame",                               &commandCompileGame,       &isCompilerIdle,         EditorCommandEdit::NoScene},
                {          "build.compileEditor",                             &commandCompileEditor,       &isCompilerIdle,         EditorCommandEdit::NoScene},
                {editorcommand::kBuildCompileAll,                                &commandCompileAll,       &isCompilerIdle,         EditorCommandEdit::NoScene},
                {                 "build.cancel",                               &commandCancelBuild,       &isCompilerBusy,         EditorCommandEdit::NoScene},
                {      editorcommand::kPlayStart,                                      &commandPlay,               nullptr,         EditorCommandEdit::NoScene},
                {          "viewport.screenshot",     &EditorScreenshotCommands::captureFocusedView,               nullptr,         EditorCommandEdit::NoScene},
                {    "viewport.renderDocCapture",                          &commandRenderDocCapture, &isRenderDocAvailable,         EditorCommandEdit::NoScene},
                {         "preset.loadComponent",                       &commandLoadComponentPreset,               nullptr, EditorCommandEdit::SceneUnrecorded}, // 파일 창을 연다 — 고르면 그때 기록한다
                {         "preset.saveComponent",                       &commandSaveComponentPreset,               nullptr,         EditorCommandEdit::NoScene},
            };

            /** @brief 씬을 바꾸는 명령의 표입니다. 한 번 실행이 되돌리기 한 단계다(`EditorCommandSubsystem::executeDesc` 가 거래를 연다). */
            inline static const SceneCommandRow _s_arrSceneCommandRow[] = {
                {"clipboard.pasteComponentValues",          &commandPasteComponentValues,                    nullptr},
                { "clipboard.pasteComponentAsNew",           &commandPasteComponentAsNew,                    nullptr},
                {        "transform.snapToGround",                  &commandSnapToGround,              &hasSelection},
                {              "transform.alignX",      &commandAlign<CoordinateAxis::X>,         &hasMultiSelection},
                {              "transform.alignY",      &commandAlign<CoordinateAxis::Y>,         &hasMultiSelection},
                {              "transform.alignZ",      &commandAlign<CoordinateAxis::Z>,         &hasMultiSelection},
                {         "transform.distributeX", &commandDistribute<CoordinateAxis::X>,         &hasMultiSelection},
                {         "transform.distributeY", &commandDistribute<CoordinateAxis::Y>,         &hasMultiSelection},
                {         "transform.distributeZ", &commandDistribute<CoordinateAxis::Z>,         &hasMultiSelection},
                {         "prefab.applyOverrides",          &commandApplyPrefabOverrides, &hasPrefabInstanceSelected}, // 프리팹 파일을 쓰고 놓인 인스턴스를 갱신 · 기록한다
            };
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    void EditorCommandGUI::registerDefaults()
    {
        EditorDefaultCommandsInternal::rebuild();
    }

    void EditorCommandGUI::syncWithRegistry()
    {
        const EditorDefaultCommandsInternal::GUIState& guiState     = getEditorState<EditorDefaultCommandsInternal::GUIState>();
        const uint32                                   textRevision = EditorDataLocalization::getRevision();
        const bool                                     bSynced      = EditorExtensionRegistry<EditorCommandRegistration>::getList().getGeneration() == guiState._syncedGeneration && textRevision == guiState._syncedTextRevision;
        if ( bSynced == false )
            registerDefaults();
        // 이번 UI 프레임의 메뉴 · 단추가 읽는다 — 판정(씬 · 선택 · 세션 읽기)은 Model 이 UI 앞에서 한 번 한다.
        editor::getSubsystem<EditorContext>().getSubsystem<EditorCommandSubsystem>().publishEnabledState();
    }

    void EditorDefaultCommandsInternal::rebuild()
    {
        // 컨텍스트가 없으면 메뉴가 통째로 비고 단축키가 동작하지 않는다 — 조용히 반환하지 않고 필수 서비스 조회가 모든 구성에서 멈춘다.
        EditorCommandSubsystem& registry = editor::getSubsystem<EditorContext>().getSubsystem<EditorCommandSubsystem>();
        registry.clear();
        EditorDefaultCommandsInternal::GUIState& guiState = getEditorState<EditorDefaultCommandsInternal::GUIState>();
        guiState._syncedGeneration                        = EditorExtensionRegistry<EditorCommandRegistration>::getList().getGeneration();
        guiState._syncedTextRevision                      = EditorDataLocalization::getRevision();

        // 표시 · 배치는 모듈마다 등록한 표시 파일이 정한다 — 다시 만들 때마다 읽는다(모듈 적재 · 해제로 파일 목록이 바뀐다).
        EditorCommandInfoSet texts;
        texts.loadRegistered();
        for ( const EditorDefaultCommandsInternal::CommandRow& row : EditorDefaultCommandsInternal::_s_arrCommandRow )
        {
            EditorCommandDesc desc{};
            desc._id = row._pID;
            if ( texts.apply( desc ) == false )
                continue;
            // 표의 명령은 모두 전역 명령이라 대상을 받지 않는다 — 대상을 버리고 부른다.
            if ( row._pAction != nullptr )
                desc._action = [pfnAction = row._pAction]( const EditorCommandTarget& /*target*/ )
                { pfnAction(); };
            if ( row._pEnabled != nullptr )
                desc._enabledPredicate = [pfnEnabled = row._pEnabled]( const EditorCommandTarget& /*target*/ )
                { return pfnEnabled(); };
            desc._edit = row._edit;

            registry.registerCommand( std::move( desc ) );
        }
        for ( const EditorDefaultCommandsInternal::SceneCommandRow& row : EditorDefaultCommandsInternal::_s_arrSceneCommandRow )
        {
            EditorCommandDesc desc{};
            desc._id = row._pID;
            if ( texts.apply( desc ) == false )
                continue;
            desc._sceneAction = [pfnAction = row._pAction]( const EditorCommandTarget& /*target*/, EditorTransaction& transaction )
            { pfnAction( transaction ); };
            if ( row._pEnabled != nullptr )
                desc._enabledPredicate = [pfnEnabled = row._pEnabled]( const EditorCommandTarget& /*target*/ )
                { return pfnEnabled(); };
            desc._edit = EditorCommandEdit::Scene;

            registry.registerCommand( std::move( desc ) );
        }
        // 확장 모듈과 다른 파일의 등록 항목(SW_EDITOR_COMMAND)을 테이블과 같은 레지스트리에 합친다.
        EditorCommandTableUtil::appendRegistrations( registry, texts );
        registry.applyMenuLabels( texts );
        texts.reportUnused();

        string report;
        if ( registry.validate( report ) == false )
            SW_LOG_ERROR_ID( "Editor.EditorCommandTableInconsistent", "The editor command table is inconsistent:\n%#", report.c_str() );
        // 명령이 가리키는 액션이 입력 맵에 없으면 그 단축키는 조용히 없는 것이 된다 — 표 · 등록 줄과 editor.input.xml 이 어긋난 것이다.
        const InputMap& inputMap = editor::getSubsystem<EditorContext>().getSubsystem<EditorInputActionSubsystem>().getShortcuts().getInputMap();
        for ( const EditorCommandDesc& desc : registry.getCommands() )
        {
            if ( desc._inputAction.empty() == false && inputMap.hasAction( hashed_string( desc._inputAction.c_str() ) ) == false )
                SW_LOG_ERROR_ID( "Editor.CommandNamesInputAction", "Command '%#' names input action '%#' that the editor input map does not have", desc._id.c_str(), desc._inputAction.c_str() );
        }
        // 단축키 데이터의 액션은 명령의 액션이거나 코드 액션이어야 한다 — 둘 다 아니면 오타 · 지운 명령의 남은 줄이라 그 키가 조용히 아무 일도 하지 않는다.
        vector<string> listUnknownAction;
        vector<string> listMissingAction;
        EditorShortcutMap::collectActionMismatches( inputMap.getActionNames(), registry.getCommands(), listUnknownAction, listMissingAction );
        for ( const string& action : listUnknownAction )
            SW_LOG_ERROR_ID( "Editor.InputActionNotCommand", "editor.input.xml action '%#' is neither a command's input action nor a code action (EditorInputActionNames.h)", action.c_str() );
        for ( const string& action : listMissingAction )
            SW_LOG_ERROR_ID( "Editor.CodeActionNotInInputMap", "Code input action '%#' (EditorInputActionNames.h) is missing from editor.input.xml", action.c_str() );
        // 코드가 그리는 메뉴 경로에 테이블의 항목이 하나도 없으면 그 메뉴(툴바 팝업)가 비어 있는 채로 뜬다.
        for ( const utf8* pHostedPath : commandmenu::kArrHostedMenuPath )
        {
            if ( registry.findMenu( pHostedPath ) == nullptr )
                SW_LOG_ERROR_ID( "Editor.MenuPathDrawnCode", "Menu path '%#' is drawn by code but no command row uses it - the menu is empty", pHostedPath );
        }
    }
} // namespace sw::editor
