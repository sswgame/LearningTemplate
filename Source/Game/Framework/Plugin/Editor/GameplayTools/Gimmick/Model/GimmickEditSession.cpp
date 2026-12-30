#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/Model/GimmickEditSession.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Log/FatalFormat.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/Model/GimmickGraphEditModel.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"

#include "Foundation/Reflection/TypeInfo.h"

// `GimmickGraphEditModel` 과 `GimmickComponent` 사이의 읽기 · 쓰기입니다. 컴포넌트의 저장 목록(비공개 PROPERTY)을 리플렉션으로 읽고 씁니다. 컴포넌트는 노드 · 대상 · 배선 목록을 getter 없이 비공개 PROPERTY 로만 둔다(인스펙터와 직렬화기가 리플렉션으로 만진다). 에디터도 같은 길을 쓴다 — 컴포넌트 헤더에 편집기 전용 getter 를 더하지 않는다. 쓴 뒤에는 컴포넌트의 `onPropertyChanged` 를 불러 회로를 다시 짓는다(인스펙터가 속성을 고친 것과 같은 알림).
namespace sw::editor
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kGimmickEditSessionField{};
        template <>
        constexpr PrivateField<&GimmickComponent::_contentRevision> kGimmickEditSessionField<struct ContentRevision>{};

        /**
         * @struct GimmickGraphUtil
         * @brief 모델 ↔ 컴포넌트 변환입니다.
         */
        struct GimmickGraphUtil
        {
            /** @brief 컴포넌트의 저장 목록 넷(비공개 PROPERTY)입니다. */
            struct Lists
            {
                vector<GimmickNodeDesc>*  _pListNode{ nullptr };
                vector<GameObjectHandle>* _pListTarget{ nullptr };
                vector<GimmickWireDesc>*  _pListWire{ nullptr };
                vector<GraphCommentBox>*  _pListComment{ nullptr };
            };

            /**
             * @brief 저장 목록 넷을 리플렉션으로 찾습니다(`TypeInfo::requireCodeProperty`). 이름 · 형식이 어긋나면 코드 결함이라 멈춘다.
             * @details 읽기만 하는 `load` 도 이것을 지나므로 컴포넌트를 const 없이 받는다.
             */
            static Lists requireLists( GimmickComponent& component );
            /** @brief 컴포넌트가 저장한 목록으로 @p outModel 을 채웁니다. 컴포넌트는 읽기만 한다. */
            static void load( GimmickComponent& component, GimmickGraphEditModel& outModel );
            /** @brief 모델의 목록을 컴포넌트에 쓰고 회로를 다시 짓습니다. */
            static void apply( GimmickComponent& component, const GimmickGraphEditModel& model );
            /** @brief 컴포넌트가 저장한 내용의 서명입니다(`GimmickGraphEditModel::computeSignature` 와 같은 값). 저장 목록 판이 바뀐 프레임에만 부른다(`GimmickEditSession::sync`). */
            static uint64 computeSignature( GimmickComponent& component );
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
        return tryGetObjectName( _ownerHandle, name ) ? name : string{};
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

    GimmickGraphUtil::Lists GimmickGraphUtil::requireLists( GimmickComponent& component )
    {
        const TypeInfo& type      = *component.getTypeInfo();
        void* const     pInstance = &component;
        Lists           lists;
        lists._pListNode         = type.requireCodeProperty( hashed_string( "_listNode" ) ).getValuePointer<vector<GimmickNodeDesc>>( pInstance );
        lists._pListTarget       = type.requireCodeProperty( hashed_string( "_listNodeTarget" ) ).getValuePointer<vector<GameObjectHandle>>( pInstance );
        lists._pListWire         = type.requireCodeProperty( hashed_string( "_listWire" ) ).getValuePointer<vector<GimmickWireDesc>>( pInstance );
        lists._pListComment      = type.requireCodeProperty( hashed_string( "_listComment" ) ).getValuePointer<vector<GraphCommentBox>>( pInstance );
        const bool bTypeMismatch = lists._pListNode == nullptr || lists._pListTarget == nullptr || lists._pListWire == nullptr || lists._pListComment == nullptr;
        if ( bTypeMismatch )
            FatalFormat::reportFatalError( "GimmickComponent 의 저장 목록 형식이 편집기가 아는 형식과 다르다" );
        return lists;
    }

    void GimmickGraphUtil::load( GimmickComponent& component, GimmickGraphEditModel& outModel )
    {
        const Lists lists = requireLists( component );
        outModel.populate( *lists._pListNode, *lists._pListTarget, *lists._pListWire, *lists._pListComment );
    }

    uint64 GimmickGraphUtil::computeSignature( GimmickComponent& component )
    {
        GimmickGraphEditModel scratch( GameInstanceSubsystem::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry() );
        load( component, scratch );
        return scratch.computeSignature();
    }

    void GimmickGraphUtil::apply( GimmickComponent& component, const GimmickGraphEditModel& model )
    {
        const Lists lists = requireLists( component );
        model.exportTo( *lists._pListNode, *lists._pListTarget, *lists._pListWire, *lists._pListComment );
        component.onPropertyChanged( component.getTypeInfo()->requireCodeProperty( hashed_string( "_listNode" ) ).getPropertyName() ); // 인스펙터가 속성을 고쳤을 때와 같은 알림 - 회로를 다시 짓는다
    }
} // namespace sw::editor
