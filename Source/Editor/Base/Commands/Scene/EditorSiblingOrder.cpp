#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorSiblingOrder.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"

#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include <limits>

namespace sw::editor
{
    optional<uint32> SiblingOrderKey::between( optional<uint32> previous, optional<uint32> next )
    {
        constexpr uint32 kMaxKey = std::numeric_limits<uint32>::max();
        if ( previous.has_value() == false && next.has_value() == false )
            return kAppendStep;
        if ( next.has_value() == false ) // 끝에 더한다 — 간격을 두고, `uint32` 끝이 가까우면 남은 틈의 가운데
        {
            const uint32 room = kMaxKey - *previous;
            if ( room == 0 )
                return nullopt;
            return *previous + ( room > kAppendStep ? kAppendStep : ( room + 1 ) / 2 );
        }
        if ( previous.has_value() == false ) // 앞에 더한다 — 0 아래 키는 없으므로 [0, next) 의 가운데
        {
            if ( *next == 0 )
                return nullopt;
            return *next > kAppendStep ? *next - kAppendStep : *next / 2;
        }
        if ( *next <= *previous || *next - *previous < 2 )
            return nullopt;
        return *previous + ( *next - *previous ) / 2;
    }

    void SiblingOrderKey::spread( uint32 count, vector<uint32>& outKeys )
    {
        outKeys.clear();
        outKeys.reserve( count );
        // 간격은 `kAppendStep` 이되, 형제가 아주 많으면 `uint32` 안에 다 들게 줄인다(마지막 키 뒤에도 틈을 남긴다).
        const uint64 widest = static_cast<uint64>( std::numeric_limits<uint32>::max() ) / ( static_cast<uint64>( count ) + 1 );
        const uint64 step   = widest < kAppendStep ? ( widest == 0 ? 1 : widest ) : kAppendStep;
        for ( uint32 index = 0; index < count; ++index )
        {
            outKeys.push_back( static_cast<uint32>( step * ( static_cast<uint64>( index ) + 1 ) ) );
        }
    }

    namespace
    {
        struct EditorSiblingOrderInternal
        {
            static constexpr const utf8* kUndoLabel = "Reorder GameObject";

            /** @brief @p pParent 아래 형제를 표시 순서로 모읍니다. 부모가 없으면 씬의 루트입니다. */
            static void collectSiblings( GameObjectManager& manager, const GameObject* pParent, vector<GameObject*>& outSiblings )
            {
                if ( pParent != nullptr )
                    EditorSiblingOrder::collectChildrenInOrder( *pParent, outSiblings );
                else
                    EditorSceneCommands::collectRootsInOrder( manager, outSiblings );
            }

            /** @brief 정한 키를 쓰고 오브젝트마다 (id, 키) 데이터 단계를 남깁니다(호출하는 쪽의 트랜잭션 안 — 한 단계로 묶인다). */
            static void applyKeys( EditorTransaction& transaction, const vector<EditorSiblingOrder::SiblingOrderEdit>& edits )
            {
                for ( const EditorSiblingOrder::SiblingOrderEdit& edit : edits )
                {
                    const uint32 beforeKey = edit._pObject->getSiblingOrder();
                    edit._pObject->setSiblingOrder( edit._key );
                    transaction.recordSiblingOrder( edit._pObject, beforeKey, edit._key, kUndoLabel );
                }
            }

            /** @brief 표시 순서에서 @p pLeft 가 @p pRight 보다 앞이면 true 입니다(형제 번호, 같으면 오브젝트 id). */
            static bool isBefore( const GameObject* pLeft, const GameObject* pRight )
            {
                if ( pLeft->getSiblingOrder() != pRight->getSiblingOrder() )
                    return pLeft->getSiblingOrder() < pRight->getSiblingOrder();
                return pLeft->getObjectID() < pRight->getObjectID();
            }
        };
    } // namespace

    void EditorSiblingOrder::sortSiblings( vector<GameObject*>& inoutSiblings )
    {
        VectorUtil::sort<SortStability::Stable>( inoutSiblings, &EditorSiblingOrderInternal::isBefore );
    }

    void EditorSiblingOrder::collectChildrenInOrder( const GameObject& parent, vector<GameObject*>& outChildren )
    {
        parent.getChildren( outChildren );
        sortSiblings( outChildren );
    }

    void EditorSiblingOrder::planKeys( const vector<GameObject*>& siblings, size_t movedPosition, vector<SiblingOrderEdit>& outEdits )
    {
        outEdits.clear();
        if ( movedPosition >= siblings.size() )
            return;
        GameObject*            pMoved   = siblings[movedPosition];
        const optional<uint32> previous = movedPosition > 0 ? optional<uint32>{ siblings[movedPosition - 1]->getSiblingOrder() } : optional<uint32>{ nullopt };
        const optional<uint32> next     = movedPosition + 1 < siblings.size() ? optional<uint32>{ siblings[movedPosition + 1]->getSiblingOrder() } : optional<uint32>{ nullopt };
        const uint32           current  = pMoved->getSiblingOrder();
        const bool             bFits    = ( previous.has_value() == false || *previous < current ) && ( next.has_value() == false || current < *next );
        if ( bFits )
            return;
        const optional<uint32> key = SiblingOrderKey::between( previous, next );
        if ( key.has_value() )
        {
            outEdits.push_back( SiblingOrderEdit{ pMoved, *key } );
            return;
        }
        // 틈이 없다(옛 씬의 같은 키 · 다 찬 틈) — 이 부모의 형제만 고르게 다시 편다.
        vector<uint32> keys;
        SiblingOrderKey::spread( static_cast<uint32>( siblings.size() ), keys );
        for ( size_t position = 0; position < siblings.size(); ++position )
        {
            if ( siblings[position]->getSiblingOrder() != keys[position] )
                outEdits.push_back( SiblingOrderEdit{ siblings[position], keys[position] } );
        }
    }

    bool EditorSiblingOrder::moveBeside( GameObjectManager& manager, GameObject* pDragged, GameObject* pTarget, StepDirection side, const GameObject* pSkip )
    {
        using Internal = EditorSiblingOrderInternal;
        EditorTransaction transaction{ Internal::kUndoLabel };
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Move beside" ) == false )
            return false;
        const bool bInvalidDragTarget = pDragged == nullptr || pTarget == nullptr || pDragged == pTarget;
        if ( bInvalidDragTarget )
            return false;
        GameObject* pNewParent = pTarget->getParent();
        if ( pNewParent != nullptr && EditorSceneCommands::wouldCreateParentCycle( pDragged, pNewParent ) )
            return false;

        if ( pDragged->getParent() != pNewParent )
        {
            const bool bMoved = pNewParent != nullptr ? EditorSceneCommands::reparent( transaction, pDragged, pNewParent, Internal::kUndoLabel )
                                                      : EditorSceneCommands::unparent( transaction, pDragged, Internal::kUndoLabel );
            if ( bMoved == false )
            {
                transaction.cancel();
                return false;
            }
        }

        vector<GameObject*> siblings;
        Internal::collectSiblings( manager, pNewParent, siblings );
        VectorUtil::removeSingle( siblings, pDragged );
        if ( pSkip != nullptr )
            VectorUtil::removeSingle( siblings, pSkip );
        const optional<size_t> targetPosition = VectorUtil::findIndex( siblings, pTarget );
        size_t                 insertPosition = siblings.size();
        if ( targetPosition.has_value() )
            insertPosition = side == StepDirection::Next ? *targetPosition + 1 : *targetPosition;
        siblings.insert( siblings.begin() + static_cast<ptrdiff_t>( insertPosition ), pDragged );
        vector<SiblingOrderEdit> edits;
        planKeys( siblings, insertPosition, edits );
        Internal::applyKeys( transaction, edits );
        return true;
    }

    bool EditorSiblingOrder::moveStep( GameObjectManager& manager, GameObject* pObject, StepDirection direction, const GameObject* pSkip )
    {
        if ( pObject == nullptr )
            return false;
        const bool          bNext = direction == StepDirection::Next;
        vector<GameObject*> siblings;
        EditorSiblingOrderInternal::collectSiblings( manager, pObject->getParent(), siblings );
        if ( pSkip != nullptr )
            VectorUtil::removeSingle( siblings, pSkip );
        const optional<size_t> position = VectorUtil::findIndex( siblings, pObject );
        if ( position.has_value() == false )
            return false;
        if ( bNext ? *position + 1 >= siblings.size() : *position == 0 )
            return false;
        GameObject* pNeighbor = siblings[bNext ? *position + 1 : *position - 1];
        return moveBeside( manager, pObject, pNeighbor, direction, pSkip );
    }

    bool EditorSiblingOrder::isFolder( const GameObject& object )
    {
        return object.getTags().hasTag( TagRegistry::requireNative( kFolderTagName ), TagMatch::Exact );
    }

    GameObject* EditorSiblingOrder::createFolder( GameObjectManager& manager, GameObject* pParent )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Create folder" ) == false )
            return nullptr;
        EditorTransaction transaction{ "Create Folder" };
        GameObject*       pFolder = EditorSceneCommands::create( transaction, &manager, pParent );
        if ( pFolder == nullptr )
        {
            transaction.cancel(); // 구간 전체를 버린다 — 닫기(소멸자)는 하지 않는다
            return nullptr;
        }
        (void)EditorSceneCommands::rename( transaction, pFolder, "Folder" ); // 이름이 겹치면 매니저가 번호를 붙인다
        transaction.modify( pFolder, "Create Folder", [pFolder]
        {
            pFolder->addTag( TagRegistry::requireNative( kFolderTagName ) );
            return true;
        } );
        return pFolder;
    }
} // namespace sw::editor
