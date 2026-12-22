#include "pch.h"

#include "Editor/Common/Commands/Scene/EditorViewportPreview.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Task/TaskArgs.h"

#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"

#include "Engine/Animation/Component/SpriteAnimatorComponent.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Visual/2D/SpriteComponent.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct EditorViewportPreviewInternal
        {
            static GameObject* getPrimaryObject()
            {
                return editor::getSubsystem<EditorWorkspaceSubsystem>().getSelectedObject();
            }

            static bool matchesAnimationGraphPath( const SpriteAnimatorComponent* pAnimator, string_view graphPath )
            {
                if ( pAnimator == nullptr )
                    return false;
                if ( graphPath.empty() )
                    return true;
                const string& animatorPath = pAnimator->getAnimationGraphPath();
                if ( animatorPath.empty() )
                    return true;
                return PathText::isSameAssetID( animatorPath, graphPath ); // 둘 다 에셋 id 다
            }

            /** @brief 대사 미리보기 메서드의 시그니처( string graphPath, uint32 speakerID, string text ) -> GameObjectHandle 인지입니다. */
            static bool hasDialogueLineArgs( const FunctionInfo& method )
            {
                // 인자 타입은 넘길 C++ 타입의 내장 자리(`ReflectBuiltinOf<T>`)로 묻는다 — 이름 리터럴을 두지 않는다.
                const auto isParameterOf = []( const FunctionParameterInfo& parameter, ReflectBuiltinIndex builtinIndex )
                { return parameter._pType != nullptr && parameter._pType->_builtinIndex == builtinIndex; };
                const bool bSignature = method._listParameter.size() == 3 && isParameterOf( method._listParameter[0], ReflectBuiltinOf<string>::kIndex ) &&
                                        isParameterOf( method._listParameter[1], ReflectBuiltinOf<uint32>::kIndex ) && isParameterOf( method._listParameter[2], ReflectBuiltinOf<string>::kIndex );
                const bool bReturnsHandle = method._pReturnType != nullptr && method._pReturnType->_builtinIndex == ReflectBuiltinOf<GameObjectHandle>::kIndex;
                return bSignature && bReturnsHandle && method._invoker.isBound();
            }

            /**
             * @brief 프리뷰가 `MaterialCache` 에서 잡아 둔 머티리얼 경로입니다. 비어 있으면 잡은 것이 없습니다.
             * @details `acquire` 는 참조를 하나 늘립니다. 프리뷰가 가진 참조는 하나뿐입니다 — 부를 때마다 늘리기만 하면 편집할 때마다
             *          참조가 쌓여 그 머티리얼은 캐시에서 영영 지워지지 않습니다. 같은 경로면 다시 잡지 않고, 다른 경로로 갈
             *          때는 새 것을 메시에 건 뒤에 옛 것을 놓습니다(놓는 순간 사라질 수 있으므로 순서가 중요합니다).
             *          프로세스 정적 문자열이 아니라 에디터 범위의 상태 저장소에 둔다 — 범위마다 따로이고, 에디터 UI 스레드만 만진다(`EditorStateSubsystem`).
             *          사라질 때(단계 되돌리기 · 에디터 종료) 참조를 스스로 놓는다 — 저장소를 먼저 비우면 경로만 지워져 참조가 캐시에 남았다.
             */
            struct PreviewMaterialState
            {
                string _acquiredPath;

                ~PreviewMaterialState()
                {
                    // 선택 조회(②): 종료 경로라 호스트가 서비스 결합을 먼저 풀었을 수 있다 — 그때는 놓을 캐시도 없다.
                    AssetManager* const pAssets = _acquiredPath.empty() ? nullptr : editor::findSubsystem<AssetManager>();
                    if ( pAssets != nullptr )
                        pAssets->getAssetCache<MaterialCache>().release( _acquiredPath );
                }
            };
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    void EditorViewportPreview::applyAnimationNode( string_view nodeName, string_view graphPath )
    {
        if ( nodeName.empty() )
            return;

        const string nodeNameString{ nodeName };
        GameObject*  pPrimary = EditorViewportPreviewInternal::getPrimaryObject();
        if ( pPrimary != nullptr )
        {
            SpriteAnimatorComponent* pPrimaryAnimator = pPrimary->getComponent<SpriteAnimatorComponent>();
            if ( pPrimaryAnimator != nullptr )
                pPrimaryAnimator->play( nodeNameString, LoopMode::Once );
        }

        GameObjectManager* pManager = editor::getActiveObjectManager();
        if ( pManager == nullptr )
            return; // 선택(②): 미리보기는 씬이 없는 에디터에서도 열 수 있다. 재생할 대상이 없다
        vector<GameObject*> listObject;
        pManager->getAllGameObjects( DevSceneIterationAccess::getKey(), listObject );
        for ( GameObject* pObject : listObject )
        {
            if ( pObject == nullptr || pObject == pPrimary )
                continue;
            SpriteAnimatorComponent* pAnimator = pObject->getComponent<SpriteAnimatorComponent>();
            if ( EditorViewportPreviewInternal::matchesAnimationGraphPath( pAnimator, graphPath ) == false )
                continue;
            pAnimator->play( nodeNameString, LoopMode::Once );
        }
    }

    void EditorViewportPreview::applySequenceFrame( const SequenceAsset& asset, const SequenceBindingView& bindings, int32 frame, float32 framesPerSecond, SequencePlaybackState& inoutState )
    {
        GameObjectManager* pManager = editor::getActiveObjectManager();
        SequenceTimelineUtil::applyFrame( pManager, asset, bindings, frame, inoutState._cameraCut );
        SequenceTimelineUtil::applySpans( pManager, asset, bindings, frame, framesPerSecond, 1.0f, inoutState._listSpan ); // 미리보기는 지금 프레임만 맞춘다(속도 없음)
    }

    void EditorViewportPreview::applyDialogueLine( string_view graphPath, uint32 speakerID, string_view text )
    {
        GameObjectManager* pManager = editor::getActiveObjectManager();
        GameObjectHandle   speakerObject{};
        if ( pManager != nullptr )
        {
            vector<GameObject*> listObject;
            pManager->getAllGameObjects( DevSceneIterationAccess::getKey(), listObject );
            for ( GameObject* pObject : listObject )
            {
                if ( pObject == nullptr )
                    continue;
                const vector<Component*> listComp( pObject->getComponents().begin(), pObject->getComponents().end() );
                for ( Component* pComp : listComp )
                {
                    const TypeInfo* pType = ( pComp != nullptr ) ? pComp->getTypeInfo() : nullptr;
                    if ( pType == nullptr )
                        continue;
                    const FunctionInfo* pMethod = findPreviewMethod( *pType, kDialogueLinePreview );
                    if ( pMethod == nullptr )
                        continue;
                    if ( EditorViewportPreviewInternal::hasDialogueLineArgs( *pMethod ) == false )
                    {
                        SW_LOG_WARNING_ID( "EditorViewportPreview.EditorPreviewButDoesNot", "%#::%# is EditorPreview=%# but does not take ( string graphPath, uint32 speakerID, string text )",
                                           pType->_name.c_str(), pMethod->_name.c_str(), kDialogueLinePreview );
                        continue;
                    }
                    const TaskValue         result      = pMethod->_invoker( pComp, TaskArgs{ string{ graphPath }, speakerID, string{ text } } );
                    const GameObjectHandle* pBound      = result.getPointer<GameObjectHandle>();
                    const bool              bBoundValid = pBound != nullptr && pBound->isValid();
                    if ( speakerObject.isValid() == false && bBoundValid )
                        speakerObject = *pBound;
                }
            }
            // 화자는 그 그래프를 돌리는 컴포넌트의 화자 표가 정한 오브젝트다 — 묶인 곳이 없으면 고르지 않는다(이름으로 찾지 않는다).
            GameObject* pSpeaker = speakerObject.isValid() ? pManager->resolveGameObject( speakerObject ) : nullptr;
            if ( pSpeaker != nullptr )
                editor::getSubsystem<EditorWorkspaceSubsystem>().selectGameObject( pSpeaker );
        }
        if ( text.empty() == false )
            SW_LOG_INFO_ID( "EditorViewportPreview.DialoguePreview", "Dialogue preview [speaker %#]: %#", speakerID, string{ text }.c_str() );
    }

    const FunctionInfo* EditorViewportPreview::findPreviewMethod( const TypeInfo& type, string_view previewKind )
    {
        if ( previewKind.empty() )
            return nullptr;
        for ( const TypeInfo* pType : type.getTypeChain() )
        {
            for ( const FunctionInfo& method : pType->_listMethod )
            {
                if ( method._metadata->getEditor()._editorPreview == previewKind )
                    return &method;
            }
        }
        return nullptr;
    }

    void EditorViewportPreview::applyMaterial( Material* pMaterial, string_view assetPath )
    {
        string previousAcquiredPath;
        if ( assetPath.empty() == false )
        {
            AssetManager* pAssetManager = &editor::getSubsystem<AssetManager>(); // 필수 - 머티리얼 캐시가 없으면 미리보기가 참조를 못 쥔다
            {
                // 같은 경로를 다시 걸 때는 이미 보관하고 있는 참조를 그대로 쓴다. 부를 때마다 올리면 편집 한 번에 참조가 하나씩 쌓이고,
                // 그 머티리얼은 캐시에서 영영 지워지지 않는다.
                EditorViewportPreviewInternal::PreviewMaterialState& heldMaterial = getEditorState<EditorViewportPreviewInternal::PreviewMaterialState>();
                const bool                                           bAlreadyHeld = ( heldMaterial._acquiredPath == assetPath );
                Material*                                            pCached      = pAssetManager->getAssetCache<MaterialCache>().acquire( assetPath );
                if ( pCached != nullptr )
                {
                    if ( bAlreadyHeld )
                    {
                        // 방금 늘린 참조는 곧바로 되돌린다. 프리뷰가 가진 참조는 언제나 하나다.
                        pAssetManager->getAssetCache<MaterialCache>().release( assetPath );
                    }
                    else
                    {
                        previousAcquiredPath       = heldMaterial._acquiredPath;
                        heldMaterial._acquiredPath = string{ assetPath };
                    }

                    if ( pMaterial != nullptr )
                    {
                        if ( pCached->loadFromDetachedText( pMaterial->saveToString() ) == false )
                            SW_LOG_WARNING_ID( "EditorViewportPreview.MaterialPreviewCouldNot", "Material preview could not copy the edited material - the preview shows the cached one" );
                        pCached->rebuildPackedBuffer();
                        pMaterial = pCached;
                    }
                }
            }
        }

        GameObject* pPrimary = EditorViewportPreviewInternal::getPrimaryObject();

        MeshComponent* pMesh = ( pPrimary != nullptr ) ? pPrimary->getComponent<MeshComponent>() : nullptr;
        if ( pMesh != nullptr && pMaterial != nullptr )
            pMesh->setMaterial( pMaterial );

        // 옛 참조는 새 것을 건 뒤에 놓는다. 먼저 놓으면 참조가 0 이 되어 캐시가 지우는데,
        // 메시가 아직 그 포인터를 보관하고 있을 수 있다.
        if ( previousAcquiredPath.empty() == false )
            editor::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().release( previousAcquiredPath ); // 필수 - 놓지 못하면 참조가 샌다

        if ( pPrimary == nullptr )
            return;

        SpriteComponent* pSprite = pPrimary->getComponent<SpriteComponent>();
        if ( pSprite != nullptr && assetPath.empty() == false )
            pSprite->setMaterialPath( assetPath );
    }
} // namespace sw::editor
