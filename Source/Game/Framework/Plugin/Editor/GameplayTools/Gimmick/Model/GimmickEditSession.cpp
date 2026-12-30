#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/Model/GimmickEditSession.h"

#include "Core/Base/TypeAliases.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/Model/GimmickGraphEditModel.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"

#include "Foundation/Reflection/TypeInfo.h"

// `GimmickGraphEditModel` 과 `GimmickComponent` 사이의 읽기 · 쓰기입니다. 컴포넌트는 노드 · 대상 · 배선 · 주석 목록을 getter 없이 비공개로 두고, 여기서 `PrivateField` 로 읽고 쓴다. 쓴 뒤에는 컴포넌트의 `onPropertyChanged` 를 불러 회로를 다시 짓는다(인스펙터가 속성을 고친 것과 같은 알림).
namespace sw::editor
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kGimmickEditSessionField{};
        template <>
        constexpr PrivateField<&GimmickComponent::_listNode> kGimmickEditSessionField<struct ListNode>{};
        template <>
        constexpr PrivateField<&GimmickComponent::_listNodeTarget> kGimmickEditSessionField<struct ListNodeTarget>{};
        template <>
        constexpr PrivateField<&GimmickComponent::_listWire> kGimmickEditSessionField<struct ListWire>{};
        template <>
        constexpr PrivateField<&GimmickComponent::_listComment> kGimmickEditSessionField<struct ListComment>{};
        template <>
        constexpr PrivateField<&GimmickComponent::_contentRevision> kGimmickEditSessionField<struct ContentRevision>{};

        /**
         * @struct GimmickGraphUtil
         * @brief 모델 ↔ 컴포넌트 변환입니다.
         */
        struct GimmickGraphUtil
        {
            /** @brief 컴포넌트가 저장한 목록으로 @p outModel 을 채웁니다. */
            static void load( const GimmickComponent& component, GimmickGraphEditModel& outModel );
            /** @brief 모델의 목록을 컴포넌트에 쓰고 회로를 다시 짓습니다. */
            static void apply( GimmickComponent& component, const GimmickGraphEditModel& model );
            /** @brief 컴포넌트가 저장한 내용의 서명입니다(`GimmickGraphEditModel::computeSignature` 와 같은 값). 저장 목록 판이 바뀐 프레임에만 부른다(`GimmickEditSession::sync`). */
            static uint64 computeSignature( const GimmickComponent& component );
        };

        struct GimmickEditSessionInternal
        {
            /** @brief 겨누는 창의 선택에서 회로를 가진 첫 오브젝트의 회로입니다 — 고른 오브젝트의 컴포넌트를 고치는 창(디테일 패널의 확장)이라 미리보기 창의 오브젝트도 편집한다. */
            [[nodiscard]] static GimmickComponent* findSelectedCircuit()
            {
                const EditorSelectionSubsystem* pSelection = editor::EditorFocusUtil::getFocusedSelection();
                if ( pSelection == nullptr )
                    return nullptr;
                const GameObject* pObject = pSelection->findSelectedCandidate( []( const GameObject& object )
                { return object.getComponent<GimmickComponent>() != nullptr; } );
                return pObject != nullptr ? pObject->getComponent<GimmickComponent>() : nullptr;
            }

            [[nodiscard]] static GimmickComponent* findHeldCircuit( const GameObjectHandle& ownerHandle )
            {
                GameObject* pOwner = ownerHandle.isValid() ? EditorSceneUtil::findGameObject( ownerHandle ) : nullptr;
                return pOwner != nullptr ? pOwner->getComponent<GimmickComponent>() : nullptr;
            }
        };
    } // namespace

    GimmickSyncResult GimmickEditSession::sync( GimmickGraphEditModel& outModel, uint64 signature )
    {
        // 선택에 회로가 없으면 보던 회로를 이어서 본다 - 대상 오브젝트를 고르려고 다른 오브젝트를 고른 경우다
        GimmickComponent* pCircuit = GimmickEditSessionInternal::findSelectedCircuit();
        if ( pCircuit == nullptr )
            pCircuit = GimmickEditSessionInternal::findHeldCircuit( _ownerHandle );
        if ( pCircuit == nullptr )
        {
            _ownerHandle = GameObjectHandle{};
            return GimmickSyncResult::NoCircuit;
        }

        const GameObjectHandle handle = pCircuit->getOwner().getHandle();
        GimmickSyncResult      result = GimmickSyncResult::Unchanged;
        if ( handle != _ownerHandle )
        {
            result = GimmickSyncResult::OwnerChanged;
        }
        else if ( kGimmickEditSessionField<ContentRevision>.read( *pCircuit ) != _seenRevision )
        {
            // 판이 바뀐 프레임에만 내용을 대조한다. 판은 상태 쓰기처럼 목록을 안 바꾸는 알림에도 바뀌므로, 내용이 같으면 다시 읽지 않아 끌던 배치를 잃지 않는다.
            _seenRevision = kGimmickEditSessionField<ContentRevision>.read( *pCircuit );
            if ( GimmickGraphUtil::computeSignature( *pCircuit ) != signature )
                result = GimmickSyncResult::Reloaded; // 되돌리기나 인스펙터가 바깥에서 바꿨다
        }
        if ( result == GimmickSyncResult::Unchanged )
            return result;

        _ownerHandle  = handle;
        _seenRevision = kGimmickEditSessionField<ContentRevision>.read( *pCircuit );
        GimmickGraphUtil::load( *pCircuit, outModel );
        return result;
    }

    string GimmickEditSession::getOwnerName() const
    {
        string name;
        if ( tryGetObjectName( _ownerHandle, name ) == false )
            name.clear();
        return name;
    }

    bool GimmickEditSession::tryGetObjectName( const GameObjectHandle& handle, string& outName ) const
    {
        const GameObject* pObject = handle.isValid() ? EditorSceneUtil::findGameObject( handle ) : nullptr;
        if ( pObject == nullptr )
            return false;
        outName = pObject->getName().c_str();
        return true;
    }

    GameObjectHandle GimmickEditSession::findFirstSelectedObject() const
    {
        // 회로(`sync`)와 같은 선택에서 고른다 — 대상은 회로와 같은 씬에 있어야 한다.
        const EditorSelectionSubsystem* pSelection = editor::EditorFocusUtil::getFocusedSelection();
        const GameObject*               pFirst     = pSelection != nullptr ? pSelection->findSelectedObject( []( const GameObject& )
        { return true; } )
                                                                           : nullptr;
        return pFirst != nullptr ? pFirst->getHandle() : GameObjectHandle{};
    }

    bool GimmickEditSession::commit( const GimmickGraphEditModel& model, const utf8* pLabel )
    {
        GimmickComponent* pCircuit = GimmickEditSessionInternal::findHeldCircuit( _ownerHandle );
        if ( pCircuit == nullptr )
            return false;
        EditorTransaction transaction;
        const bool        bCommitted = transaction.modify( &pCircuit->getOwner(), pLabel, [pCircuit, &model]
        {
            GimmickGraphUtil::apply( *pCircuit, model );
            return true;
        } );
        if ( bCommitted )
            _seenRevision = kGimmickEditSessionField<ContentRevision>.read( *pCircuit ); // 방금 쓴 내용은 창의 모델과 같다 — 다음 `sync` 가 이 판의 바뀜을 바깥 변경으로 읽지 않는다
        return bCommitted;
    }

    void GimmickGraphUtil::load( const GimmickComponent& component, GimmickGraphEditModel& outModel )
    {
        outModel.populate( kGimmickEditSessionField<ListNode>.read( component ), kGimmickEditSessionField<ListNodeTarget>.read( component ), kGimmickEditSessionField<ListWire>.read( component ), kGimmickEditSessionField<ListComment>.read( component ) );
    }

    uint64 GimmickGraphUtil::computeSignature( const GimmickComponent& component )
    {
        GimmickGraphEditModel scratch( GameInstanceSubsystem::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry() );
        load( component, scratch );
        return scratch.computeSignature();
    }

    void GimmickGraphUtil::apply( GimmickComponent& component, const GimmickGraphEditModel& model )
    {
        model.exportTo( kGimmickEditSessionField<ListNode>.edit( component ), kGimmickEditSessionField<ListNodeTarget>.edit( component ), kGimmickEditSessionField<ListWire>.edit( component ), kGimmickEditSessionField<ListComment>.edit( component ) );
        component.onPropertyChanged( component.getTypeInfo()->requireCodeProperty( hashed_string( "_listNode" ) ).getPropertyName() ); // 인스펙터가 속성을 고쳤을 때와 같은 알림 - 회로를 다시 짓는다
    }
} // namespace sw::editor
