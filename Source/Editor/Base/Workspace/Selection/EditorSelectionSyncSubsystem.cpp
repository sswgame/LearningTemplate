#include "pch.h"

#include "Editor/Base/Workspace/Selection/EditorSelectionSyncSubsystem.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/Rendering/Visual/2D/SpriteComponent.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw::editor
{
    namespace
    {
        struct EditorSelectionSyncSubsystemInternal
        {
            /** @brief 문맥 @p context 칸의 번호입니다(감시 값 — 시나리오가 "이 문맥이 바뀌었나" 를 Store · sameAs 로 본다). 채널이 없으면 값을 내지 않습니다. */
            [[nodiscard]] static bool tryGetSequence( EditorSelectionContext context, float64& outValue )
            {
                const EditorSelectionSyncSubsystem* pSync = editor::EditorSubsystem::findSubsystem<EditorSelectionSyncSubsystem>();
                if ( pSync == nullptr )
                    return false;
                outValue = static_cast<float64>( pSync->getEntry( context )._sequence );
                return true;
            }

            [[nodiscard]] static bool tryGetMainSequence( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetSequence( EditorSelectionContext::MainScene, outValue );
            }

            [[nodiscard]] static bool tryGetPreviewSequence( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetSequence( EditorSelectionContext::PreviewScene, outValue );
            }

            /** @brief 메인 씬 칸에 애셋이 있으면 1 입니다(콘텐츠 브라우저가 테두리로 보일 애셋). */
            [[nodiscard]] static bool tryGetMainAssetExists( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorSelectionSyncSubsystem* pSync = editor::EditorSubsystem::findSubsystem<EditorSelectionSyncSubsystem>();
                if ( pSync == nullptr )
                    return false;
                outValue = pSync->getEntry( EditorSelectionContext::MainScene )._assetPath.empty() ? 0.0 : 1.0;
                return true;
            }

            /** @brief 오브젝트 @p object 가 무슨 애셋에서 왔는지입니다 — 프리팹 인스턴스면 그 프리팹, 아니면 메시 · 스프라이트 텍스처. 없으면 빈 글입니다. */
            static string findObjectAssetPath( const GameObject& object )
            {
                // 프리팹 인스턴스가 먼저다 — 프리팹 안의 메시가 아니라 놓은 프리팹이 그 오브젝트의 애셋이다(언리얼 Sync to Content Browser 가 액터의 블루프린트를 고르는 것과 같다).
                const EditorWorkspaceSubsystem* pWorkspace = editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>();
                if ( pWorkspace != nullptr )
                {
                    const string_view prefabPath = pWorkspace->findPrefabPath( &object );
                    if ( prefabPath.empty() == false )
                        return string{ prefabPath };
                }
                const MeshComponent* pMesh = object.getComponent<MeshComponent>();
                if ( pMesh != nullptr && pMesh->getMeshID().empty() == false )
                    return pMesh->getMeshID();
                const SpriteComponent* pSprite = object.getComponent<SpriteComponent>();
                if ( pSprite != nullptr && pSprite->getTexturePath().empty() == false )
                    return pSprite->getTexturePath();
                return string{};
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( editorSelectionSyncMainSequence, "Editor.SelectionSyncMainSequence", "Channel number of the last main-scene selection change (the selection sync channel)",
                         &EditorSelectionSyncSubsystemInternal::tryGetMainSequence, Simulation );
    SW_AUTOMATION_WATCH( editorSelectionSyncPreviewSequence, "Editor.SelectionSyncPreviewSequence", "Channel number of the last preview-window selection change (the selection sync channel)",
                         &EditorSelectionSyncSubsystemInternal::tryGetPreviewSequence, Simulation );
    SW_AUTOMATION_WATCH( editorSelectionSyncMainHasAsset, "Editor.SelectionSyncMainHasAsset", "1 when the object selected in the main scene comes from an asset (prefab, mesh, sprite texture)",
                         &EditorSelectionSyncSubsystemInternal::tryGetMainAssetExists, Simulation );

    void EditorSelectionSyncSubsystem::onSelectionChanged( const EditorSelectionSubsystem& selection )
    {
        const GameObject* pPrimary = selection.getPrimaryObject();
        const string      asset    = pPrimary != nullptr ? EditorSelectionSyncSubsystemInternal::findObjectAssetPath( *pPrimary ) : string{};
        const uint64      objectID = pPrimary != nullptr ? pPrimary->getObjectID() : 0;
        if ( selection.isPreviewScope() )
        {
            // 미리보기 창의 선택은 자기 칸에만 — 메인 씬 칸을 건드리지 않는다(창의 부품이 메인 씬을 덮지 않는다).
            publish( EditorSelectionContext::PreviewScene, asset, objectID );
            return;
        }
        publish( EditorSelectionContext::MainScene, asset, objectID );
    }

    void EditorSelectionSyncSubsystem::publish( EditorSelectionContext context, string_view assetPath, uint64 objectID )
    {
        Entry&     entry       = _arrEntry[context];
        const bool bSameTarget = string_view{ entry._assetPath } == assetPath && entry._objectID == objectID;
        if ( entry._sequence != 0 && bSameTarget )
            return;
        entry._assetPath = string{ assetPath };
        entry._objectID  = objectID;
        entry._sequence  = _sequenceIDs.allocate();
    }

    const EditorSelectionSyncSubsystem::Entry& EditorSelectionSyncSubsystem::getEntry( EditorSelectionContext context ) const
    {
        return _arrEntry[context];
    }

    SW_EDITOR_SUBSYSTEM( EditorSelectionSyncSubsystem );
} // namespace sw::editor
