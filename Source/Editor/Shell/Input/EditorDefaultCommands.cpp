/**
 * @file EditorDefaultCommands.cpp
 * @brief 기본 커맨드의 등록 줄(이름 · 툴팁 · 메뉴 · 기본 키 · 동작 · 활성 조건)입니다. 씬 · 선택 · 작업 공간을 보는 쪽이다 — 메뉴 · 단추 그리기(`EditorCommandGUI.cpp`)는 이 파일을 보지 않는다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/RenderDoc/RenderDocCapture.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/Asset/EditorToolAssetCommands.h"
#include "Editor/Base/Commands/Diagnostics/EditorGlobalVariableCommands.h"
#include "Editor/Base/Commands/EditorCommandIDs.h"
#include "Editor/Base/Commands/EditorCommandInfo.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/Play/EditorScreenshotCommands.h"
#include "Editor/Base/Commands/Scene/EditorGameObjectCommands.h"
#include "Editor/Base/Commands/Scene/EditorSceneFileCommands.h"
#include "Editor/Base/Commands/Scene/EditorTransformCommands.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Localization/EditorDataLocalization.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/IEditorPanelSubsystem.h"
#include "Editor/Base/Workspace/Layout/EditorPanelID.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Selection/ObjectClipboardSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorUndoCommands.h"
#include "Editor/Shell/Backend/Model/FileDialog.h"
#include "Editor/Shell/GUI/EditorMenuBar.h"
#include "Editor/Shell/GUI/Popup/QuickSearchPopup.h"
#include "Editor/Shell/Input/EditorCommandGUI.h"
#include "Editor/Shell/Input/EditorInputActionSubsystem.h"

#include "Engine/Base/Module/IModuleCompiler.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Scene/SceneDocument.h"

namespace sw::editor
{
    namespace
    {
        struct EditorDefaultCommandsInternal
        {
            // ------------------------------------------------------------------------------
            // 1) 커맨드 동작. 파일 끝의 등록 줄이 함수 포인터로 가리킨다
            //
            // 여기 있는 함수는 모두 등록 줄이 받는 시그니처에 맞추는 일을 한다. 대상이 이미 `void()` 나 `bool()` 이라면 등록 줄이
            // 그 함수를 직접 가리키면 되고, 감싸는 것은 이름만 하나 늘리는 일이다. `saveFocusedOrScene`, `requestExit`,
            // `QuickSearchPopup::toggleMode` 등은 등록 줄이 직접 가리킨다.
            //
            // 그러니 여기에 새 함수를 만들기 전에 직접 가리킬 수 없는 이유가 있어야 한다. 남아 있는 함수의 이유는 셋 중
            // 하나다.
            //   - 반환형을 맞춘다: `runNewScene` (대상은 `bool` 을 반환하는데 등록 줄은 `void()` 를 받는다)
            //   - 인자를 고정한다: `runAlign<TAxis>` (대상이 축과 정렬 두 인자를 받는다)
            //   - 대상을 찾아온다: `runUndo` (`EditorUndoCommands` 가 포커스 창의 스택을 찾는다)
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
                const string sceneID = editor::EditorSubsystem::getSubsystem<AssetPaths>().toAssetID( FileUtil::toDiskPath( listPath[0] ) );
                if ( sceneID.empty() )
                {
                    SW_LOG_ERROR_ID( "Editor.OpenSceneOutsideContent", "Open Scene: '%#' is outside the content root and every mounted disk domain", listPath[0] );
                    warn( SW_LOCKEY( "EdCommon", "NotifySceneTitle" ), SW_LOCKEY( "EdCommon", "NotifySceneOpenFailed" ) );
                    return;
                }
                editor::EditorSubsystem::getSubsystem<EditorSceneSessionSubsystem>().requestLoadScene( sceneID );
            }

            /// @brief 테이블은 `void()` 를 요구하는데 `tryCreateNewScene` 은 `bool` 을 반환합니다. 이 차이를 맞추려고 둡니다.
            static void runNewScene()
            {
                // 실패 사유(플레이 중, SceneSubsystem 없음)는 tryCreateNewScene 이 직접 처리한다.
                (void)EditorSceneFileCommands::tryCreateNewScene();
            }

            static void runOpenScene()
            {
                FileDialogParams params{};
                params._type               = FileDialogParams::Type::Open;
                params._title              = "Open Scene";
                params._description        = "Scene";
                params._bEnableMultiselect = false;
                // 씬 이름은 쿠커의 규칙 하나를 따른다(`EditorAssetTypeRegistry` → `AssetCookPath`). 맨 `.xml` 은 쿠커가 쿠킹하지 않는 이름이다.
                EditorAssetTypeRegistry::appendSuffixes( EditorAssetType{ SceneDocument::kAssetType }, params._listFilterExtension );

                params._initialFolder = EditorPaths::getSceneDialogFolderPath(); // 저장 대화상자와 같은 폴더(없으면 대화상자가 정한다)

                FileDialog::open( params, SW_DELEGATE_FUNCTION( FileDialogDelegate, onOpenSceneDialogResult ) );
            }

            // 포커스된 툴 창(미리보기 씬)이 자기 스택을 걸었으면 그것을 — 미리보기 창의 Undo 가 메인 씬 기록을 건드리지 않는다.
            /** @brief 되돌리기 입구는 하나다(`EditorUndoCommands`) — History 창과 같은 판정을 거친다. */
            static void runUndo() { (void)EditorUndoCommands::undo(); }

            static void runRedo() { (void)EditorUndoCommands::redo(); }

            /** @brief 모듈 컴파일러입니다. 선택이다 — Shipping 에는 없다(GameHostLoop 가 SW_SHIPPING 에서 만들지 않는다). */
            static IModuleCompiler* findCompiler() { return EditorSubsystem::findSubsystem<IModuleCompiler>(); }

            static void runCompileGame()
            {
                IModuleCompiler* pCompiler = findCompiler();
                if ( pCompiler != nullptr )
                    pCompiler->compileModule( IModuleCompiler::kGameModuleName );
            }

            static void runCompileEditor()
            {
                IModuleCompiler* pCompiler = findCompiler();
                if ( pCompiler != nullptr )
                    pCompiler->compileModule( IModuleCompiler::kEditorTargetName );
            }

            static void runCompileAll()
            {
                IModuleCompiler* pCompiler = findCompiler();
                if ( pCompiler != nullptr )
                    pCompiler->compileAll();
            }

            static void runCancelBuild()
            {
                IModuleCompiler* pCompiler = findCompiler();
                if ( pCompiler != nullptr )
                    pCompiler->cancel();
            }

            static void runPlay()
            {
                const bool bWarnUnsavedBeforePlay = editor::EditorSubsystem::getSubsystem<EditorSceneSessionSubsystem>().isSceneUnsaved() && EditorPlaySessionSubsystem::getUIState().isStopped();
                if ( bWarnUnsavedBeforePlay )
                {
                    editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyPlayTitle" ), SW_LOCKEY( "EdCommon", "NotifyPlayUnsaved" ),
                                                                                                 NotificationType::Warning } );
                    return;
                }
                // 이 UI 프레임 뒤 게임 틱 시작에 적용된다(UI 출력 계약). 단축키 Play 는 카메라에서 시작을 쓰지 않으므로 앞 툴바 세션이 남긴 시작 위치를 지운다(언리얼 Play 도 "Play From Here" 가 아니면 기본 시작점).
                EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeStart( EditorPlaySessionMode::Play, false ) );
            }

            /** @brief 단축키 창을 엽니다. 창은 방금 쓰던 창의 키를 맨 위에 보인다. */
            static void runOpenShortcuts() { (void)editor::EditorSubsystem::getSubsystem<IEditorPanelSubsystem>().focusPanel( editorpanel::kShortcuts ); }

            /** @brief 전역 명령이 고칠 오브젝트 — 겨누는 창의 선택의 주 오브젝트입니다(언리얼은 포커스된 툴킷의 명령 목록이 받는다). */
            static GameObject* getPrimaryObject()
            {
                const EditorSelectionSubsystem* pSelection = editor::EditorFocusUtil::getFocusedSelection();
                return pSelection != nullptr ? pSelection->getPrimaryObject() : nullptr;
            }

            /** @brief 인스펙터에서 고른 컴포넌트입니다. 컴포넌트 고르기는 메인 씬 창(계층 · 뷰포트)만 하므로 메인 씬의 선택에서 찾는다. */
            static Component* findSelectedComponent()
            {
                GameObject* pObject = editor::EditorFocusUtil::getMainSceneSelection().getPrimaryObject();
                if ( pObject == nullptr )
                    return nullptr;
                const uint64 componentID = editor::EditorFocusUtil::getMainSceneSelection().getSelectedComponentID();
                if ( componentID == 0 )
                    return nullptr;
                return pObject->findComponentByID( componentID );
            }

            static void warn( const utf8* pTitle, const utf8* pDetail )
            {
                editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( { pTitle, pDetail, NotificationType::Warning } );
            }

            /** @brief 붙여넣기 대상 @p pTarget 이 있고 복사한 컴포넌트가 있으면 클립보드를, 아니면 알리고 nullptr 입니다(@p pMissingTargetKey 는 대상이 없을 때의 글). */
            static const ObjectClipboardSubsystem* findPasteSource( const void* pTarget, const utf8* pMissingTargetKey )
            {
                if ( pTarget == nullptr )
                {
                    warn( SW_LOCKEY( "EdCommon", "NotifyPasteTitle" ), pMissingTargetKey );
                    return nullptr;
                }
                const ObjectClipboardSubsystem& clipboard = editor::EditorSubsystem::getSubsystem<ObjectClipboardSubsystem>();
                if ( clipboard.hasCopiedComponent() == false )
                {
                    warn( SW_LOCKEY( "EdCommon", "NotifyPasteTitle" ), SW_LOCKEY( "EdCommon", "NotifyClipboardEmpty" ) );
                    return nullptr;
                }
                return &clipboard;
            }

            static void runPasteComponentValues( EditorTransaction& /*transaction*/ )
            {
                Component*                      pComp      = findSelectedComponent();
                const ObjectClipboardSubsystem* pClipboard = findPasteSource( pComp, SW_LOCKEY( "EdCommon", "NotifySelectComponent" ) );
                if ( pClipboard != nullptr )
                    (void)EditorTransformCommands::pasteCopiedComponentValues( *pClipboard, pComp ); // 실패는 붙여넣기 함수가 로그로 알린다
            }

            static void runPasteComponentAsNew( EditorTransaction& /*transaction*/ )
            {
                GameObject*                     pObject    = getPrimaryObject();
                const ObjectClipboardSubsystem* pClipboard = findPasteSource( pObject, SW_LOCKEY( "EdCommon", "NotifySelectObject" ) );
                if ( pClipboard != nullptr )
                    (void)EditorTransformCommands::pasteCopiedComponentAsNew( *pClipboard, pObject ); // 실패는 붙여넣기 함수가 로그로 알린다
            }

            /**
             * @brief 프리셋 창 결과가 가리킬 컴포넌트를 게임 단계에서 id 로 다시 찾습니다(창이 열린 동안 선택이 바뀌어도 창을 연 대상에 쓴다). 사라졌으면 알리고 nullptr 입니다.
             * @details 창을 연 순간의 id 만 붙잡는다 — 포인터는 대화상자가 열린 동안 낡는다.
             */
            static Component* findPresetComponent( uint64 componentID )
            {
                EditorCommandTarget target{};
                target._type       = EditorCommandTargetType::Component;
                target._hoveredID  = componentID;
                GameObject* pOwner = nullptr;
                Component*  pComp  = EditorGameObjectCommands::findTargetComponent( target, pOwner );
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
                EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [componentID, presetPath]( EditorTransaction& transaction )
                {
                    if ( EditorPlaySessionSubsystem::validateSceneEdit( "Load Component Preset" ) == false ) // 창이 열린 동안 플레이 · 베이크가 시작됐을 수 있다
                        return;
                    Component* pComp = findPresetComponent( componentID );
                    if ( pComp != nullptr && EditorTransformCommands::loadComponentPreset( transaction, pComp, presetPath ) == false )
                        warn( SW_LOCKEY( "EdCommon", "NotifyPresetTitle" ), SW_LOCKEY( "EdCommon", "NotifyPresetApplyFailed" ) );
                } );
            }

            /** @brief 프리셋 저장 창의 결과(UI 프레임)를 게임 단계로 넘깁니다 — 컴포넌트 값을 읽는 일도 씬을 쥔 쪽이 한다. 씬을 바꾸지 않아 거래는 빈 채로 닫힌다. */
            static void requestSavePreset( uint64 componentID, const AbsolutePath& presetPath )
            {
                EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [componentID, presetPath]( EditorTransaction& /*transaction*/ )
                {
                    const Component* pComp = findPresetComponent( componentID );
                    if ( pComp != nullptr && EditorTransformCommands::saveComponentPresetTo( pComp, presetPath ) == AssetWriteResult::Failed ) // 거절은 문이 이미 알렸다
                        warn( SW_LOCKEY( "EdCommon", "NotifyPresetTitle" ), SW_LOCKEY( "EdCommon", "NotifyPresetWriteFailed" ) );
                } );
            }

            /** @brief 고른 컴포넌트의 프리셋 파일 창을 열고, 고른 파일을 @p pRequest 로 게임 단계에 넘깁니다. 컴포넌트를 고르지 않았으면 알립니다. */
            static void openComponentPresetDialog( FileDialogParams::Type type, const utf8* pTitle, vector<string> listFilterExtension,
                                                   void ( *pRequest )( uint64, const AbsolutePath& ) )
            {
                const Component* pComp = findSelectedComponent();
                if ( pComp == nullptr )
                {
                    warn( SW_LOCKEY( "EdCommon", "NotifyPresetTitle" ), SW_LOCKEY( "EdCommon", "NotifySelectComponent" ) );
                    return;
                }
                FileDialogParams params{};
                params._type                = type;
                params._title               = pTitle;
                params._description         = "Component Preset";
                params._bEnableMultiselect  = false;
                params._listFilterExtension = std::move( listFilterExtension );
                params._initialFolder       = EditorGlobalVariableCommands::getComponentPresetFolderPath().str();
                const uint64 componentID    = pComp->getComponentID();
                FileDialog::open( params, SW_DELEGATE_LAMBDA( FileDialogDelegate, [componentID, pRequest]( const vector<string>& listPath )
                {
                    if ( listPath.empty() == false )
                        pRequest( componentID, FileUtil::toDiskPath( listPath[0] ) );
                } ) );
            }

            static void runLoadComponentPreset()
            {
                openComponentPresetDialog( FileDialogParams::Type::Open, "Load Component Preset", { string( EditorTransformCommands::kComponentPresetSuffix ), ".xml" }, &requestLoadPreset );
            }

            static void runSaveComponentPreset()
            {
                openComponentPresetDialog( FileDialogParams::Type::Save, "Save Component Preset", { string( EditorTransformCommands::kComponentPresetSuffix ) }, &requestSavePreset );
            }

            // 씬 명령은 `void( EditorTransaction& )` 를 받으므로 인자를 고정하는 함수는 필요하지만, 축마다 함수를 만들 이유는 없다. 축을 템플릿 인자로 받으면 등록 줄은 `&runAlign<CoordinateAxis::X>` 로 가리킨다.
            // 축이 늘어나도 여기서 고칠 것은 없다.
            template <CoordinateAxis TAxis>
            static void runAlign( EditorTransaction& /*transaction*/ )
            {
                EditorTransformCommands::alignSelectedObjects( TAxis, AlignType::Center );
            }

            template <CoordinateAxis TAxis>
            static void runDistribute( EditorTransaction& /*transaction*/ )
            {
                EditorTransformCommands::distributeSelectedObjects( TAxis );
            }

            static void runSnapToGround( EditorTransaction& /*transaction*/ )
            {
                EditorTransformCommands::snapSelectedToGround();
            }

            /** @brief 선택한 오브젝트를 스폰한 프리팹의 경로입니다. 프리팹 인스턴스가 아니면 비어 있습니다. 놓인 프리팹 테이블은 메인 씬의 것이라 메인 선택을 본다. */
            static string findSelectedPrefabPath( GameObject*& pOutObject )
            {
                pOutObject = editor::EditorFocusUtil::getMainSceneSelection().getPrimaryObject();
                if ( pOutObject == nullptr )
                    return {};
                return string{ editor::EditorSceneUtil::findPrefabPath( pOutObject ) };
            }

            static void runApplyPrefabOverrides( EditorTransaction& /*transaction*/ )
            {
                // 선택한 인스턴스의 프리팹에만 쓴다. 포커스된 에셋 경로(콘텐츠 브라우저에서 마지막에 클릭한 씬, 머티리얼, 텍스처)를
                // 쓰면 그 파일을 프리팹으로 덮어쓰므로 주의한다.
                GameObject*  pObject = nullptr;
                const string path    = findSelectedPrefabPath( pObject );
                if ( path.empty() )
                {
                    SW_LOG_WARNING_ID( "Editor.ApplyOverridesNeedsSelected", "Apply Overrides needs a selected prefab instance - nothing was written" );
                    return;
                }
                if ( EditorToolAssetCommands::applyPrefabOverridesToAsset( pObject ) == false )
                    SW_LOG_ERROR_ID( "Editor.ApplyOverridesCouldNot", "Apply Overrides could not write '%#'", path.c_str() );
            }

            // ------------------------------------------------------------------------------
            // 2) 활성 조건. 등록 줄이 함수 포인터로 가리킨다
            // ------------------------------------------------------------------------------
            // 아래 둘은 이름만 옮기는 전달이지만 지우지 않는다. `RenderDocCapture` 는 DevTools.dll 에서 가져온 함수라 MSVC 에서 그 주소가 상수식이 아니고,
            // `SW_EDITOR_COMMAND` 는 동작 · 활성 조건을 템플릿 인자로 받는다.
            /** @brief RenderDoc 으로 다음 프레임을 캡처합니다(`viewport.renderDocCapture`). */
            static void runRenderDocCapture() { RenderDocCapture::triggerCapture(); }

            /** @brief RenderDoc 이 이 프로세스에 붙어 있으면 true 입니다(`-renderdoc` 또는 RenderDoc 에서 실행). */
            static bool isRenderDocAvailable() { return RenderDocCapture::isAvailable(); }

            static bool isCompilerIdle()
            {
                IModuleCompiler* pCompiler = findCompiler();
                return pCompiler != nullptr && pCompiler->isCompiling() == false;
            }

            static bool isCompilerBusy()
            {
                IModuleCompiler* pCompiler = findCompiler();
                return pCompiler != nullptr && pCompiler->isCompiling();
            }

            /** @brief 감시 값 `Editor.ModuleCompiling` 입니다. 모듈 컴파일러가 없는 구성이면 값이 없습니다. */
            [[nodiscard]] static bool tryGetModuleCompiling( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = isCompilerBusy() ? 1.0 : 0.0;
                return findCompiler() != nullptr;
            }

            /** @brief 전역 명령(정렬 · 분배 · 바닥에 붙이기)의 활성 조건 — 명령이 고칠 겨누는 창의 선택 수입니다. */
            static size_t getSelectedObjectCount()
            {
                const EditorSelectionSubsystem* pSelection = editor::EditorFocusUtil::getFocusedSelection();
                return pSelection != nullptr ? pSelection->getSelectedObjectCount() : 0;
            }

            static bool hasSelection()
            {
                return getSelectedObjectCount() >= 1;
            }

            static bool hasMultiSelection()
            {
                return getSelectedObjectCount() >= 2;
            }

            static bool hasPrefabInstanceSelected()
            {
                // 프레임마다 도는 활성 조건이라 경로를 `string` 으로 복사하지 않는다(`findSelectedPrefabPath` 는 동작 쪽)
                const GameObject* pObject = editor::EditorFocusUtil::getMainSceneSelection().getPrimaryObject();
                return editor::EditorSceneUtil::findPrefabPath( pObject ).empty() == false;
            }
        };
    } // namespace

    // 기본 명령도 확장 · 다른 파일과 같은 등록 줄(`SW_EDITOR_COMMAND`)로 올린다. 언리얼 `FUICommandInfo` 처럼 명령을 정의하는 길은 하나다.
    // 툴팁 글에 단축키를 적지 않는다(`drawCommandItem` 이 지금 키로 붙인다). Exit 는 단축키가 없다(Alt+F4 는 OS 가 창 닫기로 먼저 가로챈다).
    SW_EDITOR_COMMAND( DefaultSceneNew, EditorCommandIDs::kSceneNew, "New Scene", "Creates a new empty scene",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "File" ) ).inMenu( EditorMenuType::File, 1100 ),
                       &EditorDefaultCommandsInternal::runNewScene, nullptr, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultSceneOpen, EditorCommandIDs::kSceneOpen, "Open Scene...", "Opens an existing scene file (.scene.xml) from disk",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "FolderOpen" ) ).inMenu( EditorMenuType::File, 1110 ).withKey( Key::O, ModifierKey::Ctrl ),
                       &EditorDefaultCommandsInternal::runOpenScene, nullptr, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultAssetSave, "asset.save", "Save", "Saves the focused asset or the active scene",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Save" ) ).inMenu( EditorMenuType::File, 1120 ).withKey( Key::S, ModifierKey::Ctrl ),
                       &EditorSceneFileCommands::saveFocusedOrScene, nullptr, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultSceneSave, "scene.saveScene", "Save Scene", "Saves the active scene to disk",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Save" ) ).inMenu( EditorMenuType::File, 1130 ),
                       &EditorSceneFileCommands::saveActiveSceneOrPrompt, nullptr, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultQuickOpen, "editor.quickOpen", "Quick Open...", "Quickly searches for and opens assets, scenes and scripts",
                       EditorCommandInfo( "Editor", SW_EDITOR_ICON_NAME( "Search" ) ).inMenu( EditorMenuType::File, 1200 ).hiddenInPalette().withKey( Key::P, ModifierKey::Ctrl ),
                       &QuickSearchPopup::toggleMode<QuickSearchMode::QuickOpen>, nullptr, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultCommandPalette, "editor.commandPalette", "Command Palette...", "Searches for and runs editor commands and actions",
                       EditorCommandInfo( "Editor", SW_EDITOR_ICON_NAME( "Terminal" ) ).inMenu( EditorMenuType::File, 1210 ).hiddenInPalette().withKey( Key::P, ModifierKey::Ctrl | ModifierKey::Shift ).withKey( Key::Space, ModifierKey::Ctrl ),
                       &QuickSearchPopup::toggleMode<QuickSearchMode::CommandPalette>, nullptr, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultExit, "editor.exit", "Exit", "Exits the editor",
                       EditorCommandInfo( "File", SW_EDITOR_ICON_NAME( "Exit" ) ).inMenu( EditorMenuType::File, 1300 ),
                       &EditorSceneFileCommands::requestExit, nullptr, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultUndo, EditorCommandIDs::kEditUndo, "Undo", "Undoes the last edit",
                       EditorCommandInfo( "Edit", SW_EDITOR_ICON_NAME( "Undo" ) ).inMenu( EditorMenuType::Edit, 2100 ).withKey( Key::Z, ModifierKey::Ctrl ),
                       &EditorDefaultCommandsInternal::runUndo, nullptr, History, nullptr );
    SW_EDITOR_COMMAND( DefaultRedo, EditorCommandIDs::kEditRedo, "Redo", "Redoes the edit that was undone",
                       EditorCommandInfo( "Edit", SW_EDITOR_ICON_NAME( "Redo" ) ).inMenu( EditorMenuType::Edit, 2110 ).withKey( Key::Y, ModifierKey::Ctrl ).withKey( Key::Z, ModifierKey::Ctrl | ModifierKey::Shift ),
                       &EditorDefaultCommandsInternal::runRedo, nullptr, History, nullptr );
    SW_EDITOR_COMMAND( DefaultThemeSettings, "editor.themeSettings", "Theme & Look and Feel...", "Sets the editor theme preset, accent color and corner rounding",
                       EditorCommandInfo( "Editor", SW_EDITOR_ICON_NAME( "Palette" ) ).inMenu( EditorMenuType::Edit, 2200 ),
                       &EditorMenuBar::openThemeDialog, nullptr, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultCompileGame, "build.compileGame", "Compile Game (SWGame)", "Recompiles the game module (SWGame) right away with live coding",
                       EditorCommandInfo( "Build", SW_EDITOR_ICON_NAME( "Hammer" ) ).inMenu( EditorMenuType::Build, 3100 ).withKey( Key::F11, ModifierKey::Ctrl | ModifierKey::Alt ).withKey( Key::F7 ),
                       &EditorDefaultCommandsInternal::runCompileGame, &EditorDefaultCommandsInternal::isCompilerIdle, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultCompileEditor, "build.compileEditor", "Compile Editor (EditorModule)", "Recompiles the editor module (EditorModule) with live coding",
                       EditorCommandInfo( "Build", SW_EDITOR_ICON_NAME( "Wrench" ) ).inMenu( EditorMenuType::Build, 3110 ),
                       &EditorDefaultCommandsInternal::runCompileEditor, &EditorDefaultCommandsInternal::isCompilerIdle, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultCompileAll, EditorCommandIDs::kBuildCompileAll, "Compile All Modules", "Builds the engine and every game and editor module",
                       EditorCommandInfo( "Build", SW_EDITOR_ICON_NAME( "BuildAll" ) ).inMenu( EditorMenuType::Build, 3120 ).withKey( Key::B, ModifierKey::Ctrl | ModifierKey::Shift ),
                       &EditorDefaultCommandsInternal::runCompileAll, &EditorDefaultCommandsInternal::isCompilerIdle, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultCancelBuild, "build.cancel", "Cancel Build", "Cancels the compile in progress",
                       EditorCommandInfo( "Build", SW_EDITOR_ICON_NAME( "Cancel" ) ).inMenu( EditorMenuType::Build, 3200 ),
                       &EditorDefaultCommandsInternal::runCancelBuild, &EditorDefaultCommandsInternal::isCompilerBusy, NoScene, nullptr );
    SW_AUTOMATION_WATCH( editorModuleCompiling, "Editor.ModuleCompiling", "1 while a module build started by the editor runs", &EditorDefaultCommandsInternal::tryGetModuleCompiling, Simulation );
    // F1 은 게임(공용 입력 맵의 현황 창)이 쓰고 에디터 전역 키는 게임 창이 포커스여도 돌아 겹친다. Ctrl+/ 는 웹 편집기들이 단축키 도움말에 쓰는 키다.
    SW_EDITOR_COMMAND( DefaultShortcuts, "help.shortcuts", "Keyboard Shortcuts", "Lists every shortcut by the window it works in, and lets you change it",
                       EditorCommandInfo( "Editor", SW_EDITOR_ICON_NAME( "Keyboard" ) ).inMenu( EditorMenuType::Help, 9100 ).withKey( Key::Slash, ModifierKey::Ctrl ),
                       &EditorDefaultCommandsInternal::runOpenShortcuts, nullptr, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultPlayStart, EditorCommandIDs::kPlayStart, "Play", "Plays the scene in the editor",
                       EditorCommandInfo( "Play", SW_EDITOR_ICON_NAME( "Play" ) ),
                       &EditorDefaultCommandsInternal::runPlay, nullptr, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultScreenshot, "viewport.screenshot", "Screenshot", "Saves the focused view (game view or scene view) as PNG",
                       EditorCommandInfo( "Viewport", SW_EDITOR_ICON_NAME( "Camera" ) ).withKey( Key::F9 ),
                       &EditorScreenshotCommands::captureFocusedView, nullptr, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultRenderDocCapture, "viewport.renderDocCapture", "RenderDoc Capture", "Captures the next frame with RenderDoc (RenderDoc/)",
                       EditorCommandInfo( "Viewport", SW_EDITOR_ICON_NAME( "Bug" ) ).withKey( Key::F12, ModifierKey::Ctrl ),
                       &EditorDefaultCommandsInternal::runRenderDocCapture, &EditorDefaultCommandsInternal::isRenderDocAvailable, NoScene, nullptr );
    SW_EDITOR_COMMAND( DefaultLoadComponentPreset, "preset.loadComponent", "Load Component Preset", "Applies a .preset.xml file to the selected component",
                       EditorCommandInfo( "Preset", SW_EDITOR_ICON_NAME( "FolderOpen" ) ),
                       &EditorDefaultCommandsInternal::runLoadComponentPreset, nullptr, SceneUnrecorded, nullptr ); // 파일 창을 열고, 고르면 그때 기록한다
    SW_EDITOR_COMMAND( DefaultSaveComponentPreset, "preset.saveComponent", "Save Component Preset", "Writes the selected component to a preset file",
                       EditorCommandInfo( "Preset", SW_EDITOR_ICON_NAME( "Save" ) ),
                       &EditorDefaultCommandsInternal::runSaveComponentPreset, nullptr, NoScene, nullptr );

    // 씬을 바꾸는 명령은 한 번 실행이 되돌리기 한 단계다(`EditorCommandSubsystem::executeDesc` 가 거래를 연다).
    SW_EDITOR_COMMAND( DefaultPasteComponentValues, "clipboard.pasteComponentValues", "Paste Component Values", "Overwrites the selected component with the copied values",
                       EditorCommandInfo( "Clipboard", SW_EDITOR_ICON_NAME( "Copy" ) ),
                       &EditorDefaultCommandsInternal::runPasteComponentValues, nullptr, Scene, nullptr );
    SW_EDITOR_COMMAND( DefaultPasteComponentAsNew, "clipboard.pasteComponentAsNew", "Paste Component As New", "Adds the copied component to the selected object",
                       EditorCommandInfo( "Clipboard", SW_EDITOR_ICON_NAME( "Plus" ) ),
                       &EditorDefaultCommandsInternal::runPasteComponentAsNew, nullptr, Scene, nullptr );
    SW_EDITOR_COMMAND( DefaultSnapToGround, "transform.snapToGround", "Snap to Ground (Y=0)", "Moves the selected objects onto the ground plane (Y = 0)",
                       EditorCommandInfo( "Transform", SW_EDITOR_ICON_NAME( "Magnet" ) ).inMenu( EditorMenuType::ViewportAlign, 100 ),
                       &EditorDefaultCommandsInternal::runSnapToGround, &EditorDefaultCommandsInternal::hasSelection, Scene, nullptr );
    SW_EDITOR_COMMAND( DefaultAlignX, "transform.alignX", "Align X (Center)", "Aligns the centers of the selected objects on the X axis",
                       EditorCommandInfo( "Transform", SW_EDITOR_ICON_NAME( "Align" ) ).inMenu( EditorMenuType::ViewportAlign, 200 ),
                       &EditorDefaultCommandsInternal::runAlign<CoordinateAxis::X>, &EditorDefaultCommandsInternal::hasMultiSelection, Scene, nullptr );
    SW_EDITOR_COMMAND( DefaultAlignY, "transform.alignY", "Align Y (Center)", "Aligns the centers of the selected objects on the Y axis",
                       EditorCommandInfo( "Transform", SW_EDITOR_ICON_NAME( "Align" ) ).inMenu( EditorMenuType::ViewportAlign, 210 ),
                       &EditorDefaultCommandsInternal::runAlign<CoordinateAxis::Y>, &EditorDefaultCommandsInternal::hasMultiSelection, Scene, nullptr );
    SW_EDITOR_COMMAND( DefaultAlignZ, "transform.alignZ", "Align Z (Center)", "Aligns the centers of the selected objects on the Z axis",
                       EditorCommandInfo( "Transform", SW_EDITOR_ICON_NAME( "Align" ) ).inMenu( EditorMenuType::ViewportAlign, 220 ),
                       &EditorDefaultCommandsInternal::runAlign<CoordinateAxis::Z>, &EditorDefaultCommandsInternal::hasMultiSelection, Scene, nullptr );
    SW_EDITOR_COMMAND( DefaultDistributeX, "transform.distributeX", "Distribute X Evenly", "Spaces the selected objects evenly along the X axis",
                       EditorCommandInfo( "Transform", SW_EDITOR_ICON_NAME( "Align" ) ).inMenu( EditorMenuType::ViewportAlign, 300 ),
                       &EditorDefaultCommandsInternal::runDistribute<CoordinateAxis::X>, &EditorDefaultCommandsInternal::hasMultiSelection, Scene, nullptr );
    SW_EDITOR_COMMAND( DefaultDistributeY, "transform.distributeY", "Distribute Y Evenly", "Spaces the selected objects evenly along the Y axis",
                       EditorCommandInfo( "Transform", SW_EDITOR_ICON_NAME( "Align" ) ).inMenu( EditorMenuType::ViewportAlign, 310 ),
                       &EditorDefaultCommandsInternal::runDistribute<CoordinateAxis::Y>, &EditorDefaultCommandsInternal::hasMultiSelection, Scene, nullptr );
    SW_EDITOR_COMMAND( DefaultDistributeZ, "transform.distributeZ", "Distribute Z Evenly", "Spaces the selected objects evenly along the Z axis",
                       EditorCommandInfo( "Transform", SW_EDITOR_ICON_NAME( "Align" ) ).inMenu( EditorMenuType::ViewportAlign, 320 ),
                       &EditorDefaultCommandsInternal::runDistribute<CoordinateAxis::Z>, &EditorDefaultCommandsInternal::hasMultiSelection, Scene, nullptr );
    SW_EDITOR_COMMAND( DefaultApplyPrefabOverrides, "prefab.applyOverrides", "Apply Overrides", "Writes the changes of the selected instance back to its prefab",
                       EditorCommandInfo( "Prefab", SW_EDITOR_ICON_NAME( "Prefab" ) ),
                       &EditorDefaultCommandsInternal::runApplyPrefabOverrides, &EditorDefaultCommandsInternal::hasPrefabInstanceSelected, Scene, nullptr ); // 프리팹 파일을 쓰고 놓인 인스턴스를 갱신 · 기록한다
} // namespace sw::editor
